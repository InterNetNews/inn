# INN in a container

`Dockerfile` builds INN from this source tree on Debian. The image uses
`hissqlite` for history, `ovsqlite` for overview and `tradspool` for articles.

The INN source distribution includes these files starting with version
2.7.5. Run these commands from the top of a freshly unpacked release or a
clean Git checkout.

```sh
docker build -f contrib/docker/Dockerfile -t inn .
docker run -d --name inn --hostname news.example.com \
    -v inn-spool:/usr/local/news/spool \
    -v inn-db:/usr/local/news/db \
    -v inn-log:/usr/local/news/log \
    -p 127.0.0.1:1119:119 -e INN_GROUPS="local.test,local.misc" \
    -e INN_READERS="*" inn
```

A reader on the same machine can then connect to port 1119.

## Configuration

| Variable | Effect |
|---|---|
| `INN_READERS` | Hosts that may read and post, as in `hosts` in `readers.conf`. Default: only the container itself |
| `INN_PEERS` | Hosts that may feed articles, separated by commas or spaces. Default: none |
| `INN_GROUPS` | Newsgroups to create, separated by commas or spaces. Existing ones are kept |

Set `--hostname` to the fully qualified name of your server. The entry point
uses it for `pathhost` in `inn.conf` and appends `.invalid` if the name has
no dot.

`INN_READERS="*"` lets anybody who can reach the port read and post. Publish the
port on 127.0.0.1 only, as above, or list the hosts. Connections that go through
Docker's own proxy come from the address of the Docker network, not from the
address of the client.

The entry point writes `inn.conf`, `readers.conf`, `incoming.conf` and
`newsfeeds` on the first start of a container and then creates
`/usr/local/news/etc/.docker-generated`. To use your own configuration, mount a
complete `/usr/local/news/etc` directory that contains that file. Make sure
the container's `news` user can read the configuration files. The entry
point leaves their ownership and permissions unchanged.

The entry point passes `innflags` from `inn.conf` to `innd` as
whitespace-separated arguments. It does not run `ovdb_init`.

If the container requires privileges to bind port 119, `innd` uses the
set-user-ID helper `innbind`. With `--security-opt no-new-privileges` on
such a system, set `port: 1119` in the mounted `inn.conf` and publish
`-p 127.0.0.1:1119:1119`.

### Starting a new site with hisv6

For `hismethod: hisv6`, initialize the history before starting the server.
This example assumes the default `pathhistory` of `/usr/local/news/db`.
On the host, put your complete configuration in `etc` as described above
and start with an empty `db` directory.

Once a history exists, the entry point will not create a new `active`
file. Copy `samples/active.minimal` to `db/active` and
`samples/newsgroups.minimal` to `db/newsgroups`, and create an empty
`db/active.times`. Then run the initialization step from `INSTALL` once
inside the image.

```sh
docker run --rm --entrypoint /bin/sh -w /usr/local/news/db \
    -v "$PWD/etc:/usr/local/news/etc:ro" -v "$PWD/db:/usr/local/news/db" \
    inn -c 'test ! -e history && touch history &&
            chown news:news . history && makedbz -i -o'
```

The command exits if `db/history` already exists. Otherwise it gives the
container's `news` user ownership of `db` and `db/history` on the host.
Mount the same `etc` and `db` directories when starting INN.

## Keeping your data

When replacing the container, reuse the same host name and all three named
volumes. In the example, `inn-spool` holds articles and overview, `inn-db`
holds the group files and history, and `inn-log` holds logs and lists of
articles awaiting removal.

Use local storage for the SQLite databases in `db/history.sqlite` and
`spool/overview/ovsqlite.db`. On empty bind mounts, the entry point creates
the history database and `ovsqlite-server` creates the overview database.

Use dedicated directories for bind mounts. At startup the entry point
changes ownership of the mounted data directories to `news:news`. It also
changes ownership of regular files directly under `/usr/local/news/db`
unless `news` already owns them. These changes affect the host files too.

The PID file in `/usr/local/news/run` does not survive container replacement.
On the first start of each container, after an unclean stop, or after an
overview rebuild, the entry point runs `innd -r` to check the article numbers
in `active` against overview.

If `active` is missing or empty, the entry point tries `active.tmp` and then
`active.old`. If neither is available and the site already has data, restore
`active` from a backup before restarting the container.

## Running it

`docker logs` shows what INN writes to syslog and the output of
`ovsqlite-server`. The entry point waits up to 60 seconds for
`ovsqlite-server` to accept connections before starting `innd`. If it does
not answer in that time, or if either server exits later, the container
stops.

Use `docker stop` for a clean shutdown. The entry point stops `innd` first
so `ovsqlite-server` can commit pending changes before it exits. A forced
kill can leave recent articles out of overview.

Monitor free disk space on the host. The container does not run `innwatch`
to throttle `innd` when space runs low.

The container runs no scheduler. Run this command once a day from the host
to expire old articles and rotate the logs.

```sh
docker exec -u news inn news.daily expireover lowmark delayrm nomail
```

The `No data.  Abort.` message at the end of `news.daily` is harmless.
The syslog files that `innreport` reads are empty because the messages go
to `docker logs`.

If the container stops during expiration, the entry point retries pending
removals in `log/expire.rm` and `log/expire.rm.*` before starting `innd`.
If a removal fails, startup continues and the list is kept for another try.

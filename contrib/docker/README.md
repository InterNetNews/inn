# INN in a container

`Dockerfile` builds INN from this source tree on Debian. The image uses
`hissqlite` for history, `ovsqlite` for overview and `tradspool` for articles.
Run these commands from the top of a clean checkout.

```sh
docker build -f contrib/docker/Dockerfile -t inn .
docker run -d --name inn --hostname news.example.com \
    -p 127.0.0.1:1119:119 -e INN_GROUPS="local.test,local.misc" \
    -e INN_READERS="*" inn
```

A reader on the same machine can then connect to port 1119.

## Building the stable branch

For INN 2.7, use a revision that includes the `hissqlite` backport. Start
from a clean checkout and copy the Docker files from `main`.

```sh
git checkout 2.7
git checkout origin/main -- contrib/docker
docker build -f contrib/docker/Dockerfile -t inn .
```

## Configuration

| Variable | Effect |
|---|---|
| `INN_READERS` | Hosts that may read and post, as in `hosts` in `readers.conf`. Default: only the container itself |
| `INN_PEERS` | Hosts that may feed articles, separated by commas or spaces. Default: none |
| `INN_GROUPS` | Newsgroups to create, separated by commas or spaces. Existing ones are kept |

The host name of the container (`--hostname`) becomes `pathhost` in `inn.conf`.
Set it for any server you keep, because the default changes with each new
container.

`INN_READERS="*"` lets anybody who can reach the port read and post. Publish the
port on 127.0.0.1 only, as above, or list the hosts. Connections that go through
Docker's own proxy come from the address of the Docker network, not from the
address of the client.

The entry point writes `inn.conf`, `readers.conf`, `incoming.conf` and
`newsfeeds` on the first start of a container and then creates
`/usr/local/news/etc/.docker-generated`. To use your own configuration, mount a
complete `/usr/local/news/etc` directory that contains that file. The entry
point passes `innflags` from `inn.conf` to `innd` as whitespace-separated
arguments. If you select a different history method, initialize its database
before starting the container. When `db` is an empty bind mount, also create
`active`, `active.times` and `newsgroups` there. The entry point does not run
`ovdb_init`.

If the container requires privileges to bind port 119, `innd` uses the
set-user-ID helper `innbind`. With `--security-opt no-new-privileges` on
such a system, set `port: 1119` in the mounted `inn.conf` and publish
`-p 127.0.0.1:1119:1119`.

`/usr/local/news/spool`, `/usr/local/news/db` and `/usr/local/news/log` are
volumes. Give them names (`-v inn-spool:/usr/local/news/spool`) to keep the
articles when you replace the container, and always keep the three together.
Use local storage for the SQLite databases in `db/history.sqlite` and
`spool/overview/ovsqlite.db`. On empty bind mounts, the entry point creates
the history database and `ovsqlite-server` creates the overview database.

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

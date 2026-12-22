# INN in a container

`Dockerfile` builds INN from this source tree on Debian and runs `innd` in the
foreground. Build it from the top of a clean checkout:

```sh
docker build -f contrib/docker/Dockerfile -t inn .
docker run -d --name inn --hostname news.example.com \
    -p 127.0.0.1:1119:119 -e INN_GROUPS="local.test,local.misc" \
    -e INN_READERS="*" inn
```

A reader on the same machine can then connect to port 1119.

## Building the stable branch

To build INN 2.7 instead, start from a clean checkout and copy these files from
`main`:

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
complete `/usr/local/news/etc` directory that contains that file. The container
starts neither `ovsqlite-server` nor `ovdb_init`, so set `ovmethod` to
`tradindexed` or `buffindexed`.

`/usr/local/news/spool`, `/usr/local/news/db` and `/usr/local/news/log` are
volumes. Give them names (`-v inn-spool:/usr/local/news/spool`) to keep the
articles when you replace the container, and always keep the three together.

## Running it

`docker logs` shows what INN writes to syslog. `docker stop` shuts `innd` down
cleanly.

The container runs no scheduler. Run `news.daily` once a day from the host to
expire old articles and rotate the logs:

```sh
docker exec -u news inn news.daily expireover lowmark delayrm nomail
```

At the end it prints `No data.  Abort.`, which is harmless: the syslog
files that `innreport` reads are empty, because the messages go to `docker logs`.

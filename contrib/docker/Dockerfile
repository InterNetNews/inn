# INN built from this source tree.  See contrib/docker/README.md.
#
# Build from the top of a freshly unpacked release or a clean Git checkout.
#
#     docker build -f contrib/docker/Dockerfile -t inn .

FROM debian:trixie-slim AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        autoconf automake bison ca-certificates flex gcc libtool make \
        libdb5.3-dev libperl-dev libsqlite3-dev libssl-dev zlib1g-dev \
        perl python3-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN ./autogen \
    && ./configure --prefix=/usr/local/news \
        --with-news-user=news --with-news-group=news \
        --with-sendmail=/usr/sbin/sendmail \
        --with-perl --with-python --with-openssl --with-sqlite3 \
    && make -j"$(nproc)" \
    && sed -i -e 's/^hismethod:.*/hismethod: hissqlite/' \
        -e 's/^ovmethod:.*/ovmethod: ovsqlite/' site/inn.conf \
    && make install \
    && test -s /usr/local/news/db/history.sqlite

# Some of the library packages below have a version in their name.  Update them
# together with the Debian release in both FROM lines.
FROM debian:trixie-slim
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        busybox libdb5.3t64 libdbd-sqlite3-perl libnet-perl libperl5.40 \
        libpython3.13 libsqlite3-0 libssl3t64 perl util-linux zlib1g \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /usr/local/news /usr/local/news
COPY contrib/docker/entrypoint.sh /usr/local/bin/inn-entrypoint
ENV PATH=/usr/local/news/bin:$PATH
EXPOSE 119
VOLUME ["/usr/local/news/spool", "/usr/local/news/db", "/usr/local/news/log"]
ENTRYPOINT ["/usr/local/bin/inn-entrypoint"]

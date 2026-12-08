include ../Makefile.global

top		= ..
RUNTESTS_CFLAGS	= -DC_TAP_SOURCE='"$(abs_builddir)/tests"' -DC_TAP_BUILD='"$(abs_builddir)/tests"'
CFLAGS		= $(GCFLAGS) $(BDB_CPPFLAGS) $(CANLOCK_CPPFLAGS) \
		  $(DBM_CPPFLAGS) $(SQLITE3_CPPFLAGS) $(PERL_CPPFLAGS) \
		  $(PYTHON_CPPFLAGS) $(SSL_CPPFLAGS) $(SASL_CPPFLAGS) \
		  $(KRB5_CPPFLAGS) $(RUNTESTS_CFLAGS) -I.

##  On some platforms, linking with libm is needed as the test suite uses
##  math functions (currently only lib/confparse-t.c).
LIBM_LDFLAGS    = '-lm'

##  The tests that need to be built.  Tests in the form of shell scripts
##  or some other form that doesn't require compiling shouldn't be in this
##  list.  If they need other things compiled, those other things should be
##  added to EXTRA.

TESTS	= authprogs/ident.t expire/tombstone.t expire/tombstone-hisexpire.t \
	innd/artparse.t innd/chan.t innd/peer-limit.t innd/program-feed.t \
	innd/xbatch.t innfeed/template.t lib/artnumber.t \
	lib/asprintf.t lib/bloom.t lib/bloom-hiswalk.t lib/buffer.t \
	lib/canlock.t lib/concat.t lib/conffile.t \
	lib/confparse.t lib/daemon.t lib/date.t lib/dbz.t \
	lib/dispatch.t lib/fdflag.t \
	lib/getaddrinfo.t lib/getnameinfo.t lib/hash.t \
	lib/hashtab.t lib/headers.t lib/hex.t \
	lib/hissqlite.t lib/hissqlite-convert.t \
	lib/inet_aton.t \
	lib/inet_ntoa.t lib/inet_ntop.t lib/innconf.t lib/list.t lib/md5.t \
	lib/messageid.t lib/messages.t lib/mkstemp.t \
	lib/network/addr-ipv4.t lib/network/addr-ipv6.t \
	lib/network/client.t lib/network/server.t \
	lib/pread.t lib/pwrite.t lib/qio.t lib/readin.t lib/reallocarray.t \
	lib/reservedfd.t \
	lib/setenv.t lib/setproctitle.t lib/snprintf.t lib/strlcat.t \
	lib/strlcpy.t lib/tst.t lib/uwildmat.t lib/vector.t lib/wire.t \
	lib/xwrite.t nnrpd/auth-ext.t nnrpd/tlscompress.t overview/api.t \
	overview/buffindexed.t overview/ovdb-compress.t overview/ovsqlite.t \
	overview/tdx-group.t overview/tradindexed.t overview/xref.t \
	storage/caf.t storage/cancel-tombstone.t util/innbind.t

##  Extra stuff that needs to be built before tests can be run.

EXTRA	= runtests authprogs/krb5.t clients/getlist-active \
	  clients/server-list docs/pod.t lib/xmalloc \
	  nnrpd/auth-program.t nnrpd/auth-test nnrpd/tls.t \
	  overview/ovsqlite-read.t overview/ovsqlite-write.t \
	  perl/minimum-version.t

BENCHMARKS = lib/history-bench

all check test tests: $(TESTS) $(EXTRA)
	PERL="$(PERL)" ./runtests -l TESTS

build: $(TESTS) $(EXTRA)

benchmarks: $(BENCHMARKS)

benchmark-history: $(BENCHMARKS)
	./lib/history-bench -n 100M

warnings:
	$(MAKE) COPT="$(COPT) $(WARNINGS)" build

clean clobber distclean maintclean:
	rm -f *.o *.lo */*.o */*.lo */*/*.o */*/*.o \
	  .pure */.pure */*/.pure $(TESTS) $(EXTRA) $(BENCHMARKS)
	rm -rf .libs */.libs */*/.libs

##  Targets that do not correspond to files.  Declaring them is needed on
##  case-insensitive file systems (like the default ones on macOS and
##  Windows), where for instance the TESTS file would otherwise be considered
##  as the tests target, which would then be up to date as soon as TESTS is
##  newer than the test programs.
.PHONY: all benchmark-history benchmarks build check clean clobber \
	distclean maintclean test tests warnings

$(FIXSCRIPT):
	@echo Run configure before running make.  See INSTALL for details.
	@exit 1

FIX	= $(SHELL) $(FIXSCRIPT)
.c.o:
	$(CC) $(CFLAGS) -c -o $@ $*.c

LINK		= $(LIBLD) $(LDFLAGS) $(BDB_LDFLAGS) $(CANLOCK_LDFLAGS) \
		  $(SSL_LDFLAGS) $(SASL_LDFLAGS) $(KRB5_LDFLAGS) -o $@
LINKDEPS	= $(LIBLDDEPS) $(LDFLAGS) $(BDB_LDFLAGS) $(CANLOCK_LDFLAGS) \
		  $(SSL_LDFLAGS) $(SASL_LDFLAGS) $(KRB5_LDFLAGS) -o $@
STORAGEDEPS	= $(LIBSTORAGE) $(LIBHIST) $(LIBINN)
STORAGELIBS	= $(STORAGEDEPS) $(STORAGE_LIBS)

# All of the innd object files other than innd.o, for INN unit testing.
INNOBJS		= ../innd/art.o ../innd/cc.o ../innd/chan.o ../innd/icd.o \
		../innd/keywords.o ../innd/lc.o ../innd/nc.o \
		../innd/newsfeeds.o ../innd/ng.o ../innd/perl.o \
		../innd/proc.o ../innd/python.o ../innd/rc.o ../innd/site.o \
		../innd/status.o ../innd/util.o ../innd/wip.o

# The libraries innd needs to link.
INNDLIBS        = $(LIBSTORAGE) $(LIBHIST) $(LIBINN) $(STORAGE_LIBS) \
		  $(SYSTEMD_LIBS) $(CANLOCK_LIBS) \
		  $(PYTHON_LIBS) $(REGEX_LIBS) $(LIBS) $(PERL_LIBS)

runtests: runtests.o
	$(LINK) runtests.o

clients/server-list: clients/server-list.in $(FIXSCRIPT)
	$(FIX) -i clients/server-list.in

clients/getlist-active.o: ../frontends/getlist.c ../frontends/getlist.o
clients/getlist-active: clients/getlist-active.o $(LIBINN)
	$(LINK) clients/getlist-active.o $(LIBINN) $(LIBS)

docs/pod.t: docs/pod.t.in $(FIXSCRIPT)
	$(FIX) -i docs/pod.t.in

authprogs/ident.t: authprogs/ident-t.o tap/basic.o $(LIBINN)
	$(LINK) authprogs/ident-t.o tap/basic.o $(LIBINN) $(LIBS)

authprogs/krb5.t: authprogs/krb5.t.in $(FIXSCRIPT)
	$(FIX) -i authprogs/krb5.t.in

expire/tombstone.t: expire/tombstone-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) expire/tombstone-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

expire/tombstone-hisexpire.t: expire/tombstone-hisexpire-t.o tap/basic.o \
	    $(STORAGEDEPS)
	$(LINKDEPS) expire/tombstone-hisexpire-t.o tap/basic.o \
	    $(STORAGELIBS) $(LIBS)

innd/artparse-t.o innd/chan-t.o innd/fakeinnd.o innd/peer-limit-t.o \
    innd/program-feed-t.o innd/xbatch-t.o: ../innd/innd.h

innd/artparse.t: innd/artparse-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS)
	$(LINK) innd/artparse-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS) \
	    $(INNDLIBS)

# Use a moving allocator in the channel test so buffer relocation is exercised
# even when the system realloc would have grown the allocation in place.
CHAN_TEST_OBJS = $(INNOBJS:../innd/chan.o=innd/chan-test.o)

innd/chan-test.o: ../innd/chan.c ../innd/chan.o
	$(CC) $(GCFLAGS) $(SYSTEMD_CFLAGS) -Dx_realloc=chan_test_realloc \
	    -c -o $@ ../innd/chan.c

innd/chan.t: innd/chan-t.o innd/fakeinnd.o tap/basic.o $(CHAN_TEST_OBJS)
	$(LINK) innd/chan-t.o innd/fakeinnd.o tap/basic.o $(CHAN_TEST_OBJS) \
	    $(INNDLIBS)

innd/peer-limit.t: innd/peer-limit-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS)
	$(LINK) innd/peer-limit-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS) \
	    $(INNDLIBS)

innd/program-feed.t: innd/program-feed-t.o innd/fakeinnd.o tap/basic.o \
	    $(INNOBJS)
	$(LINK) innd/program-feed-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS) \
	    $(INNDLIBS)

XBATCH_TEST_OBJS = $(INNOBJS:../innd/nc.o=innd/nc-xbatch-test.o)

innd/xbatch-t.o: innd/xbatch-io.h

innd/nc-xbatch-test.o: ../innd/nc.c ../innd/nc.o innd/xbatch-io.h
	$(CC) $(GCFLAGS) $(SYSTEMD_CFLAGS) -DXBATCH_TEST_IO \
	    -include innd/xbatch-io.h -c -o $@ ../innd/nc.c

innd/xbatch.t: innd/xbatch-t.o innd/fakeinnd.o tap/basic.o $(XBATCH_TEST_OBJS)
	$(LINK) innd/xbatch-t.o innd/fakeinnd.o tap/basic.o $(XBATCH_TEST_OBJS) \
	    $(INNDLIBS)

lib/artnumber.t: lib/artnumber-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/artnumber-t.o tap/basic.o $(LIBINN)

lib/asprintf.o: ../lib/asprintf.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/asprintf.c

lib/asprintf.t: lib/asprintf.o lib/asprintf-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/asprintf.o lib/asprintf-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/bloom.t: lib/bloom-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/bloom-t.o tap/basic.o $(LIBINN)

lib/bloom-hiswalk.t: lib/bloom-hiswalk-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) lib/bloom-hiswalk-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

lib/buffer.t: lib/buffer-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/buffer-t.o tap/basic.o $(LIBINN)

lib/dbz.t: lib/dbz-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/dbz-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/canlock.t: lib/canlock-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/canlock-t.o tap/basic.o $(LIBINN) $(CANLOCK_LIBS)

lib/concat.t: lib/concat-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/concat-t.o tap/basic.o $(LIBINN)

lib/conffile.t: lib/conffile-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/conffile-t.o tap/basic.o $(LIBINN)

lib/confparse.t: lib/confparse-t.o tap/basic.o tap/float.o tap/messages.o tap/string.o $(LIBINN)
	$(LINK) $(LIBM_LDFLAGS) lib/confparse-t.o tap/basic.o tap/float.o \
	    tap/messages.o tap/string.o $(LIBINN)

lib/daemon.o: ../lib/daemon.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/daemon.c

lib/daemon.t: lib/daemon.o lib/daemon-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/daemon.o lib/daemon-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/date.t: lib/date-t.o tap/basic.o tap/string.o $(LIBINN)
	$(LINK) lib/date-t.o tap/basic.o tap/string.o $(LIBINN)

lib/dispatch.t: lib/dispatch-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/dispatch-t.o tap/basic.o $(LIBINN)

lib/fdflag.t: lib/fdflag-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/fdflag-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/getaddrinfo.o: ../lib/getaddrinfo.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/getaddrinfo.c

lib/getaddrinfo.t: lib/getaddrinfo.o lib/getaddrinfo-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/getaddrinfo.o lib/getaddrinfo-t.o tap/basic.o \
	    $(LIBINN) $(LIBS)

lib/getnameinfo.o: ../lib/getnameinfo.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/getnameinfo.c

lib/getnameinfo.t: lib/getnameinfo.o lib/getnameinfo-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/getnameinfo.o lib/getnameinfo-t.o tap/basic.o \
	    $(LIBINN) $(LIBS)

lib/hash.t: lib/hash-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/hash-t.o tap/basic.o $(LIBINN)

lib/hashtab.t: lib/hashtab-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/hashtab-t.o tap/basic.o $(LIBINN)

lib/headers.t: lib/headers-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/headers-t.o tap/basic.o $(LIBINN)

lib/hex.t: lib/hex-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/hex-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/hissqlite.t: lib/hissqlite-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) lib/hissqlite-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

lib/hissqlite-convert.t: lib/hissqlite-convert-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) lib/hissqlite-convert-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

lib/history-bench: lib/history-bench.o $(STORAGEDEPS)
	$(LINKDEPS) lib/history-bench.o $(STORAGELIBS) $(LIBS)

lib/inet_aton.o: ../lib/inet_aton.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/inet_aton.c

lib/inet_aton.t: lib/inet_aton.o lib/inet_aton-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inet_aton.o lib/inet_aton-t.o tap/basic.o $(LIBINN)

lib/inet_ntoa.o: ../lib/inet_ntoa.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/inet_ntoa.c

lib/inet_ntoa.t: lib/inet_ntoa.o lib/inet_ntoa-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inet_ntoa.o lib/inet_ntoa-t.o tap/basic.o $(LIBINN)

lib/inet_ntop.o: ../lib/inet_ntop.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/inet_ntop.c

lib/inet_ntop.t: lib/inet_ntop.o lib/inet_ntop-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inet_ntop.o lib/inet_ntop-t.o tap/basic.o $(LIBINN)

lib/innconf.t: lib/innconf-t.o tap/basic.o tap/messages.o tap/string.o $(LIBINN)
	$(LINK) lib/innconf-t.o tap/basic.o tap/messages.o \
	    tap/string.o $(LIBINN) $(LIBS)

lib/list.t: lib/list-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/list-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/md5.t: lib/md5-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/md5-t.o tap/basic.o $(LIBINN)

lib/messageid.t: lib/messageid-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/messageid-t.o tap/basic.o $(LIBINN)

lib/messages.t: lib/messages-t.o tap/basic.o tap/process.o tap/string.o $(LIBINN)
	$(LINK) lib/messages-t.o tap/basic.o tap/process.o tap/string.o \
	    $(LIBINN)

lib/mkstemp.o: ../lib/mkstemp.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/mkstemp.c

lib/mkstemp.t: lib/mkstemp.o lib/mkstemp-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/mkstemp.o lib/mkstemp-t.o tap/basic.o $(LIBINN)

lib/network/addr-ipv4.t: lib/network/addr-ipv4-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/network/addr-ipv4-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/network/addr-ipv6.t: lib/network/addr-ipv6-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/network/addr-ipv6-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/network/client.t: lib/network/client-t.o tap/basic.o tap/messages.o tap/string.o $(LIBINN)
	$(LINK) lib/network/client-t.o tap/basic.o tap/messages.o \
	    tap/string.o $(LIBINN) $(LIBS)

lib/network/server.t: lib/network/server-t.o tap/basic.o tap/messages.o tap/string.o $(LIBINN)
	$(LINK) lib/network/server-t.o tap/basic.o tap/messages.o \
	    tap/string.o $(LIBINN) $(LIBS)

lib/pread.o: ../lib/pread.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/pread.c

lib/pread.t: lib/pread.o lib/pread-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/pread.o lib/pread-t.o tap/basic.o $(LIBINN)

lib/pwrite.o: ../lib/pwrite.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/pwrite.c

lib/pwrite.t: lib/pwrite.o lib/pwrite-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/pwrite.o lib/pwrite-t.o tap/basic.o $(LIBINN)

lib/qio.t: lib/qio-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/qio-t.o tap/basic.o $(LIBINN)

lib/readin.t: lib/readin-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/readin-t.o tap/basic.o $(LIBINN)

lib/reallocarray.o: ../lib/reallocarray.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/reallocarray.c

lib/reallocarray.t: lib/reallocarray.o lib/reallocarray-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/reallocarray.o lib/reallocarray-t.o tap/basic.o $(LIBINN)

lib/reservedfd.t: lib/reservedfd-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/reservedfd-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/setenv.o: ../lib/setenv.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/setenv.c

lib/setenv.t: lib/setenv.o lib/setenv-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/setenv.o lib/setenv-t.o tap/basic.o $(LIBINN)

lib/setproctitle.t: lib/setproctitle-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/setproctitle-t.o tap/basic.o $(LIBINN)

lib/snprintf.o: ../lib/snprintf.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/snprintf.c

lib/snprintf.t: lib/snprintf.o lib/snprintf-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/snprintf.o lib/snprintf-t.o tap/basic.o $(LIBINN)

lib/strlcat.o: ../lib/strlcat.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/strlcat.c

lib/strlcat.t: lib/strlcat.o lib/strlcat-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/strlcat.o lib/strlcat-t.o tap/basic.o $(LIBINN)

lib/strlcpy.o: ../lib/strlcpy.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/strlcpy.c

lib/strlcpy.t: lib/strlcpy.o lib/strlcpy-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/strlcpy.o lib/strlcpy-t.o tap/basic.o $(LIBINN)

lib/tst.t: lib/tst-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/tst-t.o tap/basic.o $(LIBINN)

lib/uwildmat.t: lib/uwildmat-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/uwildmat-t.o tap/basic.o $(LIBINN)

lib/vector.t: lib/vector-t.o tap/basic.o tap/string.o $(LIBINN)
	$(LINK) lib/vector-t.o tap/basic.o tap/string.o $(LIBINN)

lib/wire.t: lib/wire-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/wire-t.o tap/basic.o $(LIBINN)

lib/xmalloc.o: lib/xmalloc.c ../lib/xmalloc.c

lib/xmalloc: lib/xmalloc.o $(LIBINN)
	$(LINK) lib/xmalloc.o $(LIBINN)

lib/xwrite.o: ../lib/xwrite.c
	$(CC) $(CFLAGS) -DTESTING -c -o $@ ../lib/xwrite.c

lib/xwrite.t: lib/xwrite-t.o lib/xwrite.o lib/fakewrite.o tap/basic.o $(LIBINN)
	$(LINK) lib/xwrite-t.o lib/xwrite.o lib/fakewrite.o tap/basic.o \
	    $(LIBINN)

nnrpd/auth-ext.t: nnrpd/auth-ext-t.o ../nnrpd/auth-ext.o tap/basic.o tap/messages.o tap/string.o $(LIBINN) nnrpd/auth-test
	$(LINK) nnrpd/auth-ext-t.o ../nnrpd/auth-ext.o tap/basic.o \
	    tap/messages.o tap/string.o $(LIBINN)

nnrpd/auth-program.t: nnrpd/auth-program.t.in $(FIXSCRIPT)
	$(FIX) -i nnrpd/auth-program.t.in

nnrpd/auth-test: nnrpd/auth-test.in $(FIXSCRIPT)
	$(FIX) -i nnrpd/auth-test.in

nnrpd/tls.t: nnrpd/tls.t.in $(FIXSCRIPT)
	$(FIX) -i nnrpd/tls.t.in

nnrpd/tlscompress-t.o: ../nnrpd/nnrpd.h ../nnrpd/tls.h ../include/config.h \
	    ../include/portable/system.h tap/basic.h

nnrpd/tlscompress.t: nnrpd/tlscompress-t.o ../nnrpd/line.o ../nnrpd/zlib.o \
	    tap/basic.o $(LIBINN)
	$(LINK) nnrpd/tlscompress-t.o ../nnrpd/line.o ../nnrpd/zlib.o \
	    tap/basic.o $(LIBINN) $(SSL_LIBS) $(CRYPTO_LIBS) $(SASL_LIBS) \
	    $(ZLIB_LDFLAGS) $(ZLIB_LIBS) $(LIBS)

overview/api.t: overview/api-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/api-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/buffindexed-t.o: overview/overview-t.c
	$(CC) $(CFLAGS) -DOVTYPE=buffindexed -c -o $@ overview/overview-t.c

overview/buffindexed.t: overview/buffindexed-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/buffindexed-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/ovdb-compress.t: overview/ovdb-compress-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovdb-compress-t.o tap/basic.o $(STORAGELIBS) \
	    $(LIBS)

overview/ovsqlite.t: overview/ovsqlite-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovsqlite-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/ovsqlite-read.t: overview/ovsqlite-read-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovsqlite-read-t.o tap/basic.o $(STORAGELIBS) \
	    $(LIBS)
overview/ovsqlite-write.t: overview/ovsqlite-write-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovsqlite-write-t.o tap/basic.o $(STORAGELIBS) \
	    $(LIBS)

overview/tdx-group.t: overview/tdx-group-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/tdx-group-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/tradindexed-t.o: overview/overview-t.c
	$(CC) $(CFLAGS) -DOVTYPE=tradindexed -c -o $@ overview/overview-t.c

overview/tradindexed.t: overview/tradindexed-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/tradindexed-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/xref.t: overview/xref-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/xref-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

perl/minimum-version.t: perl/minimum-version.t.in $(FIXSCRIPT)
	$(FIX) -i perl/minimum-version.t.in

storage/caf.t: storage/caf-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) storage/caf-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

storage/cancel-tombstone.t: storage/cancel-tombstone-t.o tap/basic.o \
	    $(STORAGEDEPS)
	$(LINKDEPS) storage/cancel-tombstone-t.o tap/basic.o \
	    $(STORAGELIBS) $(LIBS)

innfeed/template-t.o: ../innfeed/template.h

innfeed/template.t: innfeed/template-t.o ../innfeed/template.o tap/basic.o \
	    $(LIBINN)
	$(LINK) innfeed/template-t.o ../innfeed/template.o tap/basic.o \
	    $(LIBINN) $(LIBS)

util/innbind.t: util/innbind-t.o tap/basic.o $(LIBINN)
	$(LINK) util/innbind-t.o tap/basic.o $(LIBINN) $(LIBS)

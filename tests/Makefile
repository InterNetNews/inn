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

TESTS	= authprogs/ident.t authprogs/ident-response.t \
	expire/tombstone.t expire/tombstone-hisexpire.t \
	innd/artparse.t innd/chan.t innd/discard.t innd/maxartsize.t \
	innd/hooks.t innd/peer-limit.t innd/program-feed.t \
	innd/takethis-fail.t innd/xbatch.t \
	innfeed/article.t innfeed/buffer-limits.t innfeed/buffer.t \
	innfeed/endpoint.t innfeed/hostaddr.t innfeed/response.t \
	innfeed/template.t lib/artnumber.t \
	lib/asprintf.t lib/bloom.t lib/bloom-hiswalk.t lib/buffer.t \
	lib/canlock.t lib/concat.t lib/conffile.t \
	lib/confparse.t lib/daemon.t lib/date.t lib/dbz.t \
	lib/dispatch.t lib/fdflag.t \
	lib/getaddrinfo.t lib/getnameinfo.t lib/hash.t \
	lib/hashtab.t lib/headers.t lib/hex.t \
	lib/hissqlite.t lib/hissqlite-convert.t \
	lib/inet_aton.t \
	lib/inet_ntoa.t lib/inet_ntop.t lib/innconf.t lib/inndcomm-pipe.t \
	lib/inndcomm.t \
	lib/list.t lib/md5.t \
	lib/messageid.t lib/messages.t lib/mkstemp.t \
	lib/network/addr-ipv4.t lib/network/addr-ipv6.t \
	lib/network/client.t lib/network/server.t lib/newsuser.t \
	lib/pread.t lib/pwrite.t lib/qio.t lib/readin.t lib/reallocarray.t \
	lib/reservedfd.t \
	lib/setenv.t lib/setproctitle.t lib/snprintf.t lib/strlcat.t \
	lib/strlcpy.t lib/tst.t lib/uwildmat.t lib/vector.t lib/wire.t \
	lib/xwrite.t nnrpd/auth-ext.t nnrpd/path-host.t nnrpd/tlscompress.t \
	nnrpd/trackpost.t overview/api.t overview/buffindexed.t \
	overview/expire-hdr.t overview/ovdb.t overview/ovdb-compress.t \
	overview/ovsqlite.t overview/tdx-group.t overview/tradindexed.t \
	overview/xref.t storage/archive-path.t storage/caf.t \
	storage/cancel-tombstone.t util/innbind.t

##  Extra stuff that needs to be built before tests can be run.

EXTRA	= runtests authprogs/ident-test authprogs/krb5.t \
	  clients/getlist-active \
	  clients/server-list docs/pod.t lib/xmalloc \
	  nnrpd/auth-program.t nnrpd/auth-test nnrpd/protocol.t nnrpd/tls.t \
	  nnrpd/virtual-path.t \
	  overview/ovsqlite-damage.t overview/ovsqlite-read.t \
	  overview/ovsqlite-write.t \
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

# glibc's fortified read is an inline that the macro would otherwise rename.
IDENT_TEST_CFLAGS = $(CFLAGS) -U_FORTIFY_SOURCE -Dread=ident_test_read

authprogs/ident-program.o: ../authprogs/ident.c ../authprogs/ident.o
	$(CC) $(IDENT_TEST_CFLAGS) -c -o $@ ../authprogs/ident.c

authprogs/ident-test: authprogs/ident-program.o authprogs/ident-read.o \
	    ../authprogs/libinnauth.o $(LIBINN)
	$(LINK) authprogs/ident-program.o authprogs/ident-read.o \
	    ../authprogs/libinnauth.o $(LIBINN) $(LIBS)

authprogs/ident-response.t: authprogs/ident-response-t.o tap/basic.o \
	    authprogs/ident-test $(LIBINN)
	$(LINK) authprogs/ident-response-t.o tap/basic.o $(LIBINN) $(LIBS)

expire/tombstone.t: expire/tombstone-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) expire/tombstone-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

expire/tombstone-hisexpire.t: expire/tombstone-hisexpire-t.o tap/basic.o \
	    $(STORAGEDEPS)
	$(LINKDEPS) expire/tombstone-hisexpire-t.o tap/basic.o \
	    $(STORAGELIBS) $(LIBS)

innd/artparse.t: innd/artparse-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS)
	$(LINK) innd/artparse-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS) \
	    $(INNDLIBS)

# Use a moving allocator in the channel test so buffer relocation is exercised
# even when the system realloc would have grown the allocation in place.
CHAN_TEST_OBJS = $(INNOBJS:../innd/chan.o=innd/chan-test.o)

CHAN_TEST_CFLAGS = $(GCFLAGS) $(SYSTEMD_CFLAGS) -Dx_realloc=chan_test_realloc

innd/chan-test.o: ../innd/chan.c ../innd/chan.o
	$(CC) $(CHAN_TEST_CFLAGS) -c -o $@ ../innd/chan.c

innd/chan.t: innd/chan-t.o innd/fakeinnd.o tap/basic.o $(CHAN_TEST_OBJS)
	$(LINK) innd/chan-t.o innd/fakeinnd.o tap/basic.o $(CHAN_TEST_OBJS) \
	    $(INNDLIBS)

HOOK_TEST_OBJS = $(INNOBJS:../innd/perl.o=innd/perl-hook-test.o)

HOOK_TEST_CFLAGS = $(CFLAGS) -DCCaddhist=test_CCaddhist

innd/perl-hook-test.o: ../innd/perl.c ../innd/perl.o
	$(CC) $(HOOK_TEST_CFLAGS) -c -o $@ ../innd/perl.c

innd/hooks.t: innd/hooks-t.o innd/fakeinnd.o tap/basic.o $(HOOK_TEST_OBJS)
	$(LINK) innd/hooks-t.o innd/fakeinnd.o tap/basic.o $(HOOK_TEST_OBJS) \
	    $(INNDLIBS)

innd/discard.t: innd/discard-t.o innd/fakeinnd.o tap/basic.o tap/messages.o \
		tap/string.o $(INNOBJS)
	$(LINK) innd/discard-t.o innd/fakeinnd.o tap/basic.o tap/messages.o \
		tap/string.o $(INNOBJS) $(INNDLIBS)

innd/maxartsize.t: innd/maxartsize-t.o innd/fakeinnd.o tap/basic.o \
		tap/messages.o tap/string.o $(INNOBJS)
	$(LINK) innd/maxartsize-t.o innd/fakeinnd.o tap/basic.o tap/messages.o \
		tap/string.o $(INNOBJS) $(INNDLIBS)

# Give rc.c allocations a nonzero guard so unmatched-peer bounds are
# deterministic even when the system allocator returns zeroed memory.
PEER_LIMIT_TEST_OBJS = $(INNOBJS:../innd/rc.o=innd/peer-limit-rc.o)

PEER_LIMIT_TEST_CFLAGS = $(GCFLAGS) $(SYSTEMD_CFLAGS) \
	-Dx_realloc=peer_limit_test_realloc

innd/peer-limit-rc.o: ../innd/rc.c ../innd/rc.o
	$(CC) $(PEER_LIMIT_TEST_CFLAGS) -c -o $@ ../innd/rc.c

innd/peer-limit.t: innd/peer-limit-t.o innd/fakeinnd.o tap/basic.o \
		$(PEER_LIMIT_TEST_OBJS)
	$(LINK) innd/peer-limit-t.o innd/fakeinnd.o tap/basic.o \
	    $(PEER_LIMIT_TEST_OBJS) \
	    $(INNDLIBS)

innd/program-feed.t: innd/program-feed-t.o innd/fakeinnd.o tap/basic.o \
	    $(INNOBJS)
	$(LINK) innd/program-feed-t.o innd/fakeinnd.o tap/basic.o $(INNOBJS) \
	    $(INNDLIBS)

innd/takethis-fail.t: innd/takethis-fail-t.o innd/fakeinnd.o tap/basic.o \
		tap/messages.o tap/string.o $(INNOBJS)
	$(LINK) innd/takethis-fail-t.o innd/fakeinnd.o tap/basic.o \
		tap/messages.o tap/string.o $(INNOBJS) $(INNDLIBS)

XBATCH_TEST_OBJS = $(INNOBJS:../innd/nc.o=innd/nc-xbatch-test.o)

XBATCH_TEST_CFLAGS = $(GCFLAGS) $(SYSTEMD_CFLAGS) -DXBATCH_TEST_IO \
                     -include innd/xbatch-io.h

innd/nc-xbatch-test.o: ../innd/nc.c ../innd/nc.o innd/xbatch-io.h
	$(CC) $(XBATCH_TEST_CFLAGS) -c -o $@ ../innd/nc.c

innd/xbatch.t: innd/xbatch-t.o innd/fakeinnd.o tap/basic.o $(XBATCH_TEST_OBJS)
	$(LINK) innd/xbatch-t.o innd/fakeinnd.o tap/basic.o $(XBATCH_TEST_OBJS) \
	    $(INNDLIBS)

innfeed/article.t: innfeed/article-t.o ../innfeed/article.o \
	    ../innfeed/buffer.o tap/basic.o $(LIBINN)
	$(LINK) innfeed/article-t.o ../innfeed/article.o ../innfeed/buffer.o \
	    tap/basic.o $(LIBINN) $(LIBS)

innfeed/buffer-limits.t: innfeed/buffer-limits-t.o ../innfeed/buffer.o \
	    tap/basic.o $(LIBINN)
	$(LINK) innfeed/buffer-limits-t.o ../innfeed/buffer.o tap/basic.o \
	    $(LIBINN) $(LIBS)

innfeed/buffer.t: innfeed/buffer-t.o ../innfeed/buffer.o tap/basic.o $(LIBINN)
	$(LINK) innfeed/buffer-t.o ../innfeed/buffer.o tap/basic.o $(LIBINN) \
	    $(LIBS)

ENDPOINT_TEST_OBJS = innfeed/endpoint-t.o ../innfeed/endpoint.o \
                     ../innfeed/buffer.o tap/basic.o

innfeed/endpoint.t: $(ENDPOINT_TEST_OBJS) $(LIBINN)
	$(LINK) $(ENDPOINT_TEST_OBJS) $(LIBINN) $(LIBS)

# Test copies of the portable replacements in lib.
LIBTEST_OBJECTS = lib/asprintf.o lib/daemon.o lib/getaddrinfo.o \
                  lib/getnameinfo.o lib/inet_aton.o lib/inet_ntoa.o \
                  lib/inet_ntop.o lib/mkstemp.o lib/pread.o lib/pwrite.o \
                  lib/reallocarray.o lib/setenv.o lib/snprintf.o \
                  lib/strlcat.o lib/strlcpy.o lib/xwrite.o
LIBTEST_CFLAGS = $(CFLAGS) -DTESTING

$(LIBTEST_OBJECTS):
	$(CC) $(LIBTEST_CFLAGS) -c -o $@ ../$(@:.o=.c)

# The innfeed objects other than host.o and main.o; innfeed/hostaddr-t.c
# includes host.c, and main.c is built with its main() renamed.
FEEDOBJS	= ../innfeed/article.o ../innfeed/buffer.o ../innfeed/config_l.o \
		../innfeed/config_y.o ../innfeed/connection.o \
		../innfeed/endpoint.o ../innfeed/innlistener.o ../innfeed/misc.o \
		../innfeed/tape.o ../innfeed/template.o

INNFEED_MAIN_TEST_CFLAGS = $(CFLAGS) -Dmain=innfeed_main

innfeed/main-test.o: ../innfeed/main.c
	$(CC) $(INNFEED_MAIN_TEST_CFLAGS) -c -o $@ ../innfeed/main.c

innfeed/hostaddr-t.o: ../innfeed/host.c

innfeed/hostaddr.t: innfeed/hostaddr-t.o innfeed/main-test.o tap/basic.o \
	    $(FEEDOBJS) $(STORAGEDEPS)
	$(LINKDEPS) innfeed/hostaddr-t.o innfeed/main-test.o tap/basic.o \
	    $(FEEDOBJS) $(STORAGELIBS) $(LIBS)

# innfeed/response-t.c includes connection.c and fakes the rest of innfeed
# except buffer.o and misc.o.
innfeed/response-t.o: ../innfeed/connection.c

innfeed/response.t: innfeed/response-t.o tap/basic.o ../innfeed/buffer.o \
	    ../innfeed/misc.o $(LIBINN)
	$(LINK) innfeed/response-t.o tap/basic.o ../innfeed/buffer.o \
	    ../innfeed/misc.o $(LIBINN) $(LIBS)

lib/artnumber.t: lib/artnumber-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/artnumber-t.o tap/basic.o $(LIBINN)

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

lib/daemon.t: lib/daemon.o lib/daemon-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/daemon.o lib/daemon-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/date.t: lib/date-t.o tap/basic.o tap/string.o $(LIBINN)
	$(LINK) lib/date-t.o tap/basic.o tap/string.o $(LIBINN)

lib/dispatch.t: lib/dispatch-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/dispatch-t.o tap/basic.o $(LIBINN)

lib/fdflag.t: lib/fdflag-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/fdflag-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/getaddrinfo.t: lib/getaddrinfo.o lib/getaddrinfo-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/getaddrinfo.o lib/getaddrinfo-t.o tap/basic.o \
	    $(LIBINN) $(LIBS)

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

lib/inet_aton.t: lib/inet_aton.o lib/inet_aton-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inet_aton.o lib/inet_aton-t.o tap/basic.o $(LIBINN)

lib/inet_ntoa.t: lib/inet_ntoa.o lib/inet_ntoa-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inet_ntoa.o lib/inet_ntoa-t.o tap/basic.o $(LIBINN)

lib/inet_ntop.t: lib/inet_ntop.o lib/inet_ntop-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inet_ntop.o lib/inet_ntop-t.o tap/basic.o $(LIBINN)

lib/innconf.t: lib/innconf-t.o tap/basic.o tap/messages.o tap/string.o $(LIBINN)
	$(LINK) lib/innconf-t.o tap/basic.o tap/messages.o \
	    tap/string.o $(LIBINN) $(LIBS)

lib/inndcomm.t: lib/inndcomm-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inndcomm-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/inndcomm-pipe.t: lib/inndcomm-pipe-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/inndcomm-pipe-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/inndcomm-pipe-t.o: ../lib/inndcomm.c

lib/list.t: lib/list-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/list-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/md5.t: lib/md5-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/md5-t.o tap/basic.o $(LIBINN)

lib/messageid.t: lib/messageid-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/messageid-t.o tap/basic.o $(LIBINN)

lib/messages.t: lib/messages-t.o tap/basic.o tap/process.o tap/string.o $(LIBINN)
	$(LINK) lib/messages-t.o tap/basic.o tap/process.o tap/string.o \
	    $(LIBINN)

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

lib/newsuser.t: lib/newsuser-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/newsuser-t.o tap/basic.o $(LIBINN)

lib/pread.t: lib/pread.o lib/pread-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/pread.o lib/pread-t.o tap/basic.o $(LIBINN)

lib/pwrite.t: lib/pwrite.o lib/pwrite-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/pwrite.o lib/pwrite-t.o tap/basic.o $(LIBINN)

lib/qio.t: lib/qio-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/qio-t.o tap/basic.o $(LIBINN)

lib/readin.t: lib/readin-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/readin-t.o tap/basic.o $(LIBINN)

lib/reallocarray.t: lib/reallocarray.o lib/reallocarray-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/reallocarray.o lib/reallocarray-t.o tap/basic.o $(LIBINN)

lib/reservedfd.t: lib/reservedfd-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/reservedfd-t.o tap/basic.o $(LIBINN) $(LIBS)

lib/setenv.t: lib/setenv.o lib/setenv-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/setenv.o lib/setenv-t.o tap/basic.o $(LIBINN)

lib/setproctitle.t: lib/setproctitle-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/setproctitle-t.o tap/basic.o $(LIBINN)

lib/snprintf.t: lib/snprintf.o lib/snprintf-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/snprintf.o lib/snprintf-t.o tap/basic.o $(LIBINN)

lib/strlcat.t: lib/strlcat.o lib/strlcat-t.o tap/basic.o $(LIBINN)
	$(LINK) lib/strlcat.o lib/strlcat-t.o tap/basic.o $(LIBINN)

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

nnrpd/path-host.t: nnrpd/path-host-t.o ../nnrpd/virtual-path.o \
	    tap/basic.o $(LIBINN)
	$(LINK) nnrpd/path-host-t.o ../nnrpd/virtual-path.o tap/basic.o $(LIBINN)

nnrpd/protocol.t: nnrpd/protocol.t.in $(FIXSCRIPT)
	$(FIX) -i nnrpd/protocol.t.in

nnrpd/tls.t: nnrpd/tls.t.in $(FIXSCRIPT)
	$(FIX) -i nnrpd/tls.t.in

nnrpd/virtual-path.t: nnrpd/virtual-path.t.in $(FIXSCRIPT)
	$(FIX) -i nnrpd/virtual-path.t.in

nnrpd/tlscompress.t: nnrpd/tlscompress-t.o ../nnrpd/line.o ../nnrpd/zlib.o \
	    tap/basic.o $(LIBINN)
	$(LINK) nnrpd/tlscompress-t.o ../nnrpd/line.o ../nnrpd/zlib.o \
	    tap/basic.o $(LIBINN) $(SSL_LIBS) $(CRYPTO_LIBS) $(SASL_LIBS) \
	    $(ZLIB_LDFLAGS) $(ZLIB_LIBS) $(LIBS)

TRACKPOST_TEST_CFLAGS = $(CFLAGS) -Dpathconf=trackpost_pathconf

nnrpd/trackpost.o: ../nnrpd/trackpost.c
	$(CC) $(TRACKPOST_TEST_CFLAGS) -c -o $@ ../nnrpd/trackpost.c

nnrpd/trackpost.t: nnrpd/trackpost-t.o nnrpd/trackpost.o tap/basic.o $(LIBINN)
	$(LINK) nnrpd/trackpost-t.o nnrpd/trackpost.o tap/basic.o \
	    $(LIBINN) $(LIBS)

overview/api.t: overview/api-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/api-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

BUFFINDEXED_TEST_CFLAGS = $(CFLAGS) -DOVTYPE=buffindexed

overview/buffindexed-t.o: overview/overview-t.c
	$(CC) $(BUFFINDEXED_TEST_CFLAGS) -c -o $@ overview/overview-t.c

overview/buffindexed.t: overview/buffindexed-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/buffindexed-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/expire-hdr.t: overview/expire-hdr-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/expire-hdr-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/ovdb-compress.t: overview/ovdb-compress-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovdb-compress-t.o tap/basic.o $(STORAGELIBS) \
	    $(LIBS)

overview/ovdb.t: overview/ovdb-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovdb-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/ovsqlite.t: overview/ovsqlite-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovsqlite-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/ovsqlite-damage.t: overview/ovsqlite-damage-t.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovsqlite-damage-t.o $(STORAGELIBS) $(LIBS)

overview/ovsqlite-read.t: overview/ovsqlite-read-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovsqlite-read-t.o tap/basic.o $(STORAGELIBS) \
	    $(LIBS)
overview/ovsqlite-write.t: overview/ovsqlite-write-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/ovsqlite-write-t.o tap/basic.o $(STORAGELIBS) \
	    $(LIBS)

overview/tdx-group.t: overview/tdx-group-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/tdx-group-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

TRADINDEXED_TEST_CFLAGS = $(CFLAGS) -DOVTYPE=tradindexed

overview/tradindexed-t.o: overview/overview-t.c
	$(CC) $(TRADINDEXED_TEST_CFLAGS) -c -o $@ overview/overview-t.c

overview/tradindexed.t: overview/tradindexed-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/tradindexed-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

overview/xref.t: overview/xref-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) overview/xref-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

perl/minimum-version.t: perl/minimum-version.t.in $(FIXSCRIPT)
	$(FIX) -i perl/minimum-version.t.in

ARCHIVE_TEST_CFLAGS = $(CFLAGS) -DTESTING -Dmain=archive_program_main \
                      -Dbuffer_append=archive_test_append

storage/archive-test.o: Makefile ../backends/archive.c ../backends/archive.o
	$(CC) $(ARCHIVE_TEST_CFLAGS) -c -o $@ ../backends/archive.c

storage/archive-path.t: storage/archive-path-t.o storage/archive-test.o \
	    tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) storage/archive-path-t.o storage/archive-test.o tap/basic.o \
	    $(STORAGELIBS) $(LIBSTORAGE) $(LIBS)

storage/caf.t: storage/caf-t.o tap/basic.o $(STORAGEDEPS)
	$(LINKDEPS) storage/caf-t.o tap/basic.o $(STORAGELIBS) $(LIBS)

storage/cancel-tombstone.t: storage/cancel-tombstone-t.o tap/basic.o \
	    $(STORAGEDEPS)
	$(LINKDEPS) storage/cancel-tombstone-t.o tap/basic.o \
	    $(STORAGELIBS) $(LIBS)

innfeed/template.t: innfeed/template-t.o ../innfeed/template.o tap/basic.o \
	    $(LIBINN)
	$(LINK) innfeed/template-t.o ../innfeed/template.o tap/basic.o \
	    $(LIBINN) $(LIBS)

util/innbind.t: util/innbind-t.o tap/basic.o $(LIBINN)
	$(LINK) util/innbind-t.o tap/basic.o $(LIBINN) $(LIBS)

##  Sources compiled by the default rule.  The depend target also scans the
##  test copies built with their own compiler flags and object names.

SOURCES	= authprogs/ident-read.c authprogs/ident-response-t.c \
	  authprogs/ident-t.c \
	  clients/getlist-active.c \
	  expire/tombstone-hisexpire-t.c expire/tombstone-t.c \
	  innd/artparse-t.c innd/chan-t.c innd/discard-t.c innd/fakeinnd.c \
	  innd/hooks-t.c innd/maxartsize-t.c innd/peer-limit-t.c \
	  innd/program-feed-t.c innd/takethis-fail-t.c innd/xbatch-t.c \
	  innfeed/article-t.c innfeed/buffer-limits-t.c innfeed/buffer-t.c \
	  innfeed/endpoint-t.c innfeed/hostaddr-t.c innfeed/response-t.c \
	  innfeed/template-t.c \
	  lib/artnumber-t.c lib/asprintf-t.c lib/bloom-hiswalk-t.c \
	  lib/bloom-t.c lib/buffer-t.c lib/canlock-t.c lib/concat-t.c \
	  lib/conffile-t.c lib/confparse-t.c lib/daemon-t.c lib/date-t.c \
	  lib/dbz-t.c lib/dispatch-t.c lib/fakewrite.c lib/fdflag-t.c \
	  lib/getaddrinfo-t.c lib/getnameinfo-t.c lib/hash-t.c \
	  lib/hashtab-t.c lib/headers-t.c lib/hex-t.c \
	  lib/hissqlite-convert-t.c lib/hissqlite-t.c lib/history-bench.c \
	  lib/inet_aton-t.c lib/inet_ntoa-t.c lib/inet_ntop-t.c \
	  lib/innconf-t.c lib/inndcomm-pipe-t.c lib/inndcomm-t.c \
	  lib/list-t.c lib/md5-t.c \
	  lib/messageid-t.c \
	  lib/messages-t.c lib/mkstemp-t.c lib/network/addr-ipv4-t.c \
	  lib/network/addr-ipv6-t.c lib/network/client-t.c \
	  lib/network/server-t.c lib/newsuser-t.c lib/pread-t.c lib/pwrite-t.c \
	  lib/qio-t.c \
	  lib/readin-t.c lib/reallocarray-t.c lib/reservedfd-t.c \
	  lib/setenv-t.c lib/setproctitle-t.c lib/snprintf-t.c \
	  lib/strlcat-t.c lib/strlcpy-t.c lib/tst-t.c lib/uwildmat-t.c \
	  lib/vector-t.c lib/wire-t.c lib/xmalloc.c lib/xwrite-t.c \
	  nnrpd/auth-ext-t.c nnrpd/path-host-t.c nnrpd/tlscompress-t.c \
	  nnrpd/trackpost-t.c overview/api-t.c overview/expire-hdr-t.c \
	  overview/ovdb-compress-t.c overview/ovdb-t.c \
	  overview/ovsqlite-damage-t.c overview/ovsqlite-read-t.c \
	  overview/ovsqlite-t.c overview/ovsqlite-write-t.c \
	  overview/tdx-group-t.c overview/xref-t.c runtests.c \
	  storage/archive-path-t.c storage/caf-t.c \
	  storage/cancel-tombstone-t.c tap/basic.c tap/float.c tap/messages.c \
	  tap/process.c tap/string.c util/innbind-t.c

depend: Makefile $(SOURCES)
	set -- '$(CFLAGS)' $(SOURCES); \
	for obj in $(LIBTEST_OBJECTS); do \
	    set -- "$$@" --rule "$$obj" "../$${obj%.o}.c" '$(LIBTEST_CFLAGS)'; \
	done; \
	$(MAKEDEPEND) "$$@" \
	    --rule authprogs/ident-program.o ../authprogs/ident.c \
	        '$(IDENT_TEST_CFLAGS)' \
	    --rule innd/chan-test.o ../innd/chan.c '$(CHAN_TEST_CFLAGS)' \
	    --rule innd/peer-limit-rc.o ../innd/rc.c \
	        '$(PEER_LIMIT_TEST_CFLAGS)' \
	    --rule innd/perl-hook-test.o ../innd/perl.c \
	        '$(HOOK_TEST_CFLAGS)' \
	    --rule storage/archive-test.o ../backends/archive.c \
	        '$(ARCHIVE_TEST_CFLAGS)' \
	    --rule nnrpd/trackpost.o ../nnrpd/trackpost.c \
	        '$(TRACKPOST_TEST_CFLAGS)' \
	    --rule innd/nc-xbatch-test.o ../innd/nc.c '$(XBATCH_TEST_CFLAGS)' \
	    --rule innfeed/main-test.o ../innfeed/main.c \
	        '$(INNFEED_MAIN_TEST_CFLAGS)' \
	    --rule overview/buffindexed-t.o overview/overview-t.c \
	        '$(BUFFINDEXED_TEST_CFLAGS)' \
	    --rule overview/tradindexed-t.o overview/overview-t.c \
	        '$(TRADINDEXED_TEST_CFLAGS)'

# DO NOT DELETE THIS LINE -- make depend depends on it.
authprogs/ident-read.o: authprogs/ident-read.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
authprogs/ident-response-t.o: authprogs/ident-response-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/network.h \
  ../include/inn/portable-socket.h tap/basic.h tap/macros.h
authprogs/ident-t.o: authprogs/ident-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/messages.h \
  ../include/inn/network.h ../include/inn/portable-socket.h \
  ../include/inn/portable-stdbool.h ../include/inn/xwrite.h tap/basic.h \
  tap/macros.h
clients/getlist-active.o: clients/getlist-active.c \
  clients/../../frontends/getlist.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/qio.h ../include/inn/vector.h
expire/tombstone-hisexpire-t.o: expire/tombstone-hisexpire-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/hashtab.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/history.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/tombstone.h tap/basic.h \
  tap/macros.h
expire/tombstone-t.o: expire/tombstone-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/hashtab.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h \
  ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/tombstone.h tap/basic.h tap/macros.h
innd/artparse-t.o: innd/artparse-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h \
  ../include/inn/vector.h ../include/inn/wire.h tap/basic.h tap/macros.h \
  innd/../../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/history.h \
  ../include/inn/nntp.h ../include/inn/paths.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/timer.h
innd/chan-t.o: innd/chan-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h tap/basic.h tap/macros.h innd/../../innd/innd.h \
  ../include/portable/sd-daemon.h ../include/portable/socket.h \
  ../include/portable/getaddrinfo.h ../include/portable/getnameinfo.h \
  ../include/inn/history.h ../include/inn/messages.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/timer.h ../include/inn/vector.h
innd/discard-t.o: innd/discard-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h tap/basic.h tap/macros.h tap/messages.h \
  innd/../../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/history.h \
  ../include/inn/messages.h ../include/inn/nntp.h ../include/inn/paths.h \
  ../include/inn/storage.h ../include/inn/options.h ../include/inn/timer.h \
  ../include/inn/vector.h
innd/fakeinnd.o: innd/fakeinnd.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  innd/../../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/buffer.h \
  ../include/inn/portable-stdbool.h ../include/inn/history.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/nntp.h ../include/inn/paths.h \
  ../include/inn/storage.h ../include/inn/options.h ../include/inn/timer.h \
  ../include/inn/vector.h
innd/hooks-t.o: innd/hooks-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  innd/../../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/buffer.h \
  ../include/inn/portable-stdbool.h ../include/inn/history.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/nntp.h ../include/inn/paths.h \
  ../include/inn/storage.h ../include/inn/options.h ../include/inn/timer.h \
  ../include/inn/vector.h ../include/inn/innconf.h ../include/innperl.h \
  ../include/config.h tap/basic.h tap/macros.h
innd/maxartsize-t.o: innd/maxartsize-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/buffer.h \
  ../include/inn/portable-stdbool.h ../include/inn/fdflag.h \
  ../include/inn/portable-socket.h ../include/inn/history.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/innconf.h ../include/inn/messages.h tap/basic.h \
  tap/macros.h tap/messages.h innd/../../innd/innd.h \
  ../include/portable/sd-daemon.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/timer.h ../include/inn/vector.h ../include/innperl.h \
  ../include/config.h
innd/peer-limit-t.o: innd/peer-limit-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h innd/../../innd/innd.h \
  ../include/portable/sd-daemon.h ../include/inn/buffer.h \
  ../include/inn/portable-stdbool.h ../include/inn/history.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/nntp.h ../include/inn/paths.h \
  ../include/inn/storage.h ../include/inn/options.h ../include/inn/timer.h \
  ../include/inn/vector.h ../include/inn/innconf.h tap/basic.h \
  tap/macros.h
innd/program-feed-t.o: innd/program-feed-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  tap/basic.h tap/macros.h innd/../../innd/innd.h \
  ../include/portable/sd-daemon.h ../include/portable/socket.h \
  ../include/portable/getaddrinfo.h ../include/portable/getnameinfo.h \
  ../include/inn/history.h ../include/inn/messages.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/timer.h ../include/inn/vector.h
innd/takethis-fail-t.o: innd/takethis-fail-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/buffer.h \
  ../include/inn/portable-stdbool.h ../include/inn/fdflag.h \
  ../include/inn/portable-socket.h ../include/inn/history.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/innconf.h ../include/inn/messages.h \
  ../include/inn/storage.h ../include/inn/options.h tap/basic.h \
  tap/macros.h tap/messages.h innd/../../innd/innd.h \
  ../include/portable/sd-daemon.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/timer.h ../include/inn/vector.h \
  ../include/innperl.h ../include/config.h
innd/xbatch-t.o: innd/xbatch-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h tap/basic.h tap/macros.h \
  innd/../../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/buffer.h \
  ../include/inn/history.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/nntp.h ../include/inn/paths.h \
  ../include/inn/storage.h ../include/inn/options.h ../include/inn/timer.h \
  ../include/inn/vector.h innd/xbatch-io.h
innfeed/article-t.o: innfeed/article-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/mmap.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/storage.h \
  ../include/inn/options.h tap/basic.h tap/macros.h \
  innfeed/../../innfeed/article.h innfeed/../../innfeed/misc.h \
  innfeed/../../innfeed/buffer.h innfeed/../../innfeed/endpoint.h \
  innfeed/../../innfeed/innfeed.h ../include/inn/timer.h
innfeed/buffer-limits-t.o: innfeed/buffer-limits-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h \
  innfeed/../../innfeed/buffer.h innfeed/../../innfeed/misc.h
innfeed/buffer-t.o: innfeed/buffer-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h \
  innfeed/../../innfeed/buffer.h innfeed/../../innfeed/misc.h
innfeed/endpoint-t.o: innfeed/endpoint-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h tap/basic.h tap/macros.h \
  innfeed/../../innfeed/buffer.h innfeed/../../innfeed/misc.h \
  innfeed/../../innfeed/configfile.h innfeed/../../innfeed/endpoint.h \
  innfeed/../../innfeed/host.h innfeed/../../innfeed/innfeed.h \
  ../include/inn/timer.h
innfeed/hostaddr-t.o: innfeed/hostaddr-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/innconf.h \
  ../include/inn/macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/network.h \
  ../include/inn/portable-socket.h tap/basic.h tap/macros.h \
  innfeed/../../innfeed/article.h innfeed/../../innfeed/misc.h \
  innfeed/../../innfeed/buffer.h innfeed/../../innfeed/configfile.h \
  innfeed/../../innfeed/connection.h innfeed/../../innfeed/endpoint.h \
  innfeed/../../innfeed/host.h innfeed/../../innfeed/innfeed.h \
  ../include/inn/timer.h innfeed/../../innfeed/innlistener.h \
  innfeed/../../innfeed/tape.h innfeed/../../innfeed/host.c \
  innfeed/../../innfeed/innfeed.h ../include/inn/version.h \
  innfeed/../../innfeed/article.h innfeed/../../innfeed/buffer.h \
  innfeed/../../innfeed/configfile.h innfeed/../../innfeed/connection.h \
  innfeed/../../innfeed/endpoint.h innfeed/../../innfeed/host.h \
  innfeed/../../innfeed/innlistener.h innfeed/../../innfeed/tape.h
innfeed/response-t.o: innfeed/response-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/paths.h \
  tap/basic.h tap/macros.h innfeed/../../innfeed/connection.c \
  innfeed/../../innfeed/innfeed.h ../include/inn/timer.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/fdflag.h \
  ../include/inn/portable-socket.h ../include/inn/network.h \
  innfeed/../../innfeed/article.h innfeed/../../innfeed/misc.h \
  innfeed/../../innfeed/buffer.h innfeed/../../innfeed/configfile.h \
  innfeed/../../innfeed/connection.h innfeed/../../innfeed/endpoint.h \
  innfeed/../../innfeed/host.h
innfeed/template-t.o: innfeed/template-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  innfeed/../../innfeed/template.h tap/basic.h tap/macros.h tap/string.h
lib/artnumber-t.o: lib/artnumber-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h
lib/asprintf-t.o: lib/asprintf-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/bloom-hiswalk-t.o: lib/bloom-hiswalk-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/bloom.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/history.h ../include/inn/messages.h \
  ../include/inn/storage.h ../include/inn/options.h tap/basic.h \
  tap/macros.h
lib/bloom-t.o: lib/bloom-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/bloom.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  tap/basic.h tap/macros.h
lib/buffer-t.o: lib/buffer-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/xwrite.h tap/basic.h tap/macros.h
lib/canlock-t.o: lib/canlock-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/secrets.h \
  ../include/inn/vector.h tap/basic.h tap/macros.h
lib/concat-t.o: lib/concat-t.c ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/system.h ../include/inn/xmalloc.h ../include/inn/xwrite.h \
  tap/basic.h tap/macros.h
lib/conffile-t.o: lib/conffile-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/conffile.h ../include/portable/macros.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h tap/basic.h tap/macros.h
lib/confparse-t.o: lib/confparse-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/confparse.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h \
  ../include/inn/vector.h tap/basic.h tap/macros.h tap/float.h \
  tap/messages.h
lib/daemon-t.o: lib/daemon-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/date-t.o: lib/date-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h \
  tap/string.h
lib/dbz-t.o: lib/dbz-t.c ../include/portable/system.h ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/macros.h \
  ../include/portable/stdbool.h ../include/inn/dbz.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h tap/basic.h tap/macros.h
lib/dispatch-t.o: lib/dispatch-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/dispatch.h ../include/inn/vector.h tap/basic.h \
  tap/macros.h
lib/fakewrite.o: lib/fakewrite.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/uio.h ../include/inn/macros.h lib/fakewrite.h
lib/fdflag-t.o: lib/fdflag-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/fdflag.h \
  ../include/inn/portable-socket.h ../include/inn/portable-stdbool.h \
  tap/basic.h tap/macros.h
lib/getaddrinfo-t.o: lib/getaddrinfo-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h tap/basic.h tap/macros.h
lib/getnameinfo-t.o: lib/getnameinfo-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/xmalloc.h \
  ../include/inn/system.h tap/basic.h tap/macros.h
lib/hash-t.o: lib/hash-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h
lib/hashtab-t.o: lib/hashtab-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/hashtab.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h tap/basic.h \
  tap/macros.h
lib/headers-t.o: lib/headers-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h
lib/hex-t.o: lib/hex-t.c ../include/portable/system.h ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/macros.h \
  ../include/portable/stdbool.h ../include/inn/utility.h \
  ../include/inn/macros.h tap/basic.h tap/macros.h
lib/hissqlite-convert-t.o: lib/hissqlite-convert-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/history.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/innconf.h ../include/inn/messages.h \
  ../include/inn/storage.h ../include/inn/options.h tap/basic.h \
  tap/macros.h
lib/hissqlite-t.o: lib/hissqlite-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/history.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/storage.h \
  ../include/inn/options.h tap/basic.h tap/macros.h
lib/history-bench.o: lib/history-bench.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/history.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/innconf.h ../include/inn/messages.h \
  ../include/inn/options.h ../include/inn/storage.h
lib/inet_aton-t.o: lib/inet_aton-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h tap/basic.h tap/macros.h
lib/inet_ntoa-t.o: lib/inet_ntoa-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h tap/basic.h tap/macros.h
lib/inet_ntop-t.o: lib/inet_ntop-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h tap/basic.h tap/macros.h
lib/innconf-t.o: lib/innconf-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/messages.h tap/basic.h \
  tap/macros.h tap/messages.h
lib/inndcomm-pipe-t.o: lib/inndcomm-pipe-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/inndcomm.h ../include/inn/system.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/xwrite.h tap/basic.h tap/macros.h \
  lib/../../lib/inndcomm.c ../include/portable/socket.h \
  ../include/inn/innconf.h ../include/inn/paths.h
lib/inndcomm-t.o: lib/inndcomm-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/portable/socket-unix.h \
  ../include/inn/fdflag.h ../include/inn/portable-socket.h \
  ../include/inn/portable-stdbool.h ../include/inn/innconf.h \
  ../include/inn/macros.h ../include/inn/inndcomm.h \
  ../include/inn/system.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/xmalloc.h ../include/inn/xwrite.h ../include/inn/paths.h \
  tap/basic.h tap/macros.h
lib/list-t.o: lib/list-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/list.h \
  ../include/inn/messages.h tap/basic.h tap/macros.h
lib/md5-t.o: lib/md5-t.c ../include/portable/system.h ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/macros.h \
  ../include/portable/stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/md5.h \
  tap/basic.h tap/macros.h
lib/messageid-t.o: lib/messageid-t.c ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/system.h ../include/inn/xmalloc.h ../include/inn/xwrite.h \
  tap/basic.h tap/macros.h
lib/messages-t.o: lib/messages-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/macros.h ../include/inn/messages.h \
  ../include/inn/xmalloc.h ../include/inn/system.h tap/basic.h \
  tap/macros.h tap/process.h
lib/mkstemp-t.o: lib/mkstemp-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/network/addr-ipv4-t.o: lib/network/addr-ipv4-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/network.h \
  ../include/inn/portable-socket.h ../include/inn/portable-stdbool.h \
  tap/basic.h tap/macros.h
lib/network/addr-ipv6-t.o: lib/network/addr-ipv6-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/network.h \
  ../include/inn/portable-socket.h ../include/inn/portable-stdbool.h \
  tap/basic.h tap/macros.h
lib/network/client-t.o: lib/network/client-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/macros.h \
  ../include/inn/messages.h ../include/inn/network.h \
  ../include/inn/portable-socket.h ../include/inn/portable-stdbool.h \
  tap/basic.h tap/macros.h
lib/network/server-t.o: lib/network/server-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/fdflag.h \
  ../include/inn/portable-socket.h ../include/inn/portable-stdbool.h \
  ../include/inn/macros.h ../include/inn/messages.h \
  ../include/inn/network.h tap/basic.h tap/macros.h
lib/newsuser-t.o: lib/newsuser-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/newsuser.h tap/basic.h tap/macros.h
lib/pread-t.o: lib/pread-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h tap/basic.h tap/macros.h
lib/pwrite-t.o: lib/pwrite-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/messages.h tap/basic.h tap/macros.h
lib/qio-t.o: lib/qio-t.c ../include/portable/system.h ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/macros.h \
  ../include/portable/stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/qio.h \
  tap/basic.h tap/macros.h
lib/readin-t.o: lib/readin-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h
lib/reallocarray-t.o: lib/reallocarray-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/reservedfd-t.o: lib/reservedfd-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h
lib/setenv-t.o: lib/setenv-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/setproctitle-t.o: lib/setproctitle-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/setproctitle.h ../include/inn/messages.h tap/basic.h \
  tap/macros.h
lib/snprintf-t.o: lib/snprintf-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/strlcat-t.o: lib/strlcat-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/strlcpy-t.o: lib/strlcpy-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h
lib/tst-t.o: lib/tst-t.c ../include/portable/system.h ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/macros.h \
  ../include/portable/stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/tst.h tap/basic.h tap/macros.h
lib/uwildmat-t.o: lib/uwildmat-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h
lib/vector-t.o: lib/vector-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/vector.h ../include/inn/xmalloc.h ../include/inn/system.h \
  tap/basic.h tap/macros.h tap/string.h
lib/wire-t.o: lib/wire-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/wire.h tap/basic.h tap/macros.h
lib/xmalloc.o: lib/xmalloc.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/xmalloc.h ../include/inn/system.h lib/../../lib/xmalloc.c \
  ../include/inn/messages.h
lib/xwrite-t.o: lib/xwrite-t.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/uio.h ../include/inn/xwrite.h lib/fakewrite.h \
  tap/basic.h tap/macros.h
nnrpd/auth-ext-t.o: nnrpd/auth-ext-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/messages.h tap/basic.h tap/macros.h tap/messages.h \
  tap/string.h nnrpd/../../nnrpd/nnrpd.h ../include/portable/socket.h \
  ../include/portable/getaddrinfo.h ../include/portable/getnameinfo.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/qio.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/timer.h ../include/inn/vector.h
nnrpd/path-host-t.o: nnrpd/path-host-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  nnrpd/../../nnrpd/nnrpd.h ../include/portable/socket.h \
  ../include/portable/getaddrinfo.h ../include/portable/getnameinfo.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/qio.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/timer.h ../include/inn/vector.h \
  tap/basic.h tap/macros.h
nnrpd/tlscompress-t.o: nnrpd/tlscompress-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h nnrpd/../../nnrpd/nnrpd.h ../include/portable/socket.h \
  ../include/portable/getaddrinfo.h ../include/portable/getnameinfo.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/qio.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/timer.h ../include/inn/vector.h \
  nnrpd/../../nnrpd/tls.h
nnrpd/trackpost-t.o: nnrpd/trackpost-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/nntp.h \
  tap/basic.h tap/macros.h nnrpd/../../nnrpd/nnrpd.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/paths.h \
  ../include/inn/qio.h ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/timer.h ../include/inn/vector.h
overview/api-t.o: overview/api-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/hashtab.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/innconf.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/overview.h \
  ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/vector.h tap/basic.h tap/macros.h
overview/expire-hdr-t.o: overview/expire-hdr-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/vector.h tap/basic.h \
  tap/macros.h overview/../../storage/ovinterface.h \
  ../include/inn/history.h ../include/inn/ov.h
overview/ovdb-compress-t.o: overview/ovdb-compress-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h \
  ../include/inn/overview.h ../include/inn/storage.h \
  ../include/inn/options.h tap/basic.h tap/macros.h
overview/ovdb-t.o: overview/ovdb-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/ov.h \
  ../include/inn/history.h ../include/inn/storage.h \
  ../include/inn/options.h tap/basic.h tap/macros.h \
  ../include/../storage/ovdb/ovdb.h
overview/ovsqlite-damage-t.o: overview/ovsqlite-damage-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/ov.h \
  ../include/inn/history.h ../include/inn/storage.h \
  ../include/inn/options.h
overview/ovsqlite-read-t.o: overview/ovsqlite-read-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/hashtab.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/innconf.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/ov.h ../include/inn/history.h \
  ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/vector.h tap/basic.h tap/macros.h
overview/ovsqlite-t.o: overview/ovsqlite-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/ov.h \
  ../include/inn/history.h ../include/inn/storage.h \
  ../include/inn/options.h tap/basic.h tap/macros.h
overview/ovsqlite-write-t.o: overview/ovsqlite-write-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/ov.h \
  ../include/inn/history.h ../include/inn/storage.h \
  ../include/inn/options.h tap/basic.h tap/macros.h
overview/tdx-group-t.o: overview/tdx-group-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h tap/basic.h \
  tap/macros.h overview/../../storage/tradindexed/tdx-private.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/storage.h \
  ../include/inn/options.h \
  overview/../../storage/tradindexed/tdx-structure.h
overview/xref-t.o: overview/xref-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h \
  ../include/inn/overview.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/vector.h ../include/inn/wire.h \
  tap/basic.h tap/macros.h
runtests.o: runtests.c
storage/archive-path-t.o: storage/archive-path-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/concat.h ../include/inn/macros.h ../include/inn/xmalloc.h \
  ../include/inn/system.h tap/basic.h tap/macros.h
storage/caf-t.o: storage/caf-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h tap/basic.h tap/macros.h \
  storage/../../storage/timecaf/caf.h
storage/cancel-tombstone-t.o: storage/cancel-tombstone-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h \
  ../include/inn/storage.h ../include/inn/options.h tap/basic.h \
  tap/macros.h
tap/basic.o: tap/basic.c tap/basic.h tap/macros.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/portable-stdbool.h \
  ../include/inn/system.h ../include/inn/xmalloc.h ../include/inn/xwrite.h
tap/float.o: tap/float.c tap/basic.h tap/macros.h tap/float.h
tap/messages.o: tap/messages.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/messages.h tap/macros.h tap/messages.h tap/string.h
tap/process.o: tap/process.c ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/system.h ../include/portable/macros.h \
  ../include/portable/stdbool.h tap/basic.h tap/macros.h tap/process.h \
  tap/string.h
tap/string.o: tap/string.c ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/system.h ../include/portable/macros.h \
  ../include/portable/stdbool.h tap/basic.h tap/macros.h tap/string.h
util/innbind-t.o: util/innbind-t.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/messages.h tap/basic.h \
  tap/macros.h
lib/asprintf.o: ../lib/asprintf.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
lib/daemon.o: ../lib/daemon.c ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/system.h ../include/portable/macros.h \
  ../include/portable/stdbool.h
lib/getaddrinfo.o: ../lib/getaddrinfo.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h
lib/getnameinfo.o: ../lib/getnameinfo.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h
lib/inet_aton.o: ../lib/inet_aton.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h
lib/inet_ntoa.o: ../lib/inet_ntoa.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h
lib/inet_ntop.o: ../lib/inet_ntop.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h
lib/mkstemp.o: ../lib/mkstemp.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
lib/pread.o: ../lib/pread.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
lib/pwrite.o: ../lib/pwrite.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
lib/reallocarray.o: ../lib/reallocarray.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h ../include/portable/system.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
lib/setenv.o: ../lib/setenv.c ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/system.h ../include/portable/macros.h \
  ../include/portable/stdbool.h
lib/snprintf.o: ../lib/snprintf.c ../include/config.h \
  ../include/inn/macros.h ../include/inn/portable-macros.h \
  ../include/inn/options.h ../include/inn/system.h \
  ../include/portable/stdbool.h
lib/strlcat.o: ../lib/strlcat.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
lib/strlcpy.o: ../lib/strlcpy.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h
lib/xwrite.o: ../lib/xwrite.c ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/system.h ../include/portable/macros.h \
  ../include/portable/stdbool.h ../include/portable/uio.h \
  ../include/inn/xwrite.h
authprogs/ident-program.o: ../authprogs/ident.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/network.h \
  ../include/inn/portable-socket.h ../include/inn/portable-getaddrinfo.h \
  ../include/inn/portable-getnameinfo.h ../authprogs/libinnauth.h \
  ../include/portable/socket.h
innd/chan-test.o: ../innd/chan.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/fdflag.h ../include/inn/portable-socket.h \
  ../include/inn/system.h ../include/inn/portable-getaddrinfo.h \
  ../include/inn/portable-getnameinfo.h ../include/inn/portable-stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/network.h ../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/portable/socket.h ../include/inn/buffer.h \
  ../include/inn/history.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/xmalloc.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/nntp.h ../include/inn/paths.h \
  ../include/inn/storage.h ../include/inn/options.h ../include/inn/timer.h \
  ../include/inn/vector.h
innd/peer-limit-rc.o: ../innd/rc.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/fdflag.h \
  ../include/inn/portable-socket.h ../include/inn/portable-stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/network-innbind.h ../include/inn/network.h \
  ../include/inn/vector.h ../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/inn/buffer.h ../include/inn/history.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/timer.h
innd/perl-hook-test.o: ../innd/perl.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/wire.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../innd/innd.h \
  ../include/portable/sd-daemon.h ../include/portable/socket.h \
  ../include/portable/getaddrinfo.h ../include/portable/getnameinfo.h \
  ../include/inn/buffer.h ../include/inn/history.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/timer.h ../include/inn/vector.h ../include/ppport.h \
  ../include/innperl.h ../include/config.h
storage/archive-test.o: ../backends/archive.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/buffer.h ../include/inn/portable-stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h ../include/inn/libinn.h \
  ../include/inn/concat.h ../include/inn/xmalloc.h ../include/inn/system.h \
  ../include/inn/xwrite.h ../include/inn/messages.h ../include/inn/paths.h \
  ../include/inn/qio.h ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/vector.h ../include/inn/wire.h
nnrpd/trackpost.o: ../nnrpd/trackpost.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../nnrpd/nnrpd.h ../include/portable/socket.h \
  ../include/portable/getaddrinfo.h ../include/portable/getnameinfo.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h ../include/inn/nntp.h \
  ../include/inn/paths.h ../include/inn/qio.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/timer.h ../include/inn/vector.h
innd/nc-xbatch-test.o: ../innd/nc.c innd/xbatch-io.h \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/innconf.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/qio.h \
  ../include/inn/version.h ../innd/innd.h ../include/portable/sd-daemon.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/inn/buffer.h \
  ../include/inn/history.h ../include/inn/libinn.h ../include/inn/concat.h \
  ../include/inn/xmalloc.h ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/nntp.h ../include/inn/paths.h \
  ../include/inn/storage.h ../include/inn/options.h ../include/inn/timer.h \
  ../include/inn/vector.h
innfeed/main-test.o: ../innfeed/main.c ../include/portable/system.h \
  ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../innfeed/innfeed.h ../include/inn/timer.h ../include/inn/macros.h \
  ../include/portable/socket.h ../include/portable/getaddrinfo.h \
  ../include/portable/getnameinfo.h ../include/portable/socket-unix.h \
  ../include/inn/innconf.h ../include/inn/portable-stdbool.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/storage.h \
  ../include/inn/options.h ../include/inn/version.h ../innfeed/article.h \
  ../innfeed/misc.h ../innfeed/buffer.h ../innfeed/configfile.h \
  ../innfeed/connection.h ../innfeed/endpoint.h ../innfeed/host.h \
  ../innfeed/innlistener.h ../innfeed/tape.h ../innfeed/template.h
overview/buffindexed-t.o: overview/overview-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/hashtab.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/innconf.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/ov.h ../include/inn/history.h \
  ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/vector.h tap/basic.h tap/macros.h \
  ../include/../storage/buffindexed/buffindexed.h \
  ../include/../storage/tradindexed/tradindexed.h
overview/tradindexed-t.o: overview/overview-t.c \
  ../include/portable/system.h ../include/config.h ../include/inn/macros.h \
  ../include/inn/portable-macros.h ../include/inn/options.h \
  ../include/inn/system.h ../include/portable/stdbool.h \
  ../include/portable/macros.h ../include/portable/stdbool.h \
  ../include/inn/hashtab.h ../include/inn/macros.h \
  ../include/inn/portable-stdbool.h ../include/inn/innconf.h \
  ../include/inn/libinn.h ../include/inn/concat.h ../include/inn/xmalloc.h \
  ../include/inn/system.h ../include/inn/xwrite.h \
  ../include/inn/messages.h ../include/inn/ov.h ../include/inn/history.h \
  ../include/inn/storage.h ../include/inn/options.h \
  ../include/inn/vector.h tap/basic.h tap/macros.h \
  ../include/../storage/buffindexed/buffindexed.h \
  ../include/../storage/tradindexed/tradindexed.h

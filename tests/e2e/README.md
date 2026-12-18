# End-to-end protocol tests

These tests run INN's programs as separate processes and talk to them over real
TCP connections. They complement the TAP suite in `tests/`, which tests
functions and libraries from the inside.

Each test builds a throwaway INN site in a temporary directory: an `inn.conf`
with `pathnews` pointing there, `innd` listening on a free port of 127.0.0.1, a
small `active` file and an empty history database. The test starts `innd -f`,
talks to it, and stops it with `ctlinnd shutdown`. Nothing outside the temporary
directory is touched, and the sites of different tests don't share anything.

The tests are written in Go and use the
[nntp-testkit](https://github.com/go-while/nntp-testkit) library, which only
needs the Go standard library:

- `client`: a strict NNTP client that fails on bare LF line ends, bad
  dot-stuffing, a missing `.` terminator, or stray bytes after a reply.
- `fakeserver`: fake peers and upstream servers for INN's own clients. They can
  defer or reject articles, refuse streaming, drop the connection in the middle
  of a reply, send replies slowly, or behave like specific real-world servers.
- `proc`: starts and stops `innd`, and prints its output when a test fails.
- `conformance`: black-box RFC 3977, 4643 and 4644 checks against any NNTP
  address, each on its own connection with the strict client.

## What is covered

| test | INN programs | what it checks |
|---|---|---|
| `TestReaderGreeting` | innd, nnrpd | a connection from 127.0.0.1 goes to nnrpd: 200 greeting, CAPABILITIES |
| `TestPostAndRead` | innd, nnrpd | POST, then GROUP, ARTICLE, HEAD, BODY, STAT, OVER, LISTGROUP, HDR and NEWNEWS on the result, with lines that need dot-stuffing |
| `TestPeerIHAVE` | innd | IHAVE from a peer (127.0.0.2), duplicate offer gets 435 |
| `TestPeerStreaming` | innd | MODE STREAM, pipelined CHECK and TAKETHIS, 438 and 439 for held articles |
| `TestPeerSocketBuffers` | innd | innd's end of a peer connection keeps the kernel's socket buffers by default and gets `peerrcvbufsize` and `peersndbufsize` when set (#65; reads them with `ss -tm`, Linux only) |
| `TestSIGTERMWhileIdle` | innd | an idle innd exits on SIGTERM |
| `TestSIGTERMWhileBusy` | innd, Perl filter | a SIGTERM received while innd is busy in a slow `filter_art` takes effect once the filter returns, not at the next connection |
| `TestSIGTERMUnderLoad` | innd | innd exits with status 0 on SIGTERM while peers and readers connect |
| `TestFilterHeadPerl` | innd, Perl filter | `filter_art` gets the whole header in `$hdr{__HEAD__}` (#73), byte for byte, and can reject on a header field innd does not know (437, 439, syslog) |
| `TestFilterHeadPython` | innd, Python filter | the same with `art['__HEAD__']`; skipped when innd was built without Python |
| `TestConformanceReader` | innd, nnrpd | nntp-testkit's RFC 3977 checks against nnrpd with a strict client: greeting, CAPABILITIES, GROUP, LISTGROUP, NEXT/LAST, ARTICLE/HEAD/BODY/STAT, the 412/420/423/430 errors, LIST variants, OVER, DATE, HELP, QUIT, POST, and IHAVE with the `I` permission |
| `TestConformanceReaderAuth` | innd, nnrpd, ckpasswd | the RFC 4643 AUTHINFO checks, then the reader checks after logging in |
| `TestConformancePeer` | innd, nnrpd | the RFC 4644 and IHAVE checks against innd itself (127.0.0.1 listed as a streaming peer): MODE STREAM, pipelined CHECK, TAKETHIS, duplicates, malformed IHAVE; reader checks via MODE READER |
| `TestAuthinfo` | innd, nnrpd, ckpasswd | AUTHINFO USER/PASS: 480 before, 481 for a wrong password, 281, then no AUTHINFO in CAPABILITIES and 502 for another (RFC 4643) |
| `TestAuthProgramTimeout` | innd, nnrpd | an authenticator that writes nothing for `program_timeout` seconds (readers.conf, default 5) is killed and AUTHINFO gets 481; with a longer `program_timeout` a slow one succeeds (#131) |
| `TestAcceptedSizeLongConnection` | innd | the "accepted size" innd logs when a feed closes equals the sum of the articles' `:bytes` after about 40 MB in one connection (#366; reads the journal, skipped without access) |
| `TestStartTLS` | innd, nnrpd | STARTTLS: 382, TLS with the site's certificate, no STARTTLS in CAPABILITIES afterwards, reading and posting over TLS, 502 for a second STARTTLS (RFC 4642) |
| `TestAuthinfoRequiresTLS` | innd, nnrpd, ckpasswd | with `require_encryption`, AUTHINFO gets 483 before STARTTLS and works after it |
| `TestStartTLSWithoutCertificate` | innd, nnrpd | without a certificate, STARTTLS gets 580 and the connection goes on without TLS |
| `TestFeedTLSPeer` | innd, nnrpd | feedtlsport: a peer that verifies the certificate gets 200 over TLS 1.2 or later, feeds with IHAVE, CHECK and TAKETHIS; nnrpd serves the articles; MODE READER gets 501 there and the feed goes on |
| `TestFeedTLSOldVersionRefused` | innd | feedtlsport refuses a client limited to TLS 1.1 with a protocol version alert and goes on serving; a subtest records whether the system OpenSSL refuses TLS 1.1 on its own |
| `TestFeedTLSPlaintextRefused` | innd | plaintext NNTP on feedtlsport gets no plaintext reply and is closed; TLS on the plain port fails; the plain port keeps serving |
| `TestFeedTLSHandshakeDeadline` | innd, nnrpd | a silent and a dribbling ClientHello are closed at the 30s handshake deadline; a feed and a reader work meanwhile |
| `TestFeedTLSAbortedHandshakes` | innd | 50 abandoned handshakes leave innd's descriptor count as before (Linux) and exactly one "feed TLS failure" syslog line each |
| `TestFeedTLSPlaintextAfterClientHello` | innd, nnrpd | an IHAVE sent in plaintext behind the ClientHello is not executed |
| `TestFeedTLSIncomingRules` | innd, nnrpd | an unlisted host is closed on feedtlsport before any TLS byte; a `require-tls` peer gets 502 on the plain port and is served over TLS |
| `TestFeedTLSKeyChecks` | innd | innd refuses to start with a tlskeyfile of mode 0644, a directory, a missing key, or feedtlsport equal to port; 0640 starts |
| `TestFeedTLSCertificateRenewal` | innd, ctlinnd | a replaced certificate is served after `ctlinnd xexec innd`, not after `ctlinnd reload all` |
| `TestFeedTLSControlResetUnderActiveFeed` | innd, ctlinnd | SIGUSR1 restores the missing control channel while the same TLS peer continues to feed articles |
| `TestFeedTLSPeerCloseGetsCloseNotify` | innd | innd answers the peer's TLS close alert with its own `close_notify` |
| `TestFeedTLSConnectionLimits` | innd, ctlinnd | with `ctlinnd param H 1` and `X 60`, a second TLS connection from a peer is closed or reset within 5s, before the handshake and without a reply; on the plain port the same rejection gets 400 |
| `TestFeedTLSLargeArticle` | innd, nnrpd | a 5 MB article fed with TAKETHIS over TLS is stored intact |
| `TestFeedTLSStalledPeer` | innd, nnrpd | a peer that stops reading replies is closed by peertimeout over TLS as over plaintext (while another peer keeps innd busy; its channel followed with `ctlinnd name`) and innd logs the timeout; others are served meanwhile |
| `TestFeedTLSPeerClosesMidArticle` | innd, nnrpd | a TAKETHIS or IHAVE cut by a close in the body leaves no partial article: both are wanted, absent, and stored when sent again |
| `TestFeedTLSMaxConnections` | innd | a TLS connection over `max-connections` gets 400 over TLS and is closed |
| `TestFeedTLSInnfeedVerified` | innd, innfeed | innfeed with `tls: true` verifies a certificate from tlscafile, sends no SNI for an IP address and delivers |
| `TestFeedTLSInnfeedUntrusted` | innd, innfeed | innfeed refuses a self-signed certificate and delivers the queued articles once the peer presents a trusted certificate. Separate subtests compare the server-side error with `openssl s_client` when available and check the cause in syslog when readable |
| `TestFeedTLSInnfeedName` | innd, innfeed | wrong IP or DNS names and a common name alone are refused with the same server-side error as `openssl s_client`, a wildcard matches, a partial wildcard does not (skipped where the name does not resolve); after a refusal a matching certificate on the same address is accepted |
| `TestFeedTLSInnfeedValidity` | innd, innfeed | expired and not yet valid certificates are refused with the same server-side error as `openssl s_client`; a valid one on the same address is then accepted |
| `TestFeedTLSInnfeedHandshakeStall` | innd, innfeed | a peer that never answers the ClientHello is given up after 30s and retried, without a leaked socket (Linux) |
| `TestFeedTLSInnfeedPeerCloses` | innd, innfeed | peers that close after the handshake or at the first CHECK lose no article |
| `TestFeedTLSInnfeedOldVersion` | innd, innfeed | a peer limited to TLS 1.1 is refused (innfeed offers no older version, as `openssl s_client` with the same minimum) and the same certificate limited to TLS 1.2 is accepted; a subtest records whether the system OpenSSL refuses TLS 1.1 on its own |
| `TestFeedTLSInnfeedToInnd` | innd, innfeed, nnrpd | an article posted on one site reaches another through innfeed `tls: true` and feedtlsport |
| `TestFeedTLSInnfeedPortChange` | innd, innfeed | after a port-number change and SIGHUP, innfeed connects to the new port |
| `TestFeedTLSInnfeedRejectedReload` | innd, innfeed | after SIGHUP with a non-boolean `tls`, innfeed writes to the reopened log and delivers to the original peer |
| `TestFeedTLSInnfeedNamedTLS` | innd, innfeed | a group and a peer named tls are accepted by `innfeed -C` and fed |
| `TestFeedTLSRefusedWithoutBuild` | innd, innfeed | without feed TLS built, innd refuses feedtlsport and innfeed refuses `tls: true`; skipped when it is built |
| `TestCompress` | innd, nnrpd | COMPRESS DEFLATE: 206, no COMPRESS or STARTTLS in CAPABILITIES afterwards, a 3000-line article with dot-stuffed lines posted and read back intact, pipelining, 502 for COMPRESS, STARTTLS and AUTHINFO (RFC 8054) |
| `TestCompressAfterStartTLS` | innd, nnrpd | COMPRESS DEFLATE on a STARTTLS connection |
| `TestRnews` | innd, rnews | an rnews batch of two articles reaches innd over its local socket |
| `TestInews` | innd, nnrpd, inews | inews posts through nnrpd; the article gets Injection-Info |
| `TestInnxmitStreaming` | innd, innxmit | a batch is streamed to a peer and the batch file is emptied |
| `TestInnxmitIHAVEFallback` | innd, innxmit | a peer that refuses MODE STREAM gets IHAVE |
| `TestInnxmitRefused` | innd, innxmit | articles the peer has or rejects are dropped from the batch |
| `TestInnxmitDeferred` | innd, innxmit | a 436 requeues the rest of the batch, the next run sends it |
| `TestInnfeedStreaming` | innd, innfeed | new articles reach the peer through innfeed |
| `TestInnfeedIHAVEFallback` | innd, innfeed | innfeed falls back to IHAVE |
| `TestInnfeedDebugSnapshotFiles` | innd, innfeed, inncheck | innfeed.conf's debug-file turns on debugging and SIGINT writes the snapshot to snapshot-file (issue #315) |
| `TestGetlist` | getlist | LIST ACTIVE and LIST NEWSGROUPS of a remote server, with patterns |
| `TestNews2mailSenders` | innd, news2mail | a crosspost to groups gatewayed to several mailing-lists is mailed once per envelope-from address of `news2mail.cf`, to the lists using it (#116, #188) |
| `TestNews2mailNoQueue` | innd, news2mail | `news2mail -n` does not give the MTA `-odq` (only queue the mail), `news2mail` alone does (#85) |
| `TestPullnews` | innd, pullnews | articles pulled from an upstream are fed to innd, and the mark is recorded |
| `TestProcbatchCheck` | innd, procbatch, sm | `procbatch -c` keeps the storage tokens of articles still in the spool and drops a cancelled one, with tradspool and timehash, and still checks pathname entries for a file (#189) |
| `TestMethodMatrix` | innd, nnrpd, ovsqlite-server, ovdb_init, ctlinnd, sm, grephistory, expireover, expire, makehistory | each storage method (tradspool, timehash, timecaf, cnfs, trash) with each overview method (tradindexed, buffindexed, ovsqlite, ovdb) and hisv6, and each storage method with hissqlite (all 40 combinations with `INN_E2E_MATRIX=full`): articles fed with IHAVE and TAKETHIS (crossposts, one of 330 KB) read back byte for byte by number and Message-ID, with GROUP, LISTGROUP, OVER and HDR, and with `sm`; duplicates refused; a cancel by ctlinnd and by control message; the same after restarting innd; expireover and expire; overview and history rebuilt by `makehistory -O`. ovdb is skipped without Berkeley DB |
| `TestBytesBodyStartsWithDot` | innd, nnrpd | the `:bytes` overview field is the article's size also when its body begins with a dot-stuffed line |
| `TestOvsqliteReaderSeesNewArticle` | innd, nnrpd, ovsqlite-server | with ovsqlite, GROUP shows an article as soon as innd has accepted it, with and without `walmode` |
| `TestTimecafExpireoverCurrentFile` | innd, expireover | expireover removes an expired timecaf article in the CAF file innd is writing to, without waiting for innd to move on to another file |

## Running

You need an installed INN and Go 1.26 or later. The tests must run as the user
INN was configured for (`--with-news-user`), not as root:

```sh
./configure --prefix=$HOME/inn-e2e --with-news-user=$(id -un) --with-news-group=$(id -gn)
make && make install          # as yourself: innbind is not installed setuid, which is fine here
cd tests/e2e
INN_PREFIX=$HOME/inn-e2e go test ./...
```

Without `INN_PREFIX` every test is skipped. `NNTP_TEST_DEADLINE` (default `60s`)
bounds every blocking step of nntp-testkit (dial, read, write) and every run of
an INN program, so a hung server fails the test instead of hanging it; the
`TestFeedTLS` tests give their other waits limits of their own.
`INN_E2E_MATRIX=full` makes `TestMethodMatrix` run all 40 combinations of
storage, overview and history methods instead of 25. Tests of INN issues that
are known but not fixed yet are skipped; `INN_E2E_KNOWN_ISSUES=1` runs them.
`INN_E2E_FEED_TLS=1` or `0` says whether INN was built with feed TLS
(`HAVE_FEED_TLS`); unset, the `TestFeedTLS` tests that need TLS read it from
`include/config.h` of the source tree and fail when there is none (a separate
build directory). With `1` they fail unless `innconfval` knows `feedtlsport` and
`innfeed -C` accepts `tls: true`; with `0` they skip, and
`TestFeedTLSRefusedWithoutBuild` checks the refusals instead.
`TestFeedTLSInnfeedPortChange`, `TestFeedTLSInnfeedRejectedReload` and
`TestFeedTLSInnfeedNamedTLS` need no TLS and run either way.
The syslog subtests of the `TestFeedTLS` tests skip when the
syslog cannot be read (no journal access or `INN_E2E_SYSLOG` file, or no answer
from `journalctl` within 10 seconds); `INN_E2E_REQUIRE_SYSLOG=1` makes them fail
instead. Where the innfeed tests compare a refused handshake with
`openssl s_client` (subtests "as openssl", skipped without the `openssl`
command), the server speaks at most TLS 1.2 and the reference uses innfeed's
minimum (`-min_protocol TLSv1.2`): with TLS 1.3 the Go server sees "bad record
MAC" for both clients. A completed TLS 1.2 handshake of the same reference with
an accepting server is the control. The comparison covers the server-side
handshake error; the reason of the refusal is checked in innfeed's syslog line.
`pullnews` needs the Perl module `Net::NNTP` (libnet).

The tests need a Linux or other Unix system where 127.0.0.2 can be used as a
source address (Linux routes the whole 127.0.0.0/8 to the loopback interface).
Elsewhere, such as on BSD or macOS without `ifconfig lo0 alias 127.0.0.2`, the
`TestFeedTLS` tests that need it skip and say why.

## When a test fails

INN programs log their notices to syslog. When a test fails, the harness prints:

- the files in the site's `log` directory;
- what `innd` wrote to stdout and stderr;
- the syslog messages of `innd`, `nnrpd`, `innfeed`, `innxmit`, `ctlinnd` and
  `pullnews` since the site started, read with `journalctl`.

The user running the tests needs read access to the journal for the last one,
e.g. membership in the `systemd-journal` group. Some tests read these messages
too, and are skipped when they are not readable.

On systems without journald, such as Alpine with BusyBox `syslogd` or a
container running `rsyslogd`, set `INN_E2E_SYSLOG` to the file the syslog daemon
writes, for instance `/var/log/messages`; the user running the tests needs read
access to it. The messages are then read from that file instead of the journal.
The file should not be rotated during the run: BusyBox `syslogd` rotates it at
200 KB unless started with `-s 0`.

`ci/e2e-distro` builds INN as the news user on a Linux distribution, sets up
syslog this way when there is no journal, and runs `make check` and these tests.
The workflow `.github/workflows/e2e-distro.yaml` runs it in containers of about
twenty distribution images, weekly and on demand.

## Writing a test

```go
func TestSomething(t *testing.T) {
	s := NewSite(t, SiteOptions{})             // innd with DefaultGroups, readers and a peer
	ids := s.Inject(t, "e2e.test", 2)          // two articles fed by IHAVE from 127.0.0.2
	c := s.Reader(t)                           // nnrpd, through innd
	expect(t, c, 211, "GROUP e2e.test")
	expect(t, c, 223, "STAT %s", ids[0])
}
```

`SiteOptions` replaces `readers.conf`, `incoming.conf`, `newsfeeds` or any
other file in `etc` (`@bindir@` and `@etcdir@` in them become pathbin and the
site's etc directory), adds `inn.conf` parameters, and with `TLS` writes a
self-signed certificate for STARTTLS (`Site.CertPool` trusts it). With `FeedTLS` it sets up feedtlsport and the TLS files
for feeds (`Site.FeedTLS`, `Site.TLSPeer`) and skips the test when INN was built without feed
TLS. Other INN programs run with the site's `INNCONF` through `s.Run`
and `s.Ctlinnd`.

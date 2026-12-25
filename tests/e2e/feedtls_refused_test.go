package e2e

// Helpers of the feed TLS tests for refused handshakes: a TLS server that records why its
// handshakes failed, a reference refusal by the openssl command, and a probe of the system
// OpenSSL's TLS 1.1 policy.

import (
	"context"
	"crypto/tls"
	"fmt"
	"net"
	"os/exec"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"

	testkit "github.com/go-while/nntp-testkit"
	"github.com/go-while/nntp-testkit/tlscert"
)

// refusingPeer is a TLS server on 127.0.0.1 that runs only the handshake with cfg on each
// connection and records its error, then closes the connection.
type refusingPeer struct {
	ln    net.Listener
	wg    sync.WaitGroup
	mu    sync.Mutex
	conns map[net.Conn]bool
	errs  []string
	ok    int
}

func newRefusingPeer(tb testing.TB, cfg *tls.Config) *refusingPeer {
	tb.Helper()
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		tb.Fatal(err)
	}
	r := &refusingPeer{ln: ln, conns: map[net.Conn]bool{}}
	r.wg.Add(1)
	go func() {
		defer r.wg.Done()
		for {
			c, err := ln.Accept()
			if err != nil {
				return
			}
			r.mu.Lock()
			r.conns[c] = true
			r.mu.Unlock()
			r.wg.Add(1)
			go r.handshake(c, cfg)
		}
	}()
	tb.Cleanup(r.Close)
	return r
}

func (r *refusingPeer) handshake(c net.Conn, cfg *tls.Config) {
	defer r.wg.Done()
	_ = c.SetDeadline(time.Now().Add(testkit.Deadline()))
	err := tls.Server(c, cfg).Handshake()
	_ = c.Close()
	r.mu.Lock()
	defer r.mu.Unlock()
	delete(r.conns, c)
	if err != nil {
		r.errs = append(r.errs, err.Error())
	} else {
		r.ok++
	}
}

// Close stops listening, closes the open connections and waits for the goroutines.
func (r *refusingPeer) Close() {
	_ = r.ln.Close()
	r.mu.Lock()
	for c := range r.conns {
		_ = c.Close()
	}
	r.mu.Unlock()
	r.wg.Wait()
}

func (r *refusingPeer) Addr() string { return r.ln.Addr().String() }
func (r *refusingPeer) Port() int    { return r.ln.Addr().(*net.TCPAddr).Port }

// results returns the errors of the failed handshakes and the number of completed ones.
func (r *refusingPeer) results() ([]string, int) {
	r.mu.Lock()
	defer r.mu.Unlock()
	return slices.Clone(r.errs), r.ok
}

// refusal is a refusingPeer that innfeed is expected to refuse, with the reference: the
// server-side error of an openssl s_client that refused the same server for the same
// reason, with innfeed's minimum version (refVersion). The server speaks at most TLS 1.2
// (pinTLS12): there a client refuses a certificate with a plaintext alert that names the
// reason, while with TLS 1.3 and OpenSSL 3.5 the Go server reports "bad record MAC" for
// innfeed and openssl alike. The comparison shows that innfeed fails the handshake where and
// as openssl does; why it refused is shown by its log line (syslog subtest).
type refusal struct {
	r      *refusingPeer
	ref    string       // the reference's server-side error; "" when not checked
	why    string       // why the reference was not checked
	log    string       // in innfeed's "feed TLS failure" line
	cursor syslogCursor // syslog before innfeed started
}

// refVersion is the reference's version option: the minimum innfeed sets
// (lib/feed-context.c, SSL_CTX_set_min_proto_version) and no maximum, so that the reference
// offers the versions innfeed offers. -tls1_2 would offer TLS 1.2 alone: a server limited to
// TLS 1.1 then answers with TLS 1.1 (ServerHello) instead of refusing the offer, another
// error than innfeed gets.
var refVersion = []string{"-min_protocol", "TLSv1.2"}

// pinTLS12 returns a copy of cfg that negotiates at most TLS 1.2.
func pinTLS12(cfg *tls.Config) *tls.Config {
	cfg = cfg.Clone()
	if cfg.MaxVersion == 0 || cfg.MaxVersion > tls.VersionTLS12 {
		cfg.MaxVersion = tls.VersionTLS12
	}
	return cfg
}

// newRefusal starts a refusingPeer with cfg (pinTLS12) and runs the reference against it
// before any site exists: openssl s_client with refVersion, -verify_return_error, ca's
// certificate as -CAfile and the verify options (opensslVerify) for name. Its output must
// contain clientErr, the reason of its own refusal. log is what innfeed's failure line must
// contain. referenceAccepts is the positive control of the same reference.
func newRefusal(t *testing.T, cfg *tls.Config, ca *tlscert.CA, name, clientErr, log string) *refusal {
	t.Helper()
	x := &refusal{r: newRefusingPeer(t, pinTLS12(cfg)), log: log, cursor: tryJournalCursor()}
	openssl, err := exec.LookPath("openssl")
	if err != nil {
		x.why = "no openssl command for the reference refusal"
		return x
	}
	caFile := ca.WriteCA(t, "")
	if out := runReference(openssl, x.r.Addr(), caFile, name); !strings.Contains(out, clientErr) {
		t.Fatalf("reference openssl against %s: no %q in its output:\n%s", x.r.Addr(), clientErr, out)
	}
	errs, ok := handshakeResult(t, x.r)
	if ok != 0 || len(errs) != 1 {
		t.Fatalf("reference openssl: %d handshakes completed, errors %q; want one refused", ok, errs)
	}
	x.ref = errs[0]
	t.Logf("reference refusal by openssl: server-side error %q", x.ref)
	referenceAccepts(t, openssl, ca, caFile, name)
	return x
}

// referenceAccepts fails the test unless the reference completes a TLS 1.2 handshake with a
// server limited to TLS 1.2 whose certificate from ca names name: its refusals are then not
// a client that refuses every server.
func referenceAccepts(t *testing.T, openssl string, ca *tlscert.CA, caFile, name string) {
	t.Helper()
	leaf := tlscert.Options{DNSNames: []string{name}}
	if ip := net.ParseIP(name); ip != nil {
		leaf = tlscert.Options{IPs: []net.IP{ip}}
	}
	srv := newRefusingPeer(t, pinTLS12(ca.Issue(t, leaf).ServerConfig()))
	defer srv.Close()
	out := runReference(openssl, srv.Addr(), caFile, name)
	if errs, ok := handshakeResult(t, srv); ok != 1 || len(errs) != 0 {
		t.Fatalf("reference openssl against a TLS 1.2 server with a certificate for %s: "+
			"%d handshakes completed, errors %q; want one completed\n%s", name, ok, errs, out)
	}
}

// runReference runs openssl s_client against addr as the reference and returns its output.
func runReference(openssl, addr, caFile, name string) string {
	args := slices.Concat([]string{"s_client", "-connect", addr, "-verify_return_error", "-CAfile", caFile},
		refVersion, opensslVerify(name))
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	out, err := exec.CommandContext(ctx, openssl, args...).CombinedOutput()
	return fmt.Sprintf("openssl %s: %v\n%s", strings.Join(args, " "), err, out)
}

// handshakeResult waits until r has ended one handshake and returns what take returns.
func handshakeResult(t *testing.T, r *refusingPeer) ([]string, int) {
	t.Helper()
	waitFor(t, 10*time.Second, "the reference handshake to end", func() bool {
		errs, ok := r.results()
		return len(errs)+ok >= 1
	})
	return r.take()
}

// opensslVerify returns the s_client options that check name as innfeed does: an IP address
// with -verify_ip and no SNI, a DNS name with -verify_hostname and SNI. s_client has no
// option for innfeed's X509_CHECK_FLAG_NEVER_CHECK_SUBJECT and NO_PARTIAL_WILDCARDS: for
// those cases the caller passes a name the certificate does not have.
func opensslVerify(name string) []string {
	if net.ParseIP(name) != nil {
		return []string{"-verify_ip", name, "-noservername"}
	}
	return []string{"-verify_hostname", name, "-servername", name}
}

// take returns what results returns and forgets it.
func (r *refusingPeer) take() ([]string, int) {
	r.mu.Lock()
	defer r.mu.Unlock()
	errs, ok := r.errs, r.ok
	r.errs, r.ok = nil, 0
	return errs, ok
}

// expectRefused waits until innfeed has failed n handshakes with x and fails the test unless
// none completed and each has the reference's server-side error (subtest "as openssl"; not
// checked without the openssl command), and unless innfeed logged a "feed TLS failure" with
// x.log (subtest "syslog"; see needSyslog). Then it replaces the peer by one on the same
// address with good, limited to TLS 1.2 as the refused one (pinTLS12), and waits for innfeed
// to deliver ids there: the same site, name and trust store work with it over TLS 1.2.
func expectRefused(t *testing.T, s *Site, x *refusal, n int, good *tls.Config, ids []string) {
	t.Helper()
	waitFor(t, 30*time.Second, "innfeed's TLS handshake to fail", func() bool {
		errs, _ := x.r.results()
		return len(errs) >= n
	})
	errs, ok := x.r.results()
	t.Logf("refused handshakes: %q", errs)
	if ok != 0 {
		t.Errorf("%d TLS handshakes completed, want all refused", ok)
	}
	t.Run("as openssl", func(t *testing.T) {
		if x.ref == "" {
			t.Skipf("Not checked: %s", x.why)
		}
		for _, e := range errs {
			if e != x.ref {
				t.Errorf("innfeed's handshake failed on the server with %q, the reference with %q", e, x.ref)
			}
		}
	})
	t.Run("syslog", func(t *testing.T) {
		failure := func(l string) bool {
			_, detail, ok := strings.Cut(l, "feed TLS failure on fd ")
			return ok && strings.Contains(strings.ToLower(detail), strings.ToLower(x.log))
		}
		lines := waitSyslog(t, "innfeed", x.cursor, "innfeed's feed TLS failure line", 10*time.Second,
			func(lines []string) bool { return slices.ContainsFunc(lines, failure) })
		if !slices.ContainsFunc(lines, failure) {
			t.Errorf("innfeed logged no feed TLS failure with %q:\n%s", x.log, strings.Join(lines, "\n"))
		}
	})
	addr := x.r.Addr()
	x.r.Close()
	_, got := newTLSPeer(t, pinTLS12(good), addr)
	waitFor(t, 60*time.Second, "innfeed to deliver to the same address with an accepted server", func() bool {
		return got.has(ids...)
	})
}

// requireOwnTLS12 runs a subtest that skips, naming why, when the system's OpenSSL already
// refuses TLS 1.1 (systemTLS11): a TLS 1.1 refusal by INN there does not show that INN's own
// minimum of TLS 1.2 (lib/feed-context.c) works.
func requireOwnTLS12(t *testing.T) {
	t.Run("own minimum", func(t *testing.T) {
		if ok, why := systemTLS11(t); !ok {
			t.Skipf("Not checked: %s; the refusal does not show INN's own minimum TLS 1.2", why)
		}
	})
}

// systemTLS11 tells whether the openssl command completes a TLS 1.1 handshake with a Go server
// limited to TLS 1.1, and why not. INN uses the same system OpenSSL configuration
// (MinProtocol, security level).
func systemTLS11(tb testing.TB) (bool, string) {
	tb.Helper()
	openssl, err := exec.LookPath("openssl")
	if err != nil {
		return false, "no openssl command to ask whether the system OpenSSL allows TLS 1.1"
	}
	cfg := tlscert.SelfSigned(tb, tlscert.Options{IPs: []net.IP{net.IPv4(127, 0, 0, 1)}}).ServerConfig()
	cfg.MinVersion, cfg.MaxVersion = tls.VersionTLS11, tls.VersionTLS11
	srv := newRefusingPeer(tb, cfg)
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	out, err := exec.CommandContext(ctx, openssl, "s_client", "-connect", srv.Addr(), "-tls1_1", "-brief").CombinedOutput()
	if err != nil || !strings.Contains(string(out), "TLSv1.1") {
		first, _, _ := strings.Cut(strings.TrimSpace(string(out)), "\n")
		return false, "the system OpenSSL refuses TLS 1.1 itself (openssl s_client -tls1_1: " + first + ")"
	}
	return true, ""
}

package e2e

// innd's feedtlsport: incoming.conf rules, the key checks at startup and certificate renewal.

import (
	"crypto/tls"
	"errors"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"testing"
	"time"

	"github.com/go-while/nntp-testkit/client"
	"github.com/go-while/nntp-testkit/tlscert"
)

// TestFeedTLSIncomingRules: on feedtlsport, a host that incoming.conf does not list
// (127.0.0.1 here) is closed before any TLS byte is sent; on the plain port it still goes to
// nnrpd. A peer with require-tls gets 502 on the plain port and is served on feedtlsport.
func TestFeedTLSIncomingRules(t *testing.T) {
	s := NewSite(t, SiteOptions{
		FeedTLS:  &FeedTLSOptions{},
		Incoming: "peer e2e {\n    hostname: \"" + PeerIP + "\"\n    streaming: true\n    require-tls: true\n}\n",
	})
	nc := mustDialFrom(t, s.FeedTLS.Addr, "127.0.0.1")
	data, closed := readUntilClosed(nc, 15*time.Second)
	if !closed || len(data) != 0 {
		t.Errorf("unlisted host on feedtlsport: closed %v after %q, want closed before any TLS byte", closed, data)
	}
	// Not checked: the plan wanted the same log line as a refusal on the plain port. innd
	// closes an unlisted host on feedtlsport before TLS and logs nothing (innd/rc.c RCaccept).

	if code, _ := client.ParseCode(s.Reader(t).Greeting); code != 200 {
		t.Errorf("127.0.0.1 on the plain port is no longer a reader")
	}
	if code, _ := client.ParseCode(s.Peer(t).Greeting); code != 502 {
		t.Errorf("require-tls peer on the plain port: greeting code %d, want 502", code)
	}
	p := s.TLSPeer(t)
	expect(t, p, 203, "MODE STREAM")
	expect(t, p, 205, "QUIT")
}

// TestFeedTLSKeyChecks: innd refuses to start when tlskeyfile is readable by others (0644), a
// directory or missing (lib/tls-key.h), or when feedtlsport equals port; a key readable by its
// group (0640) is accepted.
func TestFeedTLSKeyChecks(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	s.Stop(t)
	key := s.FeedTLS.Files.Key
	const keyMsg = "feed TLS key"

	t.Run("0644", func(t *testing.T) {
		chmod(t, key, 0o644)
		inndFails(t, s, keyMsg)
	})
	t.Run("directory", func(t *testing.T) {
		chmod(t, key, 0o600)
		setInnConf(t, s, "tlskeyfile", filepath.Dir(key))
		inndFails(t, s, keyMsg)
	})
	t.Run("missing", func(t *testing.T) {
		setInnConf(t, s, "tlskeyfile", filepath.Join(filepath.Dir(key), "missing.pem"))
		inndFails(t, s, keyMsg)
	})
	t.Run("same port", func(t *testing.T) {
		setInnConf(t, s, "tlskeyfile", key)
		port := s.Addr[len("127.0.0.1:"):]
		setInnConf(t, s, "feedtlsport", port)
		inndFails(t, s, "feedtlsport must be a distinct TCP port")
		setInnConf(t, s, "feedtlsport", strconv.Itoa(s.FeedTLS.Port))
	})
	t.Run("0640", func(t *testing.T) {
		setInnConf(t, s, "tlskeyfile", key)
		setInnConf(t, s, "feedtlsport", strconv.Itoa(s.FeedTLS.Port))
		chmod(t, key, 0o640)
		s.Start(t)
		expect(t, s.TLSPeer(t), 205, "QUIT")
	})
}

// TestFeedTLSConnectionLimits: with innd's per-host limit of one connection per 60 seconds
// (ctlinnd param H 1, X 60; the peer has max-connections so that -H applies), a second TLS
// connection from the peer is closed before the handshake, without a reply (innd/rc.c
// RCaccept checks the limits before feed_tls_start): the handshake ends with a close or a
// reset within 5 seconds, not with the client's timeout. On the plain port the same
// rejection still gets 400.
func TestFeedTLSConnectionLimits(t *testing.T) {
	s := NewSite(t, SiteOptions{
		FeedTLS:  &FeedTLSOptions{},
		Incoming: "peer e2e {\n    hostname: \"" + PeerIP + "\"\n    streaming: true\n    max-connections: 5\n}\n",
	})
	s.Ctlinnd(t, "param", "H", "1")
	s.Ctlinnd(t, "param", "X", "60")

	expect(t, s.TLSPeer(t), 205, "QUIT")

	rc := &readCounter{Conn: mustDialFrom(t, s.FeedTLS.Addr, PeerIP)}
	tc := tls.Client(rc, s.FeedTLS.ClientConfig())
	_ = tc.SetDeadline(time.Now().Add(5 * time.Second))
	err := tc.Handshake()
	var ne net.Error
	if err == nil || errors.As(err, &ne) && ne.Timeout() || rc.n != 0 {
		t.Errorf("second TLS connection within the limit window: handshake error %v after %d bytes "+
			"from innd, want it closed or reset without a byte", err, rc.n)
	}

	if code, _ := client.ParseCode(s.Peer(t).Greeting); code != 400 {
		t.Errorf("third connection, on the plain port: greeting code %d, want 400", code)
	}
}

// readCounter counts the bytes read from its connection.
type readCounter struct {
	net.Conn
	n int
}

func (r *readCounter) Read(b []byte) (int, error) {
	n, err := r.Conn.Read(b)
	r.n += n
	return n, err
}

func chmod(tb testing.TB, name string, mode os.FileMode) {
	tb.Helper()
	if err := os.Chmod(name, mode); err != nil {
		tb.Fatal(err)
	}
}

// TestFeedTLSCertificateRenewal: innd reads tlscertfile and tlskeyfile only at startup. After
// they are replaced, ctlinnd reload all keeps the old certificate; ctlinnd xexec innd serves
// the new one (doc/pod/inn.conf.pod, feedtlsport).
func TestFeedTLSCertificateRenewal(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	old := s.FeedTLS.Leaf.Cert
	if got, err := servedCert(s); err != nil || !got.Equal(old) {
		t.Fatalf("before the renewal: %v, err %v; want tlscertfile served", got, err)
	}
	renewed := s.FeedTLS.CA.Issue(t, tlscert.Options{})
	renewed.Write(t, filepath.Dir(s.FeedTLS.Files.Cert))

	s.Ctlinnd(t, "reload", "all", "e2e renewal")
	if got, err := servedCert(s); err != nil || !got.Equal(old) {
		t.Errorf("after ctlinnd reload all: %v, err %v; want the old certificate still served", got, err)
	}

	// innd re-execs without answering: ctlinnd may time out.
	out, err := s.TryRun("ctlinnd", "-t", "5", "xexec", "innd")
	t.Logf("ctlinnd xexec innd: %v %s", err, out)
	waitFor(t, 30*time.Second, "innd to serve the renewed certificate after xexec", func() bool {
		got, err := servedCert(s)
		return err == nil && got.Equal(renewed.Cert)
	})
	p := s.TLSPeer(t)
	expect(t, p, 203, "MODE STREAM")
	expect(t, p, 205, "QUIT")
	expect(t, s.Reader(t), 211, "GROUP e2e.test")
}

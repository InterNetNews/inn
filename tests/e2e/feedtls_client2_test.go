package e2e

// innfeed with tls: true: stalled and closing peers, old TLS versions, and a feed from one
// INN site to another over TLS.

import (
	"crypto/tls"
	"net"
	"sync/atomic"
	"testing"
	"time"

	"github.com/go-while/nntp-testkit/fakeserver"
	"github.com/go-while/nntp-testkit/tlscert"
)

// TestFeedTLSInnfeedHandshakeStall: a peer that accepts the TCP connection and never answers
// the ClientHello is given up at the handshake deadline of 30 seconds and retried; the retry
// does not leave a socket of the first attempt open in innfeed (Linux /proc only).
func TestFeedTLSInnfeedHandshakeStall(t *testing.T) {
	t.Parallel() // waits for the 30s deadline; parallel tests run after the serial ones
	srv := fakeserver.New(t, fakeserver.Options{RawStall: true})
	s := innfeedTLSSite(t, tlscert.NewCA(t), "127.0.0.1", srv.Port())
	s.Inject(t, "e2e.test", 1)
	waitFor(t, 30*time.Second, "innfeed to connect", func() bool { return srv.Accepted() >= 1 })
	accepted := time.Now()
	pid := innfeedPid(t, s)
	_, sock1, haveFDs := openFDs(pid)

	waitFor(t, 50*time.Second, "innfeed to give up the stalled handshake", func() bool { return srv.Closed() >= 1 })
	if d := time.Since(accepted); d < 25*time.Second || d > 45*time.Second {
		t.Errorf("innfeed gave up the stalled handshake after %v, want about 30s", d)
	}
	waitFor(t, 20*time.Second, "innfeed to retry", func() bool { return srv.Accepted() >= 2 })
	if !haveFDs {
		t.Log("Not checked: innfeed's sockets (no /proc on this system)")
		return
	}
	time.Sleep(200 * time.Millisecond) // the retry's socket is open; nothing else changes
	if _, sock2, _ := openFDs(pid); sock2 > sock1 {
		t.Errorf("innfeed has %d sockets during the retry, %d during the first attempt: one leaked", sock2, sock1)
	}
}

// TestFeedTLSInnfeedPeerCloses: a peer that closes the connection right after the handshake,
// and then one that drops it at the first CHECK, lose no article: innfeed keeps them and
// delivers all once the peer behaves.
func TestFeedTLSInnfeedPeerCloses(t *testing.T) {
	ca := tlscert.NewCA(t)
	cfg := ca.Issue(t, tlscert.Options{IPs: []net.IP{net.IPv4(127, 0, 0, 1)}}).ServerConfig()
	closer := fakeserver.New(t, fakeserver.Options{TLS: cfg, NoGreeting: true, Handler: func(*fakeserver.Conn) {}})
	s := innfeedTLSSite(t, ca, "127.0.0.1", closer.Port())
	ids := s.Inject(t, "e2e.test", 2)
	waitFor(t, 30*time.Second, "two handshakes with the closing peer", func() bool { return closer.TLSHandshakes() >= 2 })
	addr := closer.Addr()
	closer.Close()

	var dropped atomic.Bool
	col := &collector{}
	peer := fakeserver.NewPeer(t, fakeserver.Options{TLS: cfg, Addr: addr}, &fakeserver.PeerOptions{
		OnArticle: col.add,
		BeforeReply: func(c *fakeserver.Conn, cmd, _, _ string) {
			if cmd == "CHECK" && dropped.CompareAndSwap(false, true) {
				_ = c.Raw().(*tls.Conn).NetConn().Close()
			}
		},
	})
	more := s.Inject(t, "e2e.test", 1)
	waitFor(t, 60*time.Second, "innfeed to deliver every article", func() bool { return col.has(append(ids, more...)...) })
	if !dropped.Load() {
		t.Errorf("innfeed sent no CHECK: the mid-stream drop was not exercised")
	}
	t.Logf("peer: %d connections accepted", peer.Accepted())
}

// TestFeedTLSInnfeedOldVersion: a peer that speaks only TLS 1.1 is refused (innfeed requires
// TLS 1.2): innfeed offers no version the peer accepts, as openssl s_client with the same
// minimum (refVersion), and logs a protocol version failure. The same certificate with TLS
// 1.2 is then accepted (expectRefused). The subtest records whether the system OpenSSL
// refuses TLS 1.1 on its own.
func TestFeedTLSInnfeedOldVersion(t *testing.T) {
	skipWithoutFeedTLS(t)
	ca := tlscert.NewCA(t)
	good := ca.Issue(t, tlscert.Options{IPs: []net.IP{net.IPv4(127, 0, 0, 1)}}).ServerConfig()
	cfg := good.Clone()
	cfg.MinVersion, cfg.MaxVersion = tls.VersionTLS11, tls.VersionTLS11
	x := newRefusal(t, cfg, ca, "127.0.0.1", "protocol version", "protocol version")
	s := innfeedTLSSite(t, ca, "127.0.0.1", x.r.Port())
	expectRefused(t, s, x, 1, good, s.Inject(t, "e2e.test", 1))
	requireOwnTLS12(t)
}

// TestFeedTLSInnfeedToInnd: an article posted on site A reaches site B through A's innfeed
// with tls: true and B's feedtlsport, both INN.
func TestFeedTLSInnfeedToInnd(t *testing.T) {
	ca := tlscert.NewCA(t)
	b := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{CA: ca}, InnConf: map[string]string{"pathhost": "e2e-b.test"}})
	a := NewSite(t, SiteOptions{
		FeedTLS:   &FeedTLSOptions{CA: ca, NoListener: true},
		Newsfeeds: innfeedNewsfeeds("siteb"),
		Etc: map[string]string{"innfeed.conf": innfeedConf("siteb", "127.0.0.1", b.FeedTLS.Port,
			"tls: true", `bindaddress: "`+PeerIP+`"`)},
	})
	id := msgID(t)
	r := a.Reader(t)
	expect(t, r, 340, "POST")
	send(t, r, wire(newArticle(id, "e2e.test", "from A to B over TLS", "propagated body")))
	status(t, r, 240, "POST on site A")

	rb := b.Reader(t)
	waitFor(t, 60*time.Second, "the article on site B", func() bool {
		code, _ := rb.Cmd("STAT %s", id)
		return code == 223
	})
	expect(t, rb, 222, "BODY %s", id)
	if got := rb.ReadDotLines(); len(got) != 1 || got[0] != "propagated body" {
		t.Errorf("BODY on site B: %q", got)
	}
}

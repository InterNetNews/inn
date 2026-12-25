package e2e

// innd's implicit TLS listener for feeds (feedtlsport): handshake, versions and plaintext.

import (
	"crypto/tls"
	"net"
	"regexp"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/go-while/nntp-testkit/client"
)

// nntpReply matches a plaintext NNTP status line at the start of the data or of a line.
var nntpReply = regexp.MustCompile(`(^|\n)[1-5][0-9][0-9][ \r-]`)

// TestFeedTLSPeer: a peer that verifies the site's certificate gets the 200 greeting over TLS
// (1.2 or later) on feedtlsport and feeds one article with IHAVE and one with CHECK and
// TAKETHIS; nnrpd serves both afterwards. MODE READER gets 501 on the TLS listener and the
// feed goes on.
func TestFeedTLSPeer(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	p := s.TLSPeer(t)
	st, _ := p.TLSState()
	if st.Version < tls.VersionTLS12 {
		t.Errorf("TLS version %x, want 1.2 or later", st.Version)
	}
	if !st.PeerCertificates[0].Equal(s.FeedTLS.Leaf.Cert) {
		t.Errorf("feedtlsport serves %v, not tlscertfile", st.PeerCertificates[0].Subject)
	}

	ihave := msgID(t)
	expect(t, p, 335, "IHAVE %s", ihave)
	send(t, p, wire(newArticle(ihave, "e2e.test", "ihave over tls", "ihave body", ".dot")))
	status(t, p, 235, "IHAVE over TLS")
	expect(t, p, 203, "MODE STREAM")
	streamed := msgID(t)
	if got := expect(t, p, 238, "CHECK %s", streamed); field(got, 1) != streamed {
		t.Errorf("CHECK: %q, want the id %s", got, streamed)
	}
	send(t, p, "TAKETHIS "+streamed+"\r\n"+wire(newArticle(streamed, "e2e.test", "takethis over tls", "streamed body")))
	status(t, p, 239, "TAKETHIS over TLS")
	// innd answers 501 and keeps the channel: it never hands an encrypted channel to nnrpd
	// (innd/nc.c NCmode, feed_encrypted). The feed goes on afterwards.
	if code, line, err := p.TryCmd("MODE READER"); err != nil || code != 501 {
		t.Errorf("MODE READER on feedtlsport: %q, %v; want 501", line, err)
	}
	expect(t, p, 238, "CHECK %s", msgID(t))
	expect(t, p, 205, "QUIT")

	r := s.Reader(t)
	for id, body := range map[string][]string{ihave: {"ihave body", ".dot"}, streamed: {"streamed body"}} {
		expect(t, r, 222, "BODY %s", id)
		if got := r.ReadDotLines(); !slices.Equal(got, body) {
			t.Errorf("BODY %s: %q, want %q", id, got, body)
		}
	}
}

// TestFeedTLSOldVersionRefused: innd requires TLS 1.2 (lib/feed-context.c): a client that
// offers at most TLS 1.1 gets a protocol version alert, and innd goes on serving TLS peers
// with the same certificate. The subtest records whether the system OpenSSL refuses TLS 1.1
// on its own.
func TestFeedTLSOldVersionRefused(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	cfg := s.FeedTLS.ClientConfig()
	cfg.MinVersion, cfg.MaxVersion = tls.VersionTLS10, tls.VersionTLS11
	tc, err := dialFeedTLS(s.FeedTLS.Addr, PeerIP, cfg, 10*time.Second)
	if err == nil {
		_ = tc.Close()
		t.Fatalf("TLS handshake with version %x succeeded, want TLS 1.1 refused", tc.ConnectionState().Version)
	}
	if !strings.Contains(err.Error(), "remote error: tls: protocol version not supported") {
		t.Fatalf("TLS 1.1 handshake: %v, want innd's protocol version alert", err)
	}
	t.Logf("TLS 1.1 refused: %v", err)
	p := s.TLSPeer(t)
	expect(t, p, 203, "MODE STREAM")
	expect(t, p, 205, "QUIT")
	requireOwnTLS12(t)
}

// TestFeedTLSPlaintextRefused: plaintext NNTP on feedtlsport gets no plaintext greeting or
// reply and is closed; a TLS handshake on the plain port fails; the plain port keeps serving
// peers.
func TestFeedTLSPlaintextRefused(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	nc := mustDialFrom(t, s.FeedTLS.Addr, PeerIP)
	if _, err := nc.Write([]byte("MODE STREAM\r\nCHECK <plain@e2e.test>\r\n")); err != nil {
		t.Fatalf("plaintext write to feedtlsport: %v", err)
	}
	data, closed := readUntilClosed(nc, 15*time.Second)
	if !closed {
		t.Errorf("plaintext NNTP on feedtlsport: connection still open after 15s")
	}
	if nntpReply.Match(data) {
		t.Errorf("plaintext NNTP on feedtlsport got a plaintext reply: %q", data)
	}

	if tc, err := dialFeedTLS(s.Addr, PeerIP, s.FeedTLS.ClientConfig(), 10*time.Second); err == nil {
		_ = tc.Close()
		t.Errorf("TLS handshake on the plain port %s succeeded", s.Addr)
	}
	p := s.Peer(t)
	if code, _ := client.ParseCode(p.Greeting); code != 200 {
		t.Fatalf("plain port greeting %q, want 200", p.Greeting)
	}
	expect(t, p, 203, "MODE STREAM")
	expect(t, p, 205, "QUIT")
}

// TestFeedTLSHandshakeDeadline: a peer that opens a connection to feedtlsport and sends no
// ClientHello, and one that sends its ClientHello a byte at a time, are both closed at the
// handshake deadline of 30 seconds (lib/feed-tls.c), not earlier and not much later. While
// they stall, innd (single-threaded) serves a TLS feed and a reader.
func TestFeedTLSHandshakeDeadline(t *testing.T) {
	t.Parallel() // waits for the 30s deadline; parallel tests run after the serial ones
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	hello := clientHello(t)
	start := time.Now()
	stalled := mustDialFrom(t, s.FeedTLS.Addr, PeerIP)
	dribbled := mustDialFrom(t, s.FeedTLS.Addr, PeerIP)

	pace := max(250*time.Millisecond, 90*time.Second/time.Duration(len(hello)))
	stop := make(chan struct{})
	t.Cleanup(func() { close(stop) })
	go func() {
		for _, b := range hello {
			select {
			case <-stop:
				return
			case <-time.After(pace):
			}
			_ = dribbled.SetWriteDeadline(time.Now().Add(5 * time.Second))
			if _, err := dribbled.Write([]byte{b}); err != nil {
				return
			}
		}
	}()
	type result struct {
		name   string
		after  time.Duration
		closed bool
	}
	done := make(chan result, 2)
	for name, c := range map[string]net.Conn{"silent": stalled, "dribbling": dribbled} {
		go func() {
			_, closed := readUntilClosed(c, 75*time.Second)
			done <- result{name, time.Since(start), closed}
		}()
	}

	p := s.TLSPeer(t)
	id := msgID(t)
	expect(t, p, 335, "IHAVE %s", id)
	send(t, p, wire(newArticle(id, "e2e.test", "during a stalled handshake", "body")))
	status(t, p, 235, "IHAVE during a stalled handshake")
	expect(t, p, 205, "QUIT")
	expect(t, s.Reader(t), 223, "STAT %s", id)
	if d := time.Since(start); d > 20*time.Second {
		t.Errorf("a feed and a reader took %v while two handshakes stalled: innd was blocked", d)
	}

	for range 2 {
		r := <-done
		t.Logf("%s handshake: closed %v after %v", r.name, r.closed, r.after)
		if !r.closed {
			t.Errorf("%s handshake: still open after %v, want closed at the 30s deadline", r.name, r.after)
		} else if r.after < 25*time.Second || r.after > 45*time.Second {
			t.Errorf("%s handshake: closed after %v, want about 30s", r.name, r.after)
		}
	}
}

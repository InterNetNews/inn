package e2e

// innd's feedtlsport: aborted handshakes and plaintext smuggled behind the ClientHello.

import (
	"bytes"
	"crypto/rand"
	"crypto/tls"
	"net"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"
)

// TestFeedTLSAbortedHandshakes: 50 handshakes on feedtlsport that a peer abandons (half a
// ClientHello then close, a bogus record of random bytes then close, close at once) leave
// innd serving TLS peers and, once a later TLS peer was served, with as many descriptors as
// before in several samples in a row (Linux /proc only). innd logs exactly one "feed TLS
// failure" line for each of them (subtest "syslog", see needSyslog).
func TestFeedTLSAbortedHandshakes(t *testing.T) {
	const aborted = 50
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	cursor := tryJournalCursor()
	expect(t, s.TLSPeer(t), 205, "QUIT") // let innd allocate what the first handshake needs
	pid := s.Proc.Pid()
	base := stableFDs(t, pid)

	hello := clientHello(t)
	for i := range aborted {
		nc, err := dialFrom(s.FeedTLS.Addr, PeerIP)
		if err != nil {
			t.Fatalf("connection %d: %v", i, err)
		}
		_ = nc.SetWriteDeadline(time.Now().Add(10 * time.Second))
		switch i % 3 {
		case 0:
			_, _ = nc.Write(hello[:len(hello)/2])
		case 1:
			junk := make([]byte, 64)
			_, _ = rand.Read(junk)
			_, _ = nc.Write(append([]byte{0x16, 0x03, 0x01, 0xff, 0xff}, junk...))
		}
		_ = nc.Close()
	}

	// innd accepts in order: this round trip shows it has accepted the 50 connections.
	p := s.TLSPeer(t)
	expect(t, p, 203, "MODE STREAM")
	expect(t, p, 205, "QUIT")
	if base >= 0 {
		const samples = 5
		var now, good int
		waitFor(t, 15*time.Second, "innd's descriptors back to the count before the aborted handshakes", func() bool {
			time.Sleep(200 * time.Millisecond)
			if now, _, _ = openFDs(pid); now <= base {
				good++
			} else {
				good = 0
			}
			return good >= samples
		})
		t.Logf("innd descriptors: %d before, %d after %d aborted handshakes (%d samples)", base, now, aborted, samples)
	} else {
		t.Log("Not checked: descriptor count (no /proc on this system)")
	}

	// lib/feed-tls.c logs one "feed TLS failure" line when a handshake ends before it
	// completed (state_changed) and then disables the session (failed), so no second line
	// follows; nothing else logs "feed TLS" for these connections.
	t.Run("syslog", func(t *testing.T) {
		feedTLS := func(lines []string) []string {
			return slices.DeleteFunc(slices.Clone(lines), func(l string) bool { return !strings.Contains(l, "feed TLS") })
		}
		lines := feedTLS(waitSyslog(t, "innd", cursor, "innd's log lines for aborted handshakes", 10*time.Second,
			func(lines []string) bool { return len(feedTLS(lines)) >= aborted }))
		failures := 0
		for _, l := range lines {
			if strings.Contains(l, "feed TLS failure") {
				failures++
			}
		}
		t.Logf("%d feed TLS lines, the first: %q", len(lines), lines[:min(len(lines), 3)])
		if len(lines) != aborted || failures != aborted {
			t.Errorf("%d feed TLS lines (%d failures) for %d aborted handshakes, want one failure each:\n%s",
				len(lines), failures, aborted, strings.Join(lines, "\n"))
		}
	})
}

// stableFDs returns innd's descriptor count once two counts 200ms apart agree, or -1 when it
// cannot be read.
func stableFDs(tb testing.TB, pid int) int {
	tb.Helper()
	last, _, ok := openFDs(pid)
	if !ok {
		return -1
	}
	var n int
	waitFor(tb, 10*time.Second, "a stable descriptor count of innd", func() bool {
		time.Sleep(200 * time.Millisecond)
		n, _, _ = openFDs(pid)
		same := n == last
		last = n
		return same
	})
	return n
}

// smuggleConn sends extra right behind the first write (the ClientHello) in one segment and
// keeps the first 64 KiB the server sends.
type smuggleConn struct {
	net.Conn
	extra []byte
	once  sync.Once
	mu    sync.Mutex
	got   bytes.Buffer
}

func (c *smuggleConn) Write(p []byte) (int, error) {
	first := false
	c.once.Do(func() { first = true })
	if !first {
		return c.Conn.Write(p)
	}
	if _, err := c.Conn.Write(append(slices.Clone(p), c.extra...)); err != nil {
		return 0, err
	}
	return len(p), nil
}

func (c *smuggleConn) Read(p []byte) (int, error) {
	n, err := c.Conn.Read(p)
	c.mu.Lock()
	if room := 64<<10 - c.got.Len(); room > 0 {
		c.got.Write(p[:min(n, room)])
	}
	c.mu.Unlock()
	return n, err
}

// TestFeedTLSPlaintextAfterClientHello: an IHAVE with its article sent in plaintext right
// behind the ClientHello, in the same segment, is not executed: no plaintext reply comes back
// and the article is not stored. innd goes on serving TLS peers.
func TestFeedTLSPlaintextAfterClientHello(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	id := msgID(t)
	sc := &smuggleConn{Conn: mustDialFrom(t, s.FeedTLS.Addr, PeerIP),
		extra: []byte("IHAVE " + id + "\r\n" + wire(newArticle(id, "e2e.test", "smuggled", "body")))}
	tc := tls.Client(sc, s.FeedTLS.ClientConfig())
	_ = tc.SetDeadline(time.Now().Add(10 * time.Second))
	if err := tc.Handshake(); err != nil {
		t.Logf("handshake with plaintext behind the ClientHello: %v", err)
	} else {
		_, closed := readUntilClosed(tc, 10*time.Second)
		t.Logf("handshake completed on the client side; closed by innd: %v", closed)
	}
	_ = tc.Close()
	sc.mu.Lock()
	got := slices.Clone(sc.got.Bytes())
	sc.mu.Unlock()
	if nntpReply.Match(got) {
		t.Errorf("innd answered the smuggled plaintext: %q", got)
	}

	p := s.TLSPeer(t)
	expect(t, p, 203, "MODE STREAM")
	expect(t, p, 205, "QUIT")
	expect(t, s.Reader(t), 430, "STAT %s", id)
}

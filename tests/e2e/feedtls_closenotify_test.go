package e2e

// A feed TLS peer that closes cleanly must get innd's reciprocal close_notify.

import (
	"bufio"
	"crypto/tls"
	"errors"
	"io"
	"net"
	"strings"
	"testing"
	"time"

	testkit "github.com/go-while/nntp-testkit"
)

// crypto/tls may return io.EOF for a TCP close at a record boundary.
// Give a transport EOF its own error so only a TLS close_notify can
// produce io.EOF in this test.
type strictCloseConn struct{ net.Conn }

func (c strictCloseConn) Read(p []byte) (int, error) {
	n, err := c.Conn.Read(p)
	if err == io.EOF {
		err = errors.New("TCP connection closed without TLS close_notify")
	}
	return n, err
}

// TestFeedTLSPeerCloseGetsCloseNotify checks that innd answers a peer's
// close_notify with its own TLS close alert.
func TestFeedTLSPeerCloseGetsCloseNotify(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})

	nc := mustDialFrom(t, s.FeedTLS.Addr, PeerIP)
	tc := tls.Client(strictCloseConn{nc}, s.FeedTLS.ClientConfig())
	defer func() { _ = tc.Close() }()
	if err := tc.SetDeadline(time.Now().Add(testkit.Deadline())); err != nil {
		t.Fatal(err)
	}

	br := bufio.NewReader(tc)
	greeting, err := br.ReadString('\n')
	if err != nil {
		t.Fatalf("greeting over TLS: %v", err)
	}
	if !strings.HasPrefix(greeting, "200") {
		t.Fatalf("greeting over TLS: %q, want a 200 greeting", greeting)
	}

	// Close our write side cleanly.  This sends a TLS close_notify to innd with no QUIT first.
	if err := tc.CloseWrite(); err != nil {
		t.Fatalf("CloseWrite: %v", err)
	}

	// Drain anything innd still sends, then check how the stream ended.
	buf := make([]byte, 512)
	for {
		if _, err = tc.Read(buf); err != nil {
			break
		}
	}
	if err != io.EOF {
		t.Errorf("read after our close_notify: %v, want clean io.EOF (innd's reciprocal close_notify)", err)
	}
}

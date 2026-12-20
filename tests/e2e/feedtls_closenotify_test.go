package e2e

// A feed TLS peer that closes cleanly must get innd's reciprocal close_notify.

import (
	"bufio"
	"io"
	"strings"
	"testing"
	"time"

	testkit "github.com/go-while/nntp-testkit"
)

// TestFeedTLSPeerCloseGetsCloseNotify: when a feed TLS peer shuts down its write side cleanly
// (a TLS close_notify) innd must answer with its own close_notify before closing the socket, so
// the peer sees an orderly TLS shutdown rather than a truncated connection.  innd treated the
// peer's end-of-file as a failure and freed the session without SSL_shutdown, so it sent no
// close alert; a Go peer's read then returned io.ErrUnexpectedEOF.  With the reciprocal alert the
// read returns a clean io.EOF.
//
// The test uses a raw tls.Conn rather than the client helper so it can half-close and read the
// alert directly.
func TestFeedTLSPeerCloseGetsCloseNotify(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})

	tc, err := dialFeedTLS(s.FeedTLS.Addr, PeerIP, s.FeedTLS.ClientConfig(), testkit.Deadline())
	if err != nil {
		t.Fatalf("TLS to feedtlsport %s from %s: %v", s.FeedTLS.Addr, PeerIP, err)
	}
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

	// Drain anything innd still sends, then check how the stream ended.  A reciprocal
	// close_notify surfaces in Go as a clean io.EOF; a dropped connection with no alert surfaces
	// as io.ErrUnexpectedEOF.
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

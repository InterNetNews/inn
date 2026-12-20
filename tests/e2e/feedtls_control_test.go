package e2e

// innd recreating its control channel (SIGUSR1) while a feed TLS connection is active.

import (
	"syscall"
	"testing"
	"time"
)

// TestFeedTLSControlResetUnderActiveFeed: SIGUSR1 makes innd close and recreate its control
// channel.  Under libevent that runs CHANclose, which frees the descriptor's libevent event
// and any TLS session (feed_forget).  innd must do that from its main loop, not from the
// signal handler interrupting event_base_loop, or it frees libevent and OpenSSL state from
// inside the running loop.  With a TLS peer connected and feeding, innd must survive the
// signal, recover its control channel promptly rather than after the idle timeout, and keep
// serving the TLS feed.  Run under a memory checker (valgrind) to catch the freed-from-signal
// use after free that this exercises; a plain run only catches a crash.
func TestFeedTLSControlResetUnderActiveFeed(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	p := s.TLSPeer(t)

	// Feed one article so the TLS channel holds session state when the signal arrives.
	before := msgID(t)
	expect(t, p, 335, "IHAVE %s", before)
	send(t, p, wire(newArticle(before, "e2e.test", "before SIGUSR1", "body")))
	status(t, p, 235, "IHAVE over TLS before SIGUSR1")

	if err := syscall.Kill(s.Proc.Pid(), syscall.SIGUSR1); err != nil {
		t.Fatal(err)
	}

	// The control channel must come back without waiting for the idle timeout.  innd must
	// also still be running: a use after free or crash from the signal handler would end it.
	start := time.Now()
	waitFor(t, 5*time.Second, "ctlinnd to work after SIGUSR1 under an active TLS feed", func() bool {
		_, err := s.TryRun("ctlinnd", "-t", "1", "mode")
		return err == nil
	})
	t.Logf("control channel recovered %v after SIGUSR1", time.Since(start))
	select {
	case <-s.Proc.Done():
		t.Fatalf("innd exited after SIGUSR1 under an active TLS feed:\n%s", s.Proc.Stderr())
	default:
	}

	// The TLS feed still works after the reset.
	after := msgID(t)
	expect(t, p, 335, "IHAVE %s", after)
	send(t, p, wire(newArticle(after, "e2e.test", "after SIGUSR1", "body")))
	status(t, p, 235, "IHAVE over TLS after SIGUSR1")
	expect(t, p, 205, "QUIT")
}

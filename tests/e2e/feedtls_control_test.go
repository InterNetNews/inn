package e2e

// innd recreating its control channel (SIGUSR1) while a feed TLS connection is active.

import (
	"context"
	"os"
	"path/filepath"
	"syscall"
	"testing"
	"time"
)

// TestFeedTLSControlResetUnderActiveFeed checks that SIGUSR1 restores a missing
// control channel while the same TLS feed continues to accept articles.
func TestFeedTLSControlResetUnderActiveFeed(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	p := s.TLSPeer(t)

	// Feed one article so the TLS channel holds session state when the signal arrives.
	before := msgID(t)
	expect(t, p, 335, "IHAVE %s", before)
	send(t, p, wire(newArticle(before, "e2e.test", "before SIGUSR1", "body")))
	status(t, p, 235, "IHAVE over TLS before SIGUSR1")

	// Without removing the old name, ctlinnd could succeed before innd
	// processes the signal or even if it never recreates the channel.
	if err := os.Remove(filepath.Join(s.Dir, "run", "control")); err != nil {
		t.Fatal(err)
	}
	start := time.Now()
	deadline := start.Add(5 * time.Second)
	ctx, cancel := context.WithDeadline(t.Context(), deadline)
	defer cancel()
	if err := syscall.Kill(s.Proc.Pid(), syscall.SIGUSR1); err != nil {
		t.Fatal(err)
	}

	// All probes share the same deadline, including the final command.
	var out string
	var err error
	for time.Now().Before(deadline) && ctx.Err() == nil {
		out, err = s.runInputContext(ctx, "", "ctlinnd", "-t", "1", "mode")
		if err == nil {
			break
		}
		time.Sleep(50 * time.Millisecond)
	}
	if err != nil || !time.Now().Before(deadline) || ctx.Err() != nil {
		t.Fatalf("timed out after 5s waiting for ctlinnd after SIGUSR1: %v\n%s", err, out)
	}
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

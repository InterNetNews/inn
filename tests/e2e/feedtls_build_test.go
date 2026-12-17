package e2e

// Helpers of the feed TLS tests: whether INN was built with feed TLS and whether this host
// can run the tests.

import (
	"net"
	"os"
	"path/filepath"
	"regexp"
	"sync"
	"testing"
)

// EnvFeedTLS names the environment variable that says whether the INN under test was built
// with feed TLS (HAVE_FEED_TLS): "1" or "0". Unset, the tests read HAVE_FEED_TLS from
// include/config.h of the configured source tree they run in.
const EnvFeedTLS = "INN_E2E_FEED_TLS"

// feedTLSBuild tells whether the INN under test was built with feed TLS, from INN_E2E_FEED_TLS
// or include/config.h, and fails the test when neither tells. It does not ask the programs:
// a build that wrongly accepted feed TLS options would then look like a build with feed TLS.
func feedTLSBuild(tb testing.TB) bool {
	tb.Helper()
	switch v := os.Getenv(EnvFeedTLS); v {
	case "1":
		return true
	case "0":
		return false
	case "":
	default:
		tb.Fatalf("%s=%q, want 1 or 0", EnvFeedTLS, v)
	}
	b, err := os.ReadFile(filepath.Join("..", "..", "include", "config.h"))
	switch {
	case err != nil:
		tb.Fatalf("set %s to 1 or 0: whether INN was built with feed TLS (%v)", EnvFeedTLS, err)
	case regexp.MustCompile(`(?m)^#define HAVE_FEED_TLS 1$`).Match(b):
		return true
	case regexp.MustCompile(`(?m)^/\* #undef HAVE_FEED_TLS \*/$`).Match(b):
		return false
	}
	tb.Fatalf("include/config.h does not mention HAVE_FEED_TLS: set %s to 1 or 0", EnvFeedTLS)
	return false
}

// requireFeedTLS skips the test unless PeerIP is usable (requirePeerIP) and INN was built
// with feed TLS (feedTLSBuild). Then the
// installed programs must agree: innconfval knows feedtlsport and innfeed -C accepts
// "tls: true"; any other answer fails the test.
func requireFeedTLS(tb testing.TB, s *Site) {
	tb.Helper()
	requirePeerIP(tb)
	if !feedTLSBuild(tb) {
		tb.Skip("INN was built without feed TLS (configure --with-libevent and --with-openssl)")
	}
	if out, err := s.TryRun("innconfval", "feedtlsport"); err != nil {
		tb.Fatalf("innconfval feedtlsport in a build with feed TLS: %v\n%s", err, out)
	}
	probe := filepath.Join(s.Dir, "etc", "feedtls-probe.conf")
	s.writeFile(tb, filepath.Join("etc", "feedtls-probe.conf"), "tls: true\n")
	if out, err := s.TryRun("innfeed", "-C", "-c", probe); err != nil {
		tb.Fatalf("innfeed -C on a file with tls: true in a build with feed TLS: %v\n%s", err, out)
	}
}

// peerIPProbe keeps the answer of requirePeerIP for the run.
var peerIPProbe struct {
	once sync.Once
	err  error
}

// requirePeerIP skips tb when PeerIP cannot be used as a source address. Linux routes all
// of 127.0.0.0/8 to the loopback interface; BSD and macOS have only 127.0.0.1 on lo0 unless
// an alias is added.
func requirePeerIP(tb testing.TB) {
	tb.Helper()
	peerIPProbe.once.Do(func() {
		l, err := net.Listen("tcp", net.JoinHostPort(PeerIP, "0"))
		if err == nil {
			_ = l.Close()
		}
		peerIPProbe.err = err
	})
	if peerIPProbe.err != nil {
		tb.Skipf("Not checked: %s is not usable as a source address here (%v); "+
			"on BSD and macOS: ifconfig lo0 alias %s", PeerIP, peerIPProbe.err, PeerIP)
	}
}

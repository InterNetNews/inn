package e2e

// innfeed with tls: true against fake TLS peers: verification of the server certificate and a
// stalled handshake.

import (
	"context"
	"crypto/tls"
	"net"
	"os/exec"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/go-while/nntp-testkit/fakeserver"
	"github.com/go-while/nntp-testkit/tlscert"
)

// newTLSPeer starts a fake transit peer with implicit TLS (cfg) on addr ("" = a free port of
// 127.0.0.1) that records what it accepts.
func newTLSPeer(tb testing.TB, cfg *tls.Config, addr string) (*fakeserver.Server, *collector) {
	tb.Helper()
	col := &collector{}
	return fakeserver.NewPeer(tb, fakeserver.Options{TLS: cfg, Addr: addr},
		&fakeserver.PeerOptions{OnArticle: col.add}), col
}

// innfeedTLSSite starts a site that trusts ca (tlscafile) and whose innfeed feeds every
// article to the peer "fake" at ipName and port with tls: true. The fake peers listen on
// 127.0.0.1 only: force-ipv4 keeps innfeed from trying ::1 first for a name such as
// localhost (a refused connection there costs a reconnect period).
func innfeedTLSSite(tb testing.TB, ca *tlscert.CA, ipName string, port int) *Site {
	tb.Helper()
	return NewSite(tb, SiteOptions{
		FeedTLS:   &FeedTLSOptions{CA: ca, NoListener: true},
		Newsfeeds: innfeedNewsfeeds("fake"),
		Etc: map[string]string{"innfeed.conf": innfeedConf("fake", ipName, port,
			"tls: true", "force-ipv4: true")},
	})
}

// skipWithoutFeedTLS skips tb unless PeerIP is usable and INN was built with feed TLS
// (requirePeerIP, feedTLSBuild). It is for tests whose sites are made in subtests: without
// it such a test passes when all its subtests skip.
func skipWithoutFeedTLS(tb testing.TB) {
	tb.Helper()
	requirePeerIP(tb)
	if !feedTLSBuild(tb) {
		tb.Skip("INN was built without feed TLS (configure --with-libevent and --with-openssl)")
	}
}

// TestFeedTLSInnfeedVerified: innfeed with tls: true verifies a certificate for 127.0.0.1
// issued by the CA in tlscafile, sends no SNI for an IP address, uses TLS 1.2 or later and
// delivers the articles.
func TestFeedTLSInnfeedVerified(t *testing.T) {
	ca := tlscert.NewCA(t)
	leaf := ca.Issue(t, tlscert.Options{IPs: []net.IP{net.IPv4(127, 0, 0, 1)}})
	var mu sync.Mutex
	var versions []uint16
	col := &collector{}
	srv := fakeserver.NewPeer(t, fakeserver.Options{TLS: leaf.ServerConfig()}, &fakeserver.PeerOptions{
		OnArticle: col.add,
		BeforeReply: func(c *fakeserver.Conn, _, _, _ string) {
			if st, ok := c.TLSState(); ok {
				mu.Lock()
				versions = append(versions, st.Version)
				mu.Unlock()
			}
		},
	})
	s := innfeedTLSSite(t, ca, "127.0.0.1", srv.Port())
	ids := s.Inject(t, "e2e.test", 3)
	waitFor(t, 30*time.Second, "innfeed to deliver 3 articles over TLS", func() bool { return col.has(ids...) })
	if names := srv.TLSServerNames(); slices.ContainsFunc(names, func(n string) bool { return n != "" }) {
		t.Errorf("SNI %q sent for the IP address 127.0.0.1", names)
	}
	mu.Lock()
	defer mu.Unlock()
	if slices.ContainsFunc(versions, func(v uint16) bool { return v < tls.VersionTLS12 }) {
		t.Errorf("TLS versions %x, want 1.2 or later", versions)
	}
}

// TestFeedTLSInnfeedUntrusted: innfeed refuses a certificate its trust store and tlscafile do
// not vouch for (unknown CA) with the server-side error of openssl s_client (newRefusal),
// logs the self-signed certificate error, retries, keeps the articles and delivers them once the
// peer presents a trusted certificate.
func TestFeedTLSInnfeedUntrusted(t *testing.T) {
	skipWithoutFeedTLS(t)
	ca := tlscert.NewCA(t)
	loopback := tlscert.Options{IPs: []net.IP{net.IPv4(127, 0, 0, 1)}}
	x := newRefusal(t, tlscert.SelfSigned(t, loopback).ServerConfig(), ca, "127.0.0.1", verifyFailed, "signed certificate")
	s := innfeedTLSSite(t, ca, "127.0.0.1", x.r.Port())
	ids := s.Inject(t, "e2e.test", 2)
	expectRefused(t, s, x, 2, ca.Issue(t, loopback).ServerConfig(), ids)
}

// verifyFailed is the generic certificate error from openssl s_client.
// innfeed logs the specific verification error instead.
const verifyFailed = "certificate verify failed"

// resolvesToLoopback tells whether the system resolver (getent, else Go's) maps name to
// 127.0.0.1 within 10 seconds, as innfeed's getaddrinfo would need.
func resolvesToLoopback(name string) bool {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	if getent, err := exec.LookPath("getent"); err == nil {
		out, err := exec.CommandContext(ctx, getent, "ahostsv4", name).Output()
		return err == nil && strings.Contains(string(out), "127.0.0.1")
	}
	ips, err := net.DefaultResolver.LookupIP(ctx, "ip4", name)
	return err == nil && slices.ContainsFunc(ips, func(ip net.IP) bool { return ip.Equal(net.IPv4(127, 0, 0, 1)) })
}

// TestFeedTLSInnfeedName: the certificate must name ip-name in a subject alternative name:
// a wrong IP address or DNS name is refused, the common name is never checked, a full
// wildcard matches and a partial wildcard ("e2e*.") does not (lib/feed-context.c). Cases with
// a name that does not resolve to 127.0.0.1 on this system are skipped. A refused case
// fails with the server-side error of openssl s_client (newRefusal; for the common name and
// the partial wildcard, which s_client would accept, the reference checks a name the
// certificate lacks, so only innfeed's log line shows why it refused) and then delivers to
// a certificate for ip-name from the same CA on the same address.
func TestFeedTLSInnfeedName(t *testing.T) {
	skipWithoutFeedTLS(t)
	const wild = "e2ex.feedtls.localhost"
	for _, tc := range []struct {
		name, ipName string
		leaf         tlscert.Options
		ok           bool
		ref          string // the name the reference openssl checks; "" = ipName
	}{
		{"wrong IP", "127.0.0.1", tlscert.Options{IPs: []net.IP{net.IPv4(127, 0, 0, 2)}}, false, ""},
		{"wrong DNS", "localhost", tlscert.Options{DNSNames: []string{"other.invalid"}}, false, ""},
		{"common name only", "localhost", tlscert.Options{CommonName: "localhost", IPs: []net.IP{net.IPv4(127, 0, 0, 2)}}, false, "other.invalid"},
		{"DNS", "localhost", tlscert.Options{DNSNames: []string{"localhost"}}, true, ""},
		{"wildcard", wild, tlscert.Options{DNSNames: []string{"*.feedtls.localhost"}}, true, ""},
		{"partial wildcard", wild, tlscert.Options{DNSNames: []string{"e2e*.feedtls.localhost"}}, false, "other.invalid"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			if tc.ipName != "127.0.0.1" && !resolvesToLoopback(tc.ipName) {
				t.Skipf("Not checked: %s does not resolve to 127.0.0.1 here", tc.ipName)
			}
			ca := tlscert.NewCA(t)
			if !tc.ok {
				reason := "hostname mismatch"
				good := tlscert.Options{DNSNames: []string{tc.ipName}}
				if ip := net.ParseIP(tc.ipName); ip != nil {
					reason = "IP address mismatch"
					good = tlscert.Options{IPs: []net.IP{ip}}
				}
				x := newRefusal(t, ca.Issue(t, tc.leaf).ServerConfig(), ca, or(tc.ref, tc.ipName), verifyFailed, reason)
				s := innfeedTLSSite(t, ca, tc.ipName, x.r.Port())
				expectRefused(t, s, x, 1, ca.Issue(t, good).ServerConfig(), s.Inject(t, "e2e.test", 1))
				return
			}
			srv, got := newTLSPeer(t, ca.Issue(t, tc.leaf).ServerConfig(), "")
			s := innfeedTLSSite(t, ca, tc.ipName, srv.Port())
			ids := s.Inject(t, "e2e.test", 1)
			waitFor(t, 30*time.Second, "innfeed to deliver the article", func() bool { return got.has(ids...) })
			if names := srv.TLSServerNames(); !slices.Contains(names, tc.ipName) {
				t.Errorf("SNI %q, want %s", names, tc.ipName)
			}
		})
	}
}

// TestFeedTLSInnfeedValidity: an expired and a not yet valid certificate are refused with
// the server-side error of openssl s_client (newRefusal); a valid one from the same CA on
// the same address is then accepted.
func TestFeedTLSInnfeedValidity(t *testing.T) {
	skipWithoutFeedTLS(t)
	loopback := []net.IP{net.IPv4(127, 0, 0, 1)}
	for name, leaf := range map[string]tlscert.Options{
		"expired":       {IPs: loopback, Expired: true},
		"not yet valid": {IPs: loopback, NotYetValid: true},
	} {
		t.Run(name, func(t *testing.T) {
			ca := tlscert.NewCA(t)
			reason := "not yet valid"
			if leaf.Expired {
				reason = "expired"
			}
			x := newRefusal(t, ca.Issue(t, leaf).ServerConfig(), ca, "127.0.0.1", verifyFailed, reason)
			s := innfeedTLSSite(t, ca, "127.0.0.1", x.r.Port())
			good := ca.Issue(t, tlscert.Options{IPs: loopback}).ServerConfig()
			expectRefused(t, s, x, 1, good, s.Inject(t, "e2e.test", 1))
		})
	}
}

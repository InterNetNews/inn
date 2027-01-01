package e2e

// Helpers of the feed TLS tests: innd's implicit TLS listener (feedtlsport) and innfeed's
// tls option.

import (
	"bytes"
	"crypto/tls"
	"crypto/x509"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"testing"
	"time"

	testkit "github.com/go-while/nntp-testkit"
	"github.com/go-while/nntp-testkit/client"
	"github.com/go-while/nntp-testkit/tlscert"
)

// FeedTLSOptions sets up feed TLS on a site (SiteOptions.FeedTLS): a certificate issued by
// tlscert in etc/feedtls (cert.pem, key.pem with mode 0600, ca.pem) as tlscertfile, tlskeyfile
// and tlscafile, and feedtlsport on a free port of 127.0.0.1. NewSite skips the test when INN
// was built without feed TLS (libevent and OpenSSL).
type FeedTLSOptions struct {
	CA         *tlscert.CA     // issuer of the certificate, and tlscafile; nil = a new CA
	Leaf       tlscert.Options // the server certificate; zero = for localhost, 127.0.0.1, ::1
	NoListener bool            // only tlscafile, for innfeed: no feedtlsport, no certificate
}

// FeedTLSSite is the feed TLS setup of a site.
type FeedTLSSite struct {
	CA    *tlscert.CA
	Leaf  *tlscert.Leaf // nil with NoListener
	Files tlscert.Files // with NoListener, only CA is set
	Port  int           // feedtlsport; 0 with NoListener
	Addr  string        // 127.0.0.1:feedtlsport
}

// ClientConfig returns a client config that trusts the site's CA and checks 127.0.0.1.
func (f *FeedTLSSite) ClientConfig() *tls.Config { return f.CA.ClientConfig("127.0.0.1") }

// setupFeedTLS writes the certificate files and sets the inn.conf parameters in conf.
func (s *Site) setupFeedTLS(tb testing.TB, o *FeedTLSOptions, conf map[string]string) {
	tb.Helper()
	f := &FeedTLSSite{CA: o.CA}
	if f.CA == nil {
		f.CA = tlscert.NewCA(tb)
	}
	dir := filepath.Join(s.Dir, "etc", "feedtls")
	if o.NoListener {
		f.Files.CA = f.CA.WriteCA(tb, dir)
	} else {
		f.Leaf = f.CA.Issue(tb, o.Leaf)
		f.Files = f.Leaf.Write(tb, dir)
		for f.Port == 0 || strconv.Itoa(f.Port) == conf["port"] {
			f.Port = freePort(tb)
		}
		f.Addr = net.JoinHostPort("127.0.0.1", strconv.Itoa(f.Port))
		conf["feedtlsport"] = strconv.Itoa(f.Port)
		conf["tlscertfile"] = f.Files.Cert
		conf["tlskeyfile"] = f.Files.Key
	}
	conf["tlscafile"] = f.Files.CA
	s.FeedTLS = f
}

// dialFrom connects to addr from the local address from ("" = any) within the hang guard.
func dialFrom(addr, from string) (net.Conn, error) {
	d := net.Dialer{Timeout: testkit.Deadline()}
	if from != "" {
		d.LocalAddr = &net.TCPAddr{IP: net.ParseIP(from)}
	}
	return d.Dial("tcp", addr)
}

// mustDialFrom is dialFrom that fails the test on an error and closes the connection at the
// end of the test.
func mustDialFrom(tb testing.TB, addr, from string) net.Conn {
	tb.Helper()
	nc, err := dialFrom(addr, from)
	if err != nil {
		tb.Fatalf("dial %s from %s: %v", addr, from, err)
	}
	tb.Cleanup(func() { _ = nc.Close() })
	return nc
}

// dialFeedTLS connects to addr from the local address from and runs a TLS handshake with cfg
// within d.
func dialFeedTLS(addr, from string, cfg *tls.Config, d time.Duration) (*tls.Conn, error) {
	nc, err := dialFrom(addr, from)
	if err != nil {
		return nil, err
	}
	tc := tls.Client(nc, cfg)
	_ = tc.SetDeadline(time.Now().Add(d))
	if err := tc.Handshake(); err != nil {
		_ = nc.Close()
		return nil, err
	}
	_ = tc.SetDeadline(time.Time{})
	return tc, nil
}

// TLSPeer dials feedtlsport from PeerIP, verifies the site's certificate, reads the greeting
// and fails the test unless it is 200.
func (s *Site) TLSPeer(tb testing.TB) *client.Conn {
	tb.Helper()
	tc, err := dialFeedTLS(s.FeedTLS.Addr, PeerIP, s.FeedTLS.ClientConfig(), testkit.Deadline())
	if err != nil {
		tb.Fatalf("TLS to feedtlsport %s from %s: %v", s.FeedTLS.Addr, PeerIP, err)
	}
	c := client.New(tb, tc)
	g, err := c.ReadGreeting()
	if err != nil {
		tb.Fatalf("greeting over TLS: %v", err)
	}
	if code, _ := client.ParseCode(g); code != 200 {
		tb.Fatalf("greeting over TLS: %q, want 200", g)
	}
	return c
}

// servedCert returns the certificate that feedtlsport presents, verified against the CA.
func servedCert(s *Site) (*x509.Certificate, error) {
	tc, err := dialFeedTLS(s.FeedTLS.Addr, PeerIP, s.FeedTLS.ClientConfig(), 10*time.Second)
	if err != nil {
		return nil, err
	}
	defer func() { _ = tc.Close() }()
	return tc.ConnectionState().PeerCertificates[0], nil
}

// clientHello returns the first TLS record a Go client sends: its ClientHello.
func clientHello(tb testing.TB) []byte {
	tb.Helper()
	a, b := net.Pipe()
	defer func() { _ = a.Close(); _ = b.Close() }()
	go func() {
		_ = tls.Client(a, &tls.Config{ServerName: "127.0.0.1", MinVersion: tls.VersionTLS12}).Handshake()
	}()
	_ = b.SetDeadline(time.Now().Add(10 * time.Second))
	hdr := make([]byte, 5)
	if _, err := io.ReadFull(b, hdr); err != nil {
		tb.Fatalf("ClientHello header: %v", err)
	}
	body := make([]byte, int(hdr[3])<<8|int(hdr[4]))
	if _, err := io.ReadFull(b, body); err != nil {
		tb.Fatalf("ClientHello: %v", err)
	}
	return append(hdr, body...)
}

// readUntilClosed reads from c until the peer closes it or d passes, and returns the first
// 64 KiB read and whether it was closed: EOF, a reset or any other error but a timeout.
func readUntilClosed(c net.Conn, d time.Duration) (data []byte, closed bool) {
	_ = c.SetReadDeadline(time.Now().Add(d))
	var keep bytes.Buffer
	buf := make([]byte, 32<<10)
	for {
		n, err := c.Read(buf)
		if room := 64<<10 - keep.Len(); room > 0 {
			keep.Write(buf[:min(n, room)])
		}
		if err != nil {
			var ne net.Error
			return keep.Bytes(), !(errors.As(err, &ne) && ne.Timeout())
		}
	}
}

// openFDs returns the number of open descriptors of pid and how many of them are sockets
// (from /proc/<pid>/fd); ok is false where /proc is not available (not Linux).
func openFDs(pid int) (total, sockets int, ok bool) {
	if runtime.GOOS != "linux" {
		return 0, 0, false
	}
	dir := fmt.Sprintf("/proc/%d/fd", pid)
	entries, err := os.ReadDir(dir)
	if err != nil {
		return 0, 0, false
	}
	for _, e := range entries {
		if l, err := os.Readlink(filepath.Join(dir, e.Name())); err == nil && strings.HasPrefix(l, "socket:") {
			sockets++
		}
	}
	return len(entries), sockets, true
}

// setInnConf sets an inn.conf parameter of the site (for the next start of innd).
func setInnConf(tb testing.TB, s *Site, key, value string) {
	tb.Helper()
	var out []string
	for _, l := range strings.Split(strings.TrimRight(s.ReadFile(tb, "etc/inn.conf"), "\n"), "\n") {
		if !strings.HasPrefix(l, key+":") {
			out = append(out, l)
		}
	}
	s.WriteEtc(tb, "inn.conf", strings.Join(append(out, key+": "+value), "\n")+"\n")
}

// inndFails runs innd -f on the stopped site and fails the test unless it exits at startup
// with a message that contains want, on its output or in log/errlog (where innd's die()
// messages go): only the part of errlog written during this attempt counts.
func inndFails(tb testing.TB, s *Site, want string) {
	tb.Helper()
	const limit = 20 * time.Second
	errlog := filepath.Join(s.Dir, "log", "errlog")
	var before int64
	if st, err := os.Stat(errlog); err == nil {
		before = st.Size()
	}
	start := time.Now()
	out, err := runFor(s, limit, "innd", "-f")
	if b, rerr := os.ReadFile(errlog); rerr == nil && int64(len(b)) > before {
		out += "\nlog/errlog:\n" + string(b[before:min(int64(len(b)), before+4<<10)])
	}
	if err == nil || time.Since(start) >= limit-time.Second {
		tb.Fatalf("innd -f: %v after %v, want it to exit at startup with %q\n%s", err, time.Since(start), want, out)
	}
	if !strings.Contains(out, want) {
		tb.Errorf("innd -f exited (%v) without %q:\n%s", err, want, out)
	}
}

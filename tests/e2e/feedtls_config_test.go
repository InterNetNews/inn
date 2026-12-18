package e2e

// Configuration changes that came with feed TLS. The innfeed reload and naming tests
// also run against INN builds without feed TLS.

import (
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"testing"
	"time"

	"github.com/go-while/nntp-testkit/fakeserver"
)

// TestFeedTLSInnfeedPortChange: when port-number of a peer changes in innfeed.conf and innfeed
// rereads it on SIGHUP, its next connection goes to the new port. innfeed used to keep the
// addresses it had looked up, with the old port in them, until they expired.
func TestFeedTLSInnfeedPortChange(t *testing.T) {
	requirePeerIP(t)
	oldPeer, oldGot := newPeer(t, &fakeserver.PeerOptions{})
	newPeerSrv, newGot := newPeer(t, &fakeserver.PeerOptions{})
	s := NewSite(t, SiteOptions{
		Newsfeeds: innfeedNewsfeeds("fake"),
		Etc:       map[string]string{"innfeed.conf": innfeedConf("fake", "127.0.0.1", oldPeer.Port())},
	})
	first := s.Inject(t, "e2e.test", 1)
	waitFor(t, 30*time.Second, "innfeed to deliver to the old port", func() bool { return oldGot.has(first...) })

	s.WriteEtc(t, "innfeed.conf", innfeedConf("fake", "127.0.0.1", newPeerSrv.Port()))
	if err := syscall.Kill(innfeedPid(t, s), syscall.SIGHUP); err != nil {
		t.Fatalf("SIGHUP to innfeed: %v", err)
	}
	time.Sleep(time.Second) // no sign tells when innfeed has reread the file
	oldPeer.Close()         // drops innfeed's connection: it must reconnect

	second := s.Inject(t, "e2e.test", 1)
	waitFor(t, 45*time.Second, "innfeed to deliver to the new port after SIGHUP", func() bool { return newGot.has(second...) })
	if oldGot.has(second...) {
		t.Errorf("the article after the port change reached the old port")
	}
}

// TestFeedTLSInnfeedRejectedReload checks that SIGHUP reopens the log even when
// innfeed rejects the new configuration and keeps the previous peer.
func TestFeedTLSInnfeedRejectedReload(t *testing.T) {
	requirePeerIP(t)
	peer, got := newPeer(t, &fakeserver.PeerOptions{})
	conf := "debug-level: 1\n" + innfeedConf("fake", "127.0.0.1", peer.Port())
	s := NewSite(t, SiteOptions{
		Newsfeeds: innfeedNewsfeeds("fake"),
		Etc:       map[string]string{"innfeed.conf": conf},
	})
	first := s.Inject(t, "e2e.test", 1)
	waitFor(t, 30*time.Second, "delivery before SIGHUP", func() bool { return got.has(first...) })
	pid := innfeedPid(t, s)
	entry := fmt.Sprintf("[%d]: Giving article to peer: fake", pid)
	if !strings.Contains(s.ReadFile(t, "log/innfeed.log"), entry) {
		t.Fatalf("missing %q in innfeed.log before rotation", entry)
	}

	// A non-boolean tls parses but fails validation in either build. A syntax
	// error would make innfeed exit instead of keeping its old configuration.
	s.WriteEtc(t, "innfeed.conf", "tls: 42\n")
	out, err := s.TryRun("innfeed", "-C")
	if err == nil || !strings.Contains(out, "tls must be a boolean") {
		t.Fatalf("innfeed -C did not reject the tls value: %v\n%s", err, out)
	}
	logFile := filepath.Join(s.Dir, "log", "innfeed.log")
	if err := os.Rename(logFile, logFile+".old"); err != nil {
		t.Fatal(err)
	}
	if err := syscall.Kill(pid, syscall.SIGHUP); err != nil {
		t.Fatalf("SIGHUP to innfeed: %v", err)
	}
	waitFor(t, 10*time.Second, "innfeed to reopen its log after rejecting the reload", func() bool {
		_, err := os.Stat(logFile)
		return err == nil
	})

	second := s.Inject(t, "e2e.test", 1)
	waitFor(t, 30*time.Second, "delivery to the original peer after SIGHUP", func() bool { return got.has(second...) })
	if !strings.Contains(s.ReadFile(t, "log/innfeed.log"), entry) {
		t.Errorf("missing %q in the reopened innfeed.log", entry)
	}
}

// TestFeedTLSInnfeedNamedTLS: a group and a peer may be named tls in innfeed.conf, besides the
// boolean tls key: innfeed -C accepts the file and the running innfeed feeds the peer.
func TestFeedTLSInnfeedNamedTLS(t *testing.T) {
	requirePeerIP(t)
	peer, got := newPeer(t, &fakeserver.PeerOptions{})
	conf := fmt.Sprintf("%sgroup tls {\n    peer tls {\n        ip-name: \"127.0.0.1\"\n"+
		"        port-number: %d\n    }\n}\n", fastReconnect, peer.Port())
	s := NewSite(t, SiteOptions{
		Newsfeeds: innfeedNewsfeeds("tls"),
		Etc:       map[string]string{"innfeed.conf": conf},
	})
	out, err := s.TryRun("innfeed", "-C")
	if err != nil || !strings.Contains(out, "config loading succeeded") {
		t.Errorf("innfeed -C with a group and a peer named tls: %v\n%s", err, out)
	}
	ids := s.Inject(t, "e2e.test", 2)
	waitFor(t, 30*time.Second, "innfeed to deliver to the peer named tls", func() bool { return got.has(ids...) })
}

// TestFeedTLSRefusedWithoutBuild: in a build without feed TLS (no libevent or no OpenSSL),
// innfeed -C rejects tls: true and innd refuses to start with feedtlsport set, as documented
// (doc/pod/inn.conf.pod, doc/pod/innfeed.conf.pod). Skipped when feed TLS is built
// (feedTLSBuild).
func TestFeedTLSRefusedWithoutBuild(t *testing.T) {
	if feedTLSBuild(t) {
		t.Skip("INN was built with feed TLS")
	}
	s := NewSite(t, SiteOptions{})
	probe := filepath.Join(s.Dir, "etc", "feedtls-probe.conf")
	s.writeFile(t, filepath.Join("etc", "feedtls-probe.conf"), "tls: true\n")
	out, err := s.TryRun("innfeed", "-C", "-c", probe)
	if err == nil || !strings.Contains(out, "tls requires libevent and OpenSSL") {
		t.Errorf("innfeed -C on a file with tls: true: %v, want a failure with "+
			"\"tls requires libevent and OpenSSL\"\n%s", err, out)
	}
	if out, err := s.TryRun("innconfval", "feedtlsport"); err != nil {
		t.Fatalf("innconfval feedtlsport: %v\n%s", err, out)
	}
	s.Stop(t)
	port := freePort(t)
	for strconv.Itoa(port) == s.Addr[len("127.0.0.1:"):] {
		port = freePort(t)
	}
	setInnConf(t, s, "feedtlsport", strconv.Itoa(port))
	inndFails(t, s, "feedtlsport requires libevent and OpenSSL")
}

// fastReconnect makes innfeed retry a failed connection after 1, then 2 seconds, and read
// back what it spooled while it had no connection within a second or two.
//
// While a peer has no connection, innfeed writes new articles to the output backlog file
// ("spooling no active connections"). A connection reads the backlog only through the input
// file, and innfeed moves the output file to the input file only once backlog-rotate-period
// seconds (default 60) have passed since the last move (innfeed/tape.c rotationDue, checked
// in getArticle when a connection asks for articles, as after "remote MODE STREAM"). With
// the default, a peer that comes back within a minute gets nothing from the backlog until
// another article arrives after that minute. backlog-rotate-period 0 makes the move due one
// second after the last one. backlog-ckpt-period and backlog-newfile-period only rewrite the
// input file and pick up hand-made backlog files, and tapeTakeArticle writes a spooled
// article straight to the file whatever backlog-highwater is: none of them delays the
// read-back.
const fastReconnect = "initial-reconnect-time: 1\nmax-reconnect-time: 2\nbacklog-rotate-period: 0\n"

// innfeedNewsfeeds feeds every article to innfeed's peer.
func innfeedNewsfeeds(peer string) string {
	return "ME:*::\ninnfeed!:!*:Tc,Wnm*:@bindir@/innfeed\n" + peer + ":*:Tm:innfeed!\n"
}

// innfeedConf is an innfeed.conf with fastReconnect and one peer; extra are further lines of
// the peer ("tls: true").
func innfeedConf(peer, ipName string, port int, extra ...string) string {
	var b strings.Builder
	fmt.Fprintf(&b, "%speer %s {\n    ip-name: \"%s\"\n    port-number: %d\n", fastReconnect, peer, ipName, port)
	for _, e := range extra {
		b.WriteString("    " + e + "\n")
	}
	b.WriteString("}\n")
	return b.String()
}

// innfeedPid waits for run/innfeed.pid and returns the PID in it.
func innfeedPid(tb testing.TB, s *Site) int {
	tb.Helper()
	var pid int
	waitFor(tb, 10*time.Second, "run/innfeed.pid", func() bool {
		b, err := os.ReadFile(filepath.Join(s.Dir, "run", "innfeed.pid"))
		pid, _ = strconv.Atoi(strings.TrimSpace(string(b)))
		return err == nil && pid > 0
	})
	return pid
}

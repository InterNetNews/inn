package e2e

// innd's feedtlsport: large articles, stalled and vanishing peers, max-connections.

import (
	"crypto/tls"
	"errors"
	"fmt"
	"net"
	"os"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"syscall"
	"testing"
	"time"

	testkit "github.com/go-while/nntp-testkit"
	"github.com/go-while/nntp-testkit/client"
)

// TestFeedTLSLargeArticle: an article of about 5 MB (with dot-stuffed lines) fed with
// TAKETHIS over TLS is stored intact; nnrpd returns the same body.
func TestFeedTLSLargeArticle(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}, InnConf: map[string]string{"maxartsize": "0"}})
	body := make([]string, 75000)
	for i := range body {
		body[i] = fmt.Sprintf("%06d %s", i, strings.Repeat("x", 62))
		if i%1000 == 0 {
			body[i] = "." + body[i]
		}
	}
	id := msgID(t)
	p := s.TLSPeer(t)
	expect(t, p, 203, "MODE STREAM")
	send(t, p, "TAKETHIS "+id+"\r\n"+wire(newArticle(id, "e2e.test", "large over tls", body...)))
	status(t, p, 239, "TAKETHIS of a 5 MB article over TLS")
	expect(t, p, 205, "QUIT")

	r := s.Reader(t)
	expect(t, r, 222, "BODY %s", id)
	got := r.ReadDotLines()
	if !slices.Equal(got, body) {
		i := 0
		for i < min(len(got), len(body)) && got[i] == body[i] {
			i++
		}
		t.Errorf("BODY: %d lines, want %d; first difference at line %d", len(got), len(body), i)
	}
}

// TestFeedTLSStalledPeer: a peer that pipelines CHECKs and stops reading the replies (a
// small receive buffer makes innd's writes block) is closed by peertimeout, over plaintext
// ("plain", the control) and over TLS ("tls") alike; other peers are served meanwhile. The
// test follows the stalled channel in ctlinnd name: still there after another peer was
// served, idle for about peertimeout when last seen, then gone.
//
// innd checks peertimeout only while it walks its channel table, and it walks it only after
// a wait that reported activity: on a wait that returns nothing it goes back to waiting, and
// the walk stops once the active channels are handled (innd/chan.c CHANreadloop, the
// "count == 0" continue and the break at the end of the walk). On an otherwise idle innd a
// stalled peer is never timed out, over plaintext as over TLS. So a second peer sends a
// CHECK every 250ms while the test waits, as on a server with traffic.
func TestFeedTLSStalledPeer(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}, InnConf: map[string]string{
		"peertimeout": fmt.Sprint(stallTimeout), "chaninacttime": fmt.Sprint(stallInact)}})
	closed := map[string]bool{}
	for _, mode := range []string{"plain", "tls"} {
		t.Run(mode, func(t *testing.T) { closed[mode] = stallPeer(t, s, mode == "tls") })
	}
	if closed["plain"] != closed["tls"] {
		t.Errorf("stalled peer closed: plain %v, TLS %v; TLS must behave as plain", closed["plain"], closed["tls"])
	}
}

// peertimeout and chaninacttime of TestFeedTLSStalledPeer: innd closes an idle peer at the
// first inactivity check (every chaninacttime seconds) past peertimeout, here at an idle
// time of about 7s (innd/chan.c, "inactive" then "timeout"). stallWindow bounds the wait for
// the close from the end of the flood.
const (
	stallTimeout, stallInact = 5, 3
	stallWindow              = 20 * time.Second
)

// peerChannels returns the NNTP channels of the peer e2e (PeerIP) that ctlinnd name lists:
// channel number and idle seconds.
func peerChannels(tb testing.TB, s *Site) map[int]int {
	tb.Helper()
	chans := map[int]int{}
	for _, m := range peerChannel.FindAllStringSubmatch(s.Ctlinnd(tb, "name", ""), -1) {
		fd, _ := strconv.Atoi(m[1])
		chans[fd], _ = strconv.Atoi(m[2])
	}
	return chans
}

// peerChannel matches a line of ctlinnd name for an NNTP channel from PeerIP; innd names
// a peer channel by its address (CHANname, innd/cc.c CCnameWriteInfo).
var peerChannel = regexp.MustCompile(`(?m)^` + regexp.QuoteMeta(PeerIP) + `:(\d+):nntp:(\d+):`)

// stallPeer connects a peer with a 4 KiB receive buffer to the plain port or feedtlsport,
// pipelines CHECKs without reading the replies and keeps innd busy with another peer. It
// fails the test unless innd's channel of the stalled peer outlives a feed by another peer,
// shows an idle time near peertimeout when last listed, and is gone within stallWindow, and
// unless innd then logs the timeout (subtest "syslog", see needSyslog); it reports whether
// the channel was gone.
func stallPeer(t *testing.T, s *Site, useTLS bool) bool {
	t.Helper()
	addr := s.Addr
	if useTLS {
		addr = s.FeedTLS.Addr
	}
	waitFor(t, 10*time.Second, "no channel of the peer left", func() bool { return len(peerChannels(t, s)) == 0 })
	cursor := tryJournalCursor()
	d := net.Dialer{Timeout: testkit.Deadline(), LocalAddr: &net.TCPAddr{IP: net.ParseIP(PeerIP)},
		Control: func(_, _ string, rc syscall.RawConn) error {
			return rc.Control(func(fd uintptr) {
				_ = syscall.SetsockoptInt(int(fd), syscall.SOL_SOCKET, syscall.SO_RCVBUF, 4096)
			})
		}}
	nc, err := d.Dial("tcp", addr)
	if err != nil {
		t.Fatal(err)
	}
	conn := nc
	if useTLS {
		conn = tls.Client(nc, s.FeedTLS.ClientConfig())
	}
	c := client.New(t, conn)
	if g, err := c.ReadGreeting(); err != nil || !strings.HasPrefix(g, "200 ") {
		t.Fatalf("greeting: %q, %v", g, err)
	}
	expect(t, c, 203, "MODE STREAM")
	chans := peerChannels(t, s)
	if len(chans) != 1 {
		t.Fatalf("ctlinnd name lists %d channels of the peer, want the stalled one: %v", len(chans), chans)
	}
	var fd int
	for k := range chans {
		fd = k
	}

	var flood strings.Builder
	pad := strings.Repeat("p", 180)
	for i := range 20000 {
		fmt.Fprintf(&flood, "CHECK <stall.%d.%s@e2e.test>\r\n", i, pad)
	}
	// innd stops reading commands while replies are unsent, so the write may block. The
	// deadline leaves time to feed another peer before peertimeout.
	_ = conn.SetWriteDeadline(time.Now().Add(2 * time.Second))
	n, err := conn.Write([]byte(flood.String()))
	if err != nil && !errors.Is(err, os.ErrDeadlineExceeded) {
		t.Fatalf("flood: %d of %d bytes written: %v", n, flood.Len(), err)
	}
	t.Logf("flood: %d of %d bytes written: %v", n, flood.Len(), err)
	stalled := time.Now()

	p := s.TLSPeer(t)
	id := msgID(t)
	expect(t, p, 335, "IHAVE %s", id)
	send(t, p, wire(newArticle(id, "e2e.test", "beside a stalled peer", "body")))
	status(t, p, 235, "IHAVE beside a stalled peer")
	expect(t, p, 205, "QUIT")
	expect(t, s.Reader(t), 223, "STAT %s", id)
	if _, ok := peerChannels(t, s)[fd]; !ok {
		t.Fatalf("channel %d of the stalled peer gone %v after the flood, before peertimeout", fd, time.Since(stalled))
	}

	tick := s.Peer(t)
	expect(t, tick, 203, "MODE STREAM")
	idle, gone := -1, time.Duration(0)
	for i := 0; gone == 0 && time.Since(stalled) < stallWindow; i++ {
		expect(t, tick, 238, "CHECK <tick.%d.%d@e2e.test>", i, time.Now().UnixNano())
		if i%4 == 0 {
			if n, ok := peerChannels(t, s)[fd]; ok {
				idle = n
			} else {
				gone = time.Since(stalled)
			}
		}
		time.Sleep(250 * time.Millisecond)
	}
	expect(t, tick, 205, "QUIT")
	t.Logf("channel %d: last listed with %ds idle, gone %v after the flood", fd, idle, gone)
	switch {
	case gone == 0:
		t.Errorf("stalled peer's channel %d still there %v after the flood (peertimeout %d, chaninacttime %d)",
			fd, stallWindow, stallTimeout, stallInact)
	case idle < stallTimeout-1:
		t.Errorf("stalled peer's channel %d closed after %ds idle, before peertimeout %d", fd, idle, stallTimeout)
	}
	if _, closed := readUntilClosed(conn, 5*time.Second); !closed {
		t.Errorf("stalled peer: connection still open on its side after innd dropped channel %d", fd)
	}
	if gone != 0 {
		t.Run("syslog", func(t *testing.T) {
			timeout := func(l string) bool { return strings.HasSuffix(l, fmt.Sprintf("%s:%d timeout", PeerIP, fd)) }
			lines := waitSyslog(t, "innd", cursor, "innd's timeout line for the stalled peer", 10*time.Second,
				func(lines []string) bool { return slices.ContainsFunc(lines, timeout) })
			if !slices.ContainsFunc(lines, timeout) {
				t.Errorf("innd logged no %s:%d timeout:\n%s", PeerIP, fd, strings.Join(lines, "\n"))
			}
		})
	}
	return gone != 0
}

// TestFeedTLSPeerClosesMidArticle: a TLS peer that closes in the middle of the body of a
// TAKETHIS (with close_notify) or of an IHAVE (TCP close without it), after the header and
// two body lines, leaves no partial article: both are wanted again, absent for nnrpd, and
// stored whole when sent again.
func TestFeedTLSPeerClosesMidArticle(t *testing.T) {
	s := NewSite(t, SiteOptions{FeedTLS: &FeedTLSOptions{}})
	body := []string{"first line", "second line", "third line", "last line"}
	ids := []string{msgID(t), msgID(t)}
	arts := []string{wire(newArticle(ids[0], "e2e.test", "cut takethis", body...)),
		wire(newArticle(ids[1], "e2e.test", "cut ihave", body...))}

	p := s.TLSPeer(t)
	expect(t, p, 203, "MODE STREAM")
	send(t, p, "TAKETHIS "+ids[0]+"\r\n"+cutInBody(t, arts[0]))
	p.Close()

	q := s.TLSPeer(t)
	expect(t, q, 335, "IHAVE %s", ids[1])
	send(t, q, cutInBody(t, arts[1]))
	_ = q.Conn.(*tls.Conn).NetConn().Close()

	f := s.TLSPeer(t)
	expect(t, f, 203, "MODE STREAM")
	for i, id := range ids {
		waitFor(t, 10*time.Second, "innd to want "+id+" again", func() bool {
			code, _ := f.Cmd("CHECK %s", id)
			return code == 238
		})
		expect(t, s.Reader(t), 430, "STAT %s", id)
		send(t, f, "TAKETHIS "+id+"\r\n"+arts[i])
		status(t, f, 239, "TAKETHIS "+id+" after the cut transfer")
	}
	expect(t, f, 205, "QUIT")
	r := s.Reader(t)
	for _, id := range ids {
		expect(t, r, 222, "BODY %s", id)
		if got := r.ReadDotLines(); !slices.Equal(got, body) {
			t.Errorf("BODY %s: %q, want %q", id, got, body)
		}
	}
}

// cutInBody returns the start of the wire form of an article up to the end of its second
// body line: past the header and the blank line that ends it (innd's CSgetbody), before
// the terminating dot.
func cutInBody(tb testing.TB, art string) string {
	tb.Helper()
	i := strings.Index(art, "\r\n\r\n")
	if i < 0 {
		tb.Fatalf("no header/body separator in %q", art)
	}
	i += 4
	for range 2 {
		n := strings.Index(art[i:], "\r\n")
		if n < 0 {
			tb.Fatalf("fewer than two body lines in %q", art)
		}
		i += n + 2
	}
	return art[:i]
}

// TestFeedTLSMaxConnections: with max-connections 1 in incoming.conf, a second TLS connection
// of the peer gets a 400 over TLS and is closed; the first one goes on.
func TestFeedTLSMaxConnections(t *testing.T) {
	s := NewSite(t, SiteOptions{
		FeedTLS:  &FeedTLSOptions{},
		Incoming: "peer e2e {\n    hostname: \"" + PeerIP + "\"\n    streaming: true\n    max-connections: 1\n}\n",
	})
	first := s.TLSPeer(t)
	tc, err := dialFeedTLS(s.FeedTLS.Addr, PeerIP, s.FeedTLS.ClientConfig(), 10*time.Second)
	if err != nil {
		t.Fatalf("second TLS connection: handshake failed: %v", err)
	}
	second := client.New(t, tc)
	code, line, err := second.ReadStatus()
	if err != nil || code != 400 {
		t.Errorf("second TLS connection over max-connections: %q, %v; want 400 over TLS", line, err)
	}
	if _, closed := readUntilClosed(tc, 10*time.Second); !closed {
		t.Errorf("second TLS connection still open after the 400")
	}
	expect(t, first, 203, "MODE STREAM")
	expect(t, first, 205, "QUIT")
}

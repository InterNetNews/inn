package e2e

// Syslog access of the feed TLS tests. Each read is bounded in time and output, and a syslog
// that cannot be read skips the check, or fails it with INN_E2E_REQUIRE_SYSLOG=1, wherever
// the tests read it: the cursor at the start and every later read.

import (
	"bytes"
	"context"
	"fmt"
	"os"
	"os/exec"
	"strconv"
	"strings"
	"testing"
	"time"
)

// EnvRequireSyslog names the environment variable that makes the syslog checks of the feed
// TLS tests fail, not skip, when the syslog cannot be read: "1".
const EnvRequireSyslog = "INN_E2E_REQUIRE_SYSLOG"

// journalTimeout bounds each journalctl run, syslogMaxOutput what one read returns.
const (
	journalTimeout  = 10 * time.Second
	syslogMaxOutput = 4 << 20
)

// syslogCursor is where the syslog stood when a test started (journal cursor, or the size
// of the INN_E2E_SYSLOG file), or why it could not be read.
type syslogCursor struct {
	at  string
	err error
}

// tryJournalCursor returns the current position of the syslog.
func tryJournalCursor() syslogCursor {
	if f := os.Getenv(EnvSyslog); f != "" {
		size, err := syslogFileSize(f)
		return syslogCursor{strconv.FormatInt(size, 10), err}
	}
	out, err := journal("-q", "-n", "0", "--show-cursor")
	if err != nil {
		return syslogCursor{err: err}
	}
	at, ok := strings.CutPrefix(strings.TrimSpace(string(out)), "-- cursor: ")
	if !ok {
		return syslogCursor{err: fmt.Errorf("journalctl --show-cursor: %q", out)}
	}
	return syslogCursor{at: at}
}

// cappedOutput keeps the first max bytes written to it and counts the others. The buffer is a
// named field, so that cappedOutput has no ReadFrom through which io.Copy in os/exec could
// bypass the cap.
type cappedOutput struct {
	buf          bytes.Buffer
	max, dropped int
}

func (b *cappedOutput) Write(p []byte) (int, error) {
	keep := min(len(p), max(b.max-b.buf.Len(), 0))
	b.buf.Write(p[:keep])
	b.dropped += len(p) - keep
	return len(p), nil
}

// Bytes returns the bytes kept.
func (b *cappedOutput) Bytes() []byte { return b.buf.Bytes() }

// journal runs journalctl with args and returns its output; it fails when journalctl fails,
// runs longer than journalTimeout or writes more than syslogMaxOutput bytes.
func journal(args ...string) ([]byte, error) {
	jc, err := exec.LookPath("journalctl")
	if err != nil {
		return nil, err
	}
	ctx, cancel := context.WithTimeout(context.Background(), journalTimeout)
	defer cancel()
	cmd := exec.CommandContext(ctx, jc, args...)
	out, stderr := &cappedOutput{max: syslogMaxOutput}, &cappedOutput{max: 4 << 10}
	cmd.Stdout, cmd.Stderr, cmd.WaitDelay = out, stderr, time.Second
	err = cmd.Run()
	name := "journalctl " + strings.Join(args, " ")
	switch {
	case ctx.Err() != nil:
		return nil, fmt.Errorf("%s: no end within %v", name, journalTimeout)
	case err != nil:
		return nil, fmt.Errorf("%s: %v: %s", name, err, bytes.TrimSpace(stderr.Bytes()))
	case out.dropped > 0:
		return nil, fmt.Errorf("%s: more than %d bytes", name, syslogMaxOutput)
	}
	return out.Bytes(), nil
}

// readSyslog returns the messages logged under ident after c.
func readSyslog(ident string, c syslogCursor) ([]string, error) {
	if c.err != nil {
		return nil, c.err
	}
	if f := os.Getenv(EnvSyslog); f != "" {
		offset, err := strconv.ParseInt(c.at, 10, 64)
		if err != nil {
			return nil, fmt.Errorf("cursor %q is not an offset of %s", c.at, f)
		}
		if size, err := syslogFileSize(f); err != nil {
			return nil, err
		} else if size-offset > syslogMaxOutput || size < offset && size > syslogMaxOutput {
			return nil, fmt.Errorf("%s: more than %d bytes since the test started", f, syslogMaxOutput)
		}
		lines, err := readSyslogFile(f, offset)
		var out []string
		for _, l := range lines {
			if l.ident == ident {
				out = append(out, l.msg)
			}
		}
		return out, err
	}
	out, err := journal("-q", "--no-pager", "-o", "cat", "--after-cursor", c.at, "-t", ident)
	if err != nil || len(out) == 0 {
		return nil, err
	}
	return strings.Split(strings.TrimRight(string(out), "\n"), "\n"), nil
}

// needSyslog skips t, or fails it with INN_E2E_REQUIRE_SYSLOG=1, naming what is not checked
// and why, when the syslog could not be read at c.
func needSyslog(t *testing.T, c syslogCursor, what string) {
	t.Helper()
	if c.err != nil {
		syslogUnreadable(t, what, c.err)
	}
}

func syslogUnreadable(t *testing.T, what string, err error) {
	t.Helper()
	msg := fmt.Sprintf("Not checked: %s: syslog not readable (%v); journalctl needs the user "+
		"in the systemd-journal or adm group, or set %s to the syslog file", what, err, EnvSyslog)
	if os.Getenv(EnvRequireSyslog) == "1" {
		t.Fatalf("%s; %s=1", msg, EnvRequireSyslog)
	}
	t.Skip(msg)
}

// waitSyslog reads the messages logged under ident after c every 200ms until done accepts
// them or limit passes, and returns the last ones read. A syslog that cannot be read skips
// t, or fails it (needSyslog).
func waitSyslog(t *testing.T, ident string, c syslogCursor, what string, limit time.Duration,
	done func([]string) bool) []string {
	t.Helper()
	needSyslog(t, c, what)
	end := time.Now().Add(limit)
	for {
		lines, err := readSyslog(ident, c)
		if err != nil {
			syslogUnreadable(t, what, err)
		}
		if done(lines) || time.Now().After(end) {
			return lines
		}
		time.Sleep(200 * time.Millisecond)
	}
}

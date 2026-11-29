# Continuous Integration

The files in this directory are used for continuous integration testing.
`ci/install` installs the prerequisite packages (run as root on a Debian
derivative), and `ci/test` runs the tests.

The Fil-C job uses the x86-64 Linux `/opt/fil` distribution, including its
OpenSSL, zlib, Kerberos, PAM, and libxcrypt libraries. The job runs
`make test` with author tests enabled and SQLite disabled. The xmalloc
tests inject allocation failures so Fil-C exercises INN's default and
custom error handlers for all eight wrappers.

Fil-C checks memory accesses as the compiled code runs. The TAP harness
redirects test programs' standard error, so the job also collects Fil-C's
reports in `/var/filc/panics`. Any report produced during the suite is
printed to the job log and fails the check, including a panic in a child
whose exit status the test overlooked.

Tests are run automatically via GitHub Actions workflows using these
scripts and the configuration in the `.github/workflows` directory.

The GCC coverage job runs alongside the optimized build. It compiles at
`-O0` and runs the full suite with shared libraries, Perl, and Python
enabled. The Actions run summary covers authprogs, backends, contrib,
control, expire, frontends, history, innd, innfeed, lib, nnrpd, and
storage. Expand a component to see line, function, and branch coverage
by file. Select a filename to open the tested source on GitHub. For line
execution counts and individual branch outcomes, download and extract the
`gcc-coverage` artifact, then open the component's HTML report (for example,
`history.html`).

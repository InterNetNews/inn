# Continuous Integration

The files in this directory are used for continuous integration testing.
`ci/install` installs the prerequisite packages (run as root on a Debian
derivative), and `ci/test` runs the Linux build and test configurations.
The GCC jobs run the same suite natively on `ubuntu-latest` (x86-64)
and `ubuntu-24.04-arm` (arm64).

The portability jobs run the suite with SQLite enabled. FreeBSD and NetBSD
also test Cancel-Lock. All three BSDs and macOS exercise the Berkeley DB
overview backend and build with Cyrus SASL. The BSDs install DBD::SQLite
for the history and overview utility tests and Test::Pod for documentation
checks. NetBSD also checks the minimum supported Perl version. FreeBSD builds
with embedded Perl and Python, NetBSD with embedded Perl, and illumos
(OmniOS) with embedded Python.

To reproduce a portability job, run `ci/portable` from the repository root
on the target OS. It installs that job's packages and runs
`ci/test --portable` with its configure options.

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

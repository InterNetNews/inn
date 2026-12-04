# Continuous Integration

The files in this directory are used for continuous integration testing.
`ci/install` installs the prerequisite packages (run as root on a Debian
derivative), and `ci/test` runs the tests.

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

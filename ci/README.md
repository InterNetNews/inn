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

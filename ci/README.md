# Continuous Integration

The files in this directory are used for continuous integration testing.
`ci/install` installs the prerequisite packages (run as root on a Debian
derivative), and `ci/test` runs the Linux build and test configurations.
The GCC jobs run the same suite natively on `ubuntu-latest` (x86-64)
and `ubuntu-26.04-arm` (arm64). The static builds use `-std=c99` to
exercise the minimum supported C standard. The shared builds enable
libevent and OpenSSL to exercise implicit TLS for feeds.

All CI builds of INN treat C compiler warnings as errors. By default,
`make warnings` uses the full set of flags selected by `configure`. On
macOS, `configure` excludes SDK deprecation warnings. Partial builds set
`inn_warnings=yes` to use the same flags without building every program.
The warning flags apply to INN and test objects only.

Only the sanitizer and coverage builds set `WARNINGS=-Werror` to keep
their own optimization levels. This replaces the full set of flags,
which also includes `-O3` and `-DDEBUG=1`.

CI runs the test suite through `ci/check-tap`, except in the snapshot
builds. It enables verbose test output and fails if a result puts a skip
or todo directive after its description. `runtests` recognizes a directive
only directly after the test number, so it counts a result such as
`ok 3 - name # skip reason` as a pass.

On pull requests, the formatting job runs clang-format, Black, perltidy,
and shfmt on the changed files each tool handles. It checks whole files
and prints a diff if formatting is needed. To apply the same fixes locally,
run `python3 ci/reformat.py "$(git merge-base origin/main HEAD)"` from the
repository root with the relevant formatters installed.

Add `--lint` to run codespell, Perl::Critic, perltidy's warning checks,
ShellCheck for shell scripts, and actionlint for workflow files. CI checks
shell warnings and errors, including in workflow steps. It installs the
Perl::Critic policies referenced by `.perlcriticrc` and a perltidy version
that supports the project's warning options.

The Alpine Linux job runs the portability suite against musl in an
Alpine 3.25 container. It builds with Berkeley DB, OpenSSL, SQLite, zlib,
embedded Perl and Python, automatic keyword generation and tagged-hash
history. It tests Cyrus SASL and MIT Kerberos and builds `ckpasswd` with
PAM and DBM support. The job installs MIME::Parser for the `controlchan`
tests, tzdata for the date conversion tests and procps-ng for the reader
process title test.

The portability jobs run the suite with SQLite enabled. FreeBSD and NetBSD
also test Cancel-Lock. All three BSDs, macOS and illumos (OmniOS) exercise
the Berkeley DB overview backend and build with Cyrus SASL. The BSDs
install DBD::SQLite for the history and overview utility tests,
MIME::Parser for the `controlchan` tests and Test::Pod for documentation
checks. OpenBSD uses the base system's LibreSSL for nnrpd and
`/usr/bin/openssl` for the TLS test. NetBSD also checks the minimum
supported Perl version. All portability jobs build with embedded Perl
and Python.

To reproduce a portability job, run `ci/portable` from the repository root
on the target OS (as root in a fresh container for Alpine). It installs
that job's packages and runs `ci/test --portable` with its configure
options. From an unpacked release tarball, use `ci/test --release` with
the same options to skip `./autogen`. Both modes run the author tests
and treat compiler warnings as errors.

Add the `CI: extended` label to a pull request to run the full matrix
of extended tests once. This also works for pull requests from forks.
As in the regular builds, GitHub supplies the merge commit to test.
GitHub does not start a run for a pull request with merge conflicts.
Later pushes run only the regular checks. After resolving conflicts
or pushing a new revision, remove and reapply the label to run the
extended tests.

To add the label from the command line, set `PR_NUMBER` to the pull
request number and run the following command.

    gh pr edit "${PR_NUMBER:?}" -R InterNetNews/inn --add-label 'CI: extended'

To test a branch or tag, use **Actions → extended → Run workflow**.
Choose one target or leave `all` selected to run the full matrix.

    gh workflow run extended.yaml --ref main -f target=freebsd-ppc64le

The run summary records the commit tested.

The workflow downloads a source archive and runs `make release` in
a disposable container. Only the release tarball comes back to the
runner. Each target unpacks it inside its container or VM. The
`ci/extended` script sets up the platform and runs `ci/test --release`.
Debian and Ubuntu containers use `ci/install --release` to install
dependencies. Each target reports its own result, so a failure on one
platform leaves the others running.

The `debian-i386` target runs two Debian 12 containers. One uses the
default 32-bit file offsets and the other uses `--enable-largefiles` for
64-bit offsets. Debian's i386 Perl uses 64-bit offsets, so only the
large-file build embeds Perl. Both jobs run the Perl scripts and test
embedded Python.

Ubuntu 22.04 and 24.04, AlmaLinux 8, 9 and 10, and Fedora Rawhide
run in x86-64 containers. Select `fedora-rawhide` to test with Fedora's
development toolchain. DragonFly BSD and Oracle Solaris run in x86-64
VMs. QEMU runs Debian on little-endian PowerPC, FreeBSD on both
big-endian (`powerpc64`) and little-endian (`ppc64le`) PowerPC, and
NetBSD 11.1 on SPARC64.

The Linux jobs test SASL, Kerberos and the SQLite utilities. They use
Berkeley DB and also test the ovdb overview method. The AlmaLinux jobs
enable EPEL for MIME::Parser and Test::MinimumVersion to run the control
message and minimum Perl version tests. AlmaLinux 10 dropped Berkeley DB,
so its job also installs it from EPEL.
DragonFly BSD, NetBSD and Solaris build with embedded Perl and Python.
DragonFly BSD uses packaged OpenSSL for both nnrpd and the TLS test
client because its base LibreSSL libraries are private.
The NetBSD job uses the 2026Q3 binary packages for NetBSD 11, which
include DBD::SQLite on SPARC64. FreeBSD 15 has no official ports
packages for either PowerPC architecture. Each FreeBSD job builds Perl
from source on a cache miss and caches only the installed Perl tree.
Run `freebsd-powerpc64` and `freebsd-ppc64le` on `main` to populate
caches that pull requests can reuse. A cache created by a pull request
is available only to that pull request.

The native x86-64 Linux Clang job runs the test suite with AddressSanitizer,
LeakSanitizer, and UndefinedBehaviorSanitizer.  It enables the optional
libraries installed by `ci/install`, along with embedded Perl and Python, to
cover as much of the native build as practical.  It also compiles automatic
keyword generation and tagged-hash history support.  It collects reports from
child processes even when a test redirects their standard error or overlooks
their exit status.  Any sanitizer report fails the job.  Leak detection starts
after configure so allocations in Autoconf probes do not change feature
detection.  The replacement setenv test is the only leak suppression because
putenv can retain its argument.  Author testing is enabled.  The xmalloc
retry tests inject one allocation failure instead of limiting the address
space, so they remain compatible with sanitizer shadow mappings.

The x86-64 Linux MemorySanitizer job builds INN, SQLite, zlib, Berkeley DB,
libcanlock, OpenSSL, Cyrus SASL, MIT Kerberos, and libxcrypt with origin
tracking and uses Ubuntu's system libc.  It links static archives into INN to
exercise compressed SQLite, ovdb overview, Cancel-Lock, TLS, SASL and
Kerberos authentication failures, and password hashing.  Berkeley DB is
built with `--enable-umrw` so it initializes unused record fields and lock
request timeouts that its instrumented code reads.  Each library has a
separate cache keyed by its pinned source and build recipe, Clang and glibc
versions, target architecture, and compiler flags.  A cache key also includes
the recipe fingerprints of libraries consumed by that build; the Cyrus SASL
key includes Berkeley DB.  On a cache hit the job restores the library and
headers.  A recipe change rebuilds that dependency and its consumers.  Other
optional libraries are disabled.

This configuration uses PIE and disables fortification so calls such as
gethostname reach the corresponding MemorySanitizer interceptors.  It builds
INN's strlcpy and strlcat replacements with instrumentation.  The linker
wrappers in `ci/msan/services.c` describe the fields glibc fills in for
getservent, getservbyname and getservbyport.  All enabled tests run, and a
report from any test process fails the job.  The log groups repeated
summaries and the artifact retains the full reports.

The Fil-C job builds on x86-64 Linux with Berkeley DB, Cyrus SASL, embedded
Perl and Python, SQLite, OpenSSL, zlib, Kerberos, PAM, libxcrypt, and keyword
generation. Each job resolves the current Filnix HEAD once, logs and validates
its 40-character revision, and uses that exact revision for every flake
evaluation. This makes one job reproducible while allowing later jobs to pick
up a newer Filnix revision. On x86-64 Linux,
`nix develop ./ci/fil-c --no-write-lock-file` opens the current build
environment.

CI uses both Filnix public binary caches and caches the Berkeley DB and Cyrus
SASL builds in GitHub Actions. The cache key is derived from their Nix
derivations, so it changes whenever either build changes rather than whenever
the Filnix revision changes. Before restoring that cache, the job requires the
resolved Fil-C toolchain to be available from the public binary caches. It
disables local builds for this check, so an expired toolchain fails promptly
instead of consuming the job timeout by compiling Fil-C.

The job runs `make test` with author tests enabled. It installs Ubuntu's
MIT Kerberos KDC tools so that the Kerberos tests run `auth_krb5` against
a real KDC. The xmalloc tests inject allocation failures so Fil-C
exercises INN's default and custom error handlers for all eight wrappers.
The TAP harness redirects test programs' standard error, so the job also
collects Fil-C's reports in `/var/filc/panics`. Any report produced during
the suite is printed to the job log and fails the check, including a panic
in a child whose exit status the test overlooked.

The `nnrpd/auth-program` test connects to nnrpd over loopback. It checks
accepted and rejected credentials for each configured authentication
backend and verifies the live process title on Linux and on systems with a
native setproctitle, such as the BSDs. The SASL cases use a temporary
password database and need `saslpasswd2` and the PLAIN and sasldb plugins.

Tests are run automatically via GitHub Actions workflows using these
scripts and the configuration in the `.github/workflows` directory.

The `codeql` workflow runs GitHub's CodeQL static analysis on pushes to
`main`, on pull requests, and once a week so that new queries are applied
to unchanged code. It analyzes the C sources, the Python scripts, and the
workflows with the `security-extended` query suite. CodeQL does not support
Perl or shell. The C analysis traces a GCC build with keyword generation,
embedded Perl and Python, Berkeley DB, Cancel-Lock, Kerberos, OpenSSL, Cyrus
SASL, SQLite, and zlib enabled, and also builds the optional frontends and
contrib. The test suite is not built or analyzed. Alerts for a branch are
listed in the repository's Security tab for people with write access. An
alert introduced by a pull request is also reported on that pull request.

The GCC coverage job runs alongside the optimized build. It compiles at
`-O0` and runs the full suite with shared libraries, Perl, and Python
enabled. The Actions run summary covers authprogs, backends, contrib,
control, expire, frontends, history, innd, innfeed, lib, nnrpd, and
storage. Expand a component to see line, function, and branch coverage
by file. Select a filename to open the tested source on GitHub. For line
execution counts and individual branch outcomes, download and extract the
`gcc-coverage` artifact, then open the component's HTML report (for example,
`history.html`).

The out-of-tree Linux jobs exercise GNU make and bmake. Each builds one
executable from a clean tree, removes generated headers, and runs the full
suite. They check that changing an included header rebuilds the associated
objects, stage an installation, and create a release archive. FreeBSD,
NetBSD, and OpenBSD run the suite with their native make.

## Releasing INN

Run `release.yaml` manually on `main`. The branch input selects the
source. For a maintenance release use its series branch, for instance
`2.7` for `2.7.5rc1` or `2.7.5`. A major candidate such as `2.8.0rc1`
can use `main` until the `2.8` branch exists. Make the final `2.8.0` on
`2.8`. See “Making a Release” in HACKING for the preparatory changes.

Set `sha` to the full reviewed commit ID at the tip of that branch. This
example rehearses a candidate without creating a tag or GitHub release.

    gh workflow run release.yaml -R InterNetNews/inn --ref main \
        -f branch=2.7 -f version=2.7.5rc1 -f commit="$sha"

A rehearsal allows the usual `prerelease` label and reports outstanding
documentation edits. To release, prepare and commit the changes, check
the new SHA and run the command with `-f validate_only=false`. The
nightly workflow skips a branch carrying a release label until the
maintainer restores `prerelease`, even on forced builds.

The workflow fetches the named branch and checks its tip against the
reviewed commit before the build. The build runs in a disposable container
with only the checkout as input. The workflow checks the archive against
the committed MANIFEST and compares each shipped tracked file with its
Git blob. The push build of the same commit runs `make check-manifest`.
A rehearsal may replace the prerelease label in `Makefile.global.in`.
Generated files still depend on the build.

The package job stores the release inputs and tarball digest in
`release.json` alongside the archive. The job summary records the inputs,
digest and artifact ID. A separate container tests the archive without
regenerating the build system and stages an install. The Ubuntu 22.04
and AlmaLinux 8 jobs in `test-archive.yaml` test the same artifact. Each
consumer checks the SHA-256 of the tarball. Staging waits for all these
jobs to pass. The extended workflow uses the same platform tests with
its own distribution.

### One-time setup

In InterNetNews/inn, configure the `release-stage` and `release-publish`
environments with required maintainer reviewers and allow deployments
only from the `main` branch. Set the Actions variable `INN_RELEASE_KEYS`
in both environments to the ASCII-armored **public** keys authorized
for release signing, exported after verifying the primary fingerprints.

    gpg --armor --export "$fingerprint"

Only the jobs using those environments have write access. They check
for a recorded approval and verify signatures with an isolated keyring.
An unconfigured environment cannot publish a release.

### Signing and approval

Use a trusted checkout of the workflow revision on the maintainer's
machine. Install Python 3, Git, GnuPG and a current GitHub CLI, and
authenticate `gh` and Git over HTTPS with push access to InterNetNews/inn.
Register the OpenPGP key on GitHub. Configure Git and GnuPG to sign with
approved keys. The GitHub CLI must be able to read the
`INN_RELEASE_KEYS` variable in both release environments. Fetch the
source commit locally. Set `run` to the numeric run ID from the Actions
URL.

1. Wait for the `release-stage` approval request and a successful push
   build on the source branch. Check the commit, tests and digest. Run
   `ci/release_sign.py tag "$run"`. The helper requires exactly one
   `distribution` artifact. It reads the metadata and tarball from that
   artifact and repeats the comparison with the local Git objects.
   Confirm the version to sign the tag including the archive digest. The
   helper verifies the signature against both environments' approved keys
   before pushing the tag to InterNetNews/inn. This makes the tag public.
   Keep the archive in `inn-release-<run>/` until the release is complete.
   Check the tag on GitHub before approving staging. Each job verifies
   the signature with GnuPG using its approved keys.
2. Edit the draft notes and review the assets. For a final, while the
   workflow awaits `release-publish`, run
   `ci/release_sign.py archive "$run"`. It checks the draft against the
   signed digest and local Git objects, then verifies the detached
   signature against the publication keys before uploading it.
   Candidates need only the signed tag.
3. Approve publication. The job checks the tag and downloads the assets
   again before and after publication. Only a newer final becomes latest.

### Recovery

Rerun only failed jobs. A full rerun can produce a different archive.
If the signer finds multiple distribution artifacts before tagging,
start a new workflow run. If the signing key was rejected, confirm that
the tag is absent upstream before removing the local tag and signing
again with an approved key. A failed push can reuse the existing local
signature.

After an interrupted upload, inspect the draft assets. If an upload left
an incomplete asset (for example, one in the `starter` state), remove
only that incomplete asset from the draft. Retry the failed staging job
for a missing tarball or checksum, or rerun `ci/release_sign.py archive`
for a missing final signature while publication awaits approval. The
workflow preserves existing uploads and edited notes. Investigate any
conflicting uploaded file before proceeding.

If the run expires after tagging, finish manually with the saved archive
after verifying its digest against the signed tag. Rebuilding can change
timestamps and the checksum. Never move a published release tag.

Run `python3 -B ci/release_test.py` to test the release checks and retry
handling offline.

# Contributing to INN

The [maintainer guide](doc/pod/hacking.pod) covers INN's coding conventions,
portability requirements, and test suite. Commands below use GNU make.
On the BSDs, invoke it as `gmake`, including for bootstrap.

## Before you report or submit

- The person submitting the work reviews the final text and diff,
  verifies the claims, and takes responsibility for the submission.
- Before opening an issue or pull request, check the relevant
  documentation, open and closed issues and pull requests, recent commits
  on the target branch, and `doc/pod/news.pod`. If an existing discussion
  covers the problem, add any new evidence there. Follow
  [SECURITY.md](SECURITY.md) for suspected vulnerabilities.
- Describe what happens and who is affected. For behavior you observed,
  give the revision, relevant configuration, command, and result. For a
  conclusion based on reading the code, point to the relevant lines at
  the revision you reviewed.
- Label hardening suggestions as such and explain what they would
  protect against. A review that finds no defect is a valid result.
- Discuss changes to interfaces, on-disk formats, or operator workflows
  with the maintainers before substantial implementation work if the
  project has yet to agree on a direction.

## Commits and pull requests

- Use `area: Imperative summary` for commit subjects. Follow the area's
  spelling in Git history, capitalize the verb, and omit the final period.
  Aim for 50 characters including the prefix, as in
  `build: Compile each libtool object once`. Use up to 72 characters
  when the extra words make the change more precise.
- Separate the subject and body with a blank line. Wrap body text at 72
  columns. Explain the reason for the change and any behavior a reviewer
  needs to understand. For multiple paragraphs, use `git commit -F <file>`
  or a separate `-m` for each paragraph. Read the result with
  `git log -1 --format=%B` to catch literal `\n` escapes.
- Keep each commit focused on one independently reviewable change. Each
  commit in a series should build on its own. Squash fixups into the
  commit they correct. For a single-commit PR, use the commit subject
  as the title.
- Write commits, PRs, comments, and documentation in the project's voice.
  Omit agent names, AI co-author trailers, generated-by footers, badges,
  and promotional links. Preserve human authorship and acknowledgments.
- Describe the observed problem, the fix, and the validation in the PR.
  For intermittent failures, include the evidence that distinguishes a
  fix from a passing rerun.
- Rebase PRs targeting `main` onto the current upstream `main` before
  review. Update the PR description when the behavior or test results change.
- Report suspected vulnerabilities privately as described in
  [SECURITY.md](SECURITY.md). Keep undisclosed vulnerabilities and private
  advisory IDs out of public issues, PRs, and commit messages.

## Formatting and portability

- Format edited C sources and headers with clang-format 21.1.0 or newer
  and the root [.clang-format](.clang-format). For example, run
  `clang-format --style=file -i lib/innconf.c` after editing that file.
  Keep unrelated formatting changes out of the patch.
- Use perltidy with the root `.perltidyrc` for Perl, Black with
  `--line-length 79` for Python, and `shfmt -s -ln=posix -i 4 -bn` for
  POSIX shell. The top-level `make reformat` target runs across the tree.
  For a focused patch, apply its options only to the files you edit and
  respect its exclusions for generated sources. Use `make code-check` for
  the repository's linters. Both targets skip missing tools, so check which
  ones actually ran.
- Use the existing portability wrappers in `include/portable` and
  configure checks for platform differences. Keep shared make rules and
  shell commands usable with BSD and GNU tools.
- Edit the source of generated files. Autoconf changes belong in
  `configure.ac` or `m4/`, and shared make settings in `Makefile.global.in`.
  After editing a configure-substituted template such as `Makefile.global.in`,
  run `./config.status` in the configured tree before rebuilding. Otherwise
  make can silently use the old settings.
  For a man page, check its make rule. The POD may live in `doc/pod/` or
  in the script it documents.
- Edit release notes in `doc/pod/news.pod`, which generates `NEWS`.
  Put actions operators must take before upgrading in the relevant
  `Upgrading from` section. Consider a `Changes in` entry for a new feature,
  a changed default, or a significant user-visible fix. Rewrap edited POD
  prose to match the surrounding paragraphs.

## Distribution files

- [MANIFEST](MANIFEST) is the packing list for releases and snapshots.
  When adding, renaming, or removing a shipped file, update its entry in
  the same patch. Include test sources and fixtures. Keep paths sorted,
  give each a short description, and mark new directories with `(Directory)`.
- For a checkout-only file or a build product that should stay out of the
  tarball, add an exclusion to [support/mkmanifest](support/mkmanifest) if
  needed. The scanner walks the filesystem and does not read `.gitignore`.
- In a clean, configured tree, run `make warnings` and `make -C tests build`
  before `make check-manifest` so the scanner sees generated test files too.
  In the diff, `-` means a listed path is missing and `+` means an unexpected
  path exists. Check for local notes, logs, or editor swap files before
  changing the packing list.

## Build and test

- For a fresh Git checkout, run `./autogen`, `./configure`, and
  `make bootstrap`. See [BOOTSTRAP](BOOTSTRAP) for prerequisites.
- After building the tests, run one from the repository root with
  `(cd tests && ./runtests -o innd/chan)`. Some tests locate their data
  relative to the working directory. Set `AUTHOR_TESTING=1` to run
  `lib/xmalloc` as CI does.
- Register a new compiled test in the same five files as `innd/chan`.
  1. List the `tests/innd/chan-t.c` source in `MANIFEST`.
  2. Register `innd/chan` in `tests/TESTS` without the `.t` suffix.
  3. In `tests/Makefile`, add `innd/chan.t` to `TESTS`, give it a build
     rule, add `innd/chan-t.c` to `SOURCES`, and regenerate the dependency
     block with `make depend`.
  4. Ignore the built `/tests/innd/chan.t` in `.gitignore`.
  5. Exclude `tests/innd/chan.t` in `support/mkmanifest`.
- Register hand-written test scripts in [tests/TESTS](tests/TESTS) with
  the same relative naming convention. Commit each `.t` script with its
  executable bit set so `runtests` can run it. Keep the scripts out of the
  Makefile's `TESTS` and `EXTRA` lists because `make clean` deletes those
  entries. Add any helpers that need building to `EXTRA`.
- For a generated shell or Perl test, list the `.t.in` source in `MANIFEST`.
  Add a rule for the generated `.t` in `tests/Makefile`, list the target in
  `EXTRA`, and exclude it in both `.gitignore` and `support/mkmanifest`.
- Reproduce a bug before changing the code when practical, and exercise the
  affected test or command after the fix. For a new regression test, also
  check that it fails for the intended reason on the parent of the fix.
  Make that failure deterministic wherever the affected feature is enabled.
  For example, force a buffer to move when testing relocation. Give tests
  that wait on a socket or child process a timeout that fails the test.
- Check nearby callers and parallel code paths for the same bug.
- When changing exit status or error handling, trace what the caller retries.
  A caller that retries a whole batch can repeat side effects such as sending
  mail for articles already processed.
- If a test compiles its own copy of a production source, check that
  `ci/coverage` searches the test object's directory for that component.
  Verify the coverage report counts the lines the test exercises.
- For build-rule changes, check both a clean parallel build and an
  incremental rebuild. When include dependencies change, regenerate the
  affected Makefile's dependency block with `make depend`. The scanner
  invokes `gcc -MM` by name, so `gcc` must be on `PATH`. On current `main`
  it stops at the first compiler error. Correct the error and rerun the
  target. Review the diff for optional headers omitted by your configuration.
- Run `make test` for the full suite. Linux [ci/test](ci/test) runs
  `make warnings` with `-Werror` in three builds. The first enables Perl
  and Python with available libraries, the second uses `--disable-shared`,
  and the third uses `--enable-keywords` with optional libraries disabled.
  Check both sides of affected `HAVE_*` conditionals. Run `./ci/test` in
  a disposable checkout because it reconfigures and cleans the tree.
- Exercise changes to scheduled or manual-only workflows separately. A
  `pull_request` event only runs workflows configured for that event.
- Before submitting, run `git diff --check` and inspect the patch,
  including staged changes. Report the platform, relevant configure options,
  tests actually run, and any skips or failures that affect the result.

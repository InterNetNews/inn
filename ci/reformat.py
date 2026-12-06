"""Apply the project's formatters to files changed since a Git commit."""

import argparse
import os
import re
import shutil
import subprocess
from collections import defaultdict
from fnmatch import fnmatchcase
from pathlib import Path

# Keep these options and exclusions in sync with the reformat Makefile target.
OPTIONS = {
    "black": ["--line-length", "79"],
    "clang-format": ["--style=file", "-i"],
    "perltidy": ["-pro=.perltidyrc"],
    "shfmt": ["-w", "-s", "-ln=posix", "-i", "4", "-bn"],
}
EXCLUDED = (
    "history/hismethods.*",
    "include/config.h",
    "include/inn/paths.h",
    "include/inn/portable-*",
    "include/inn/system.h",
    "include/inn/version.h",
    "innfeed/config_l.c",
    "innfeed/config_y.*",
    "storage/methods.*",
    "storage/ovmethods.*",
    "storage/ovsqlite/sql-init.*",
    "storage/ovsqlite/sql-main.*",
    "perl/INN/Config.pm",
    "perl/INN/Utils/Shlock.pm",
    "samples/nnrpd_access.pl",
    "samples/nnrpd_auth.pl",
    "scripts/innshellvars.pl",
    "control/pgpverify.in",
    "support/install-sh",
    "support/ltmain.sh",
    "tests/lib/xmalloc.t",
)


def formatter(name):
    path = Path(name)
    if any(fnmatchcase(name, pattern) for pattern in EXCLUDED):
        return None
    if name.endswith((".c", ".h")):
        return "clang-format"
    if name.endswith(".py") or name == "contrib/mm_ckpasswd":
        return "black"
    if name in ("support/mkmanifest", "tests/data/overview/munge-data"):
        return "perltidy"
    if name.endswith((".pl", ".pl.in", ".pm", ".pm.in")):
        return None if name.startswith("site/") else "perltidy"
    if name == "samples/innshellvars.local":
        return "shfmt"

    # Shell and Perl templates share the .in suffix. Several shell scripts
    # have no extension, and scripts/innshellvars.in starts with @SHELL@.
    shell_script_dir = name.startswith(
        ("ci/", "site/", "support/", "tests/tap/")
    )
    if shell_script_dir and name.endswith(
        (".sh", ".bash", ".mksh", ".bats", ".zsh")
    ):
        return "shfmt"
    if (
        name.endswith((".in", ".t"))
        or name == "autogen"
        or (shell_script_dir and "." not in path.name)
    ):
        with path.open("rb") as source:
            first = source.readline(256)
        if name.endswith(".in") and not name.startswith("site/"):
            if re.match(rb"^#!.*[/\s]perl(?:\s|$)", first):
                return "perltidy"
        if re.match(
            rb"^#!.*[/\s](?:@SHELL@|(?:ba|da|mk|z)?sh|bats)(?:\s|$)", first
        ):
            return "shfmt"
    return None


def shellcheck(name, tool):
    if name in ("support/config.guess", "support/config.sub") or any(
        fnmatchcase(name, pattern) for pattern in EXCLUDED
    ):
        return None
    with open(name, "rb") as script:
        first = script.readline(256)
    command = ("shellcheck", "--severity=warning")
    if re.match(
        rb"^#!\s*/\S*/(?:env\s+)?(?:sh|bash|dash|ksh|mksh|bats)(?:\s|$)", first
    ):
        return command
    if first.strip() == b"#! @SHELL@":
        # configure supplies the absolute interpreter path.
        return (*command, "--shell=sh", "--exclude=SC2239")
    if not first.startswith(b"#!") and (
        tool == "shfmt" or name.endswith(".sh")
    ):
        return (*command, "--shell=sh")
    return None


def checks(name, lint):
    tool = formatter(name)
    if tool:
        options = OPTIONS[tool]
        if lint and tool == "perltidy":
            # The same warnings as make code-check, in the formatting pass.
            options = options + [
                "-se",
                "-wlt=1",
                "-wma",
                "-wmauc=0",
                "-wmr",
                "-wnt",
                "-wuk",
                "-wvt=c p r u",
                "-wvxl=*_unused",
            ]
        yield (tool, *options)

    if not lint:
        return
    yield ("codespell", "--config=.codespellrc", "--")
    if tool == "perltidy":
        yield ("perlcritic", "--profile", ".perlcriticrc", "--quiet")
    if tool in ("shfmt", None):
        command = shellcheck(name, tool)
        if command:
            yield command
    if name.startswith(".github/workflows/") and name.endswith(
        (".yaml", ".yml")
    ):
        yield ("actionlint",)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", help="base commit to compare against HEAD")
    tools = parser.add_mutually_exclusive_group()
    tools.add_argument(
        "--missing-tools",
        action="store_true",
        help="list required tools missing from PATH",
    )
    tools.add_argument(
        "--list-tools",
        action="store_true",
        help="list the tools needed for the changed files",
    )
    parser.add_argument(
        "--lint",
        action="store_true",
        help="also check spelling, Perl policies, shell scripts and workflows",
    )
    args = parser.parse_args()

    changed = subprocess.check_output(
        [
            "git",
            "diff",
            "--name-only",
            "-z",
            "--no-renames",
            "--diff-filter=AMT",
            args.base,
            "HEAD",
            "--",
        ]
    )
    files = defaultdict(list)
    for name in os.fsdecode(changed).split("\0"):
        path = Path(name)
        if not name or path.is_symlink() or not path.is_file():
            continue
        for cmd in checks(name, args.lint):
            # codespell matches basename exclusions such as NEWS on bare
            # top-level paths, and */doc/man/* on paths starting with ./.
            if cmd[0] == "codespell" and "/" not in name:
                files[cmd].append(name)
            else:
                files[cmd].append("./" + name)

    if args.list_tools or args.missing_tools:
        required = sorted({cmd[0] for cmd in files})
        if args.missing_tools:
            required = [tool for tool in required if not shutil.which(tool)]
        print(" ".join(required))
        return
    # actionlint delegates embedded shell scripts to ShellCheck.
    os.environ.setdefault("SHELLCHECK_OPTS", "--severity=warning")
    for cmd, paths in files.items():
        subprocess.run([*cmd, *paths], check=True)


if __name__ == "__main__":
    main()

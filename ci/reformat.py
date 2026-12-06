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
    if path.is_symlink() or not path.is_file():
        return None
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", help="base commit to compare against HEAD")
    parser.add_argument(
        "--missing-tools",
        action="store_true",
        help="list required formatters missing from PATH",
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
        if name:
            tool = formatter(name)
            if tool:
                files[tool].append("./" + name)

    if args.missing_tools:
        print(" ".join(tool for tool in files if not shutil.which(tool)))
        return
    for tool, paths in files.items():
        subprocess.run([tool, *OPTIONS[tool], *paths], check=True)


if __name__ == "__main__":
    main()

"""Check Makefile dependencies in the configured and built CI tree."""

import difflib
import os
import subprocess
import sys
from pathlib import Path


def dependency_rules(path):
    """Compare prerequisite membership independently of GCC's line wrapping."""
    make_rules, marker, rules = path.read_text().partition(
        "# DO NOT DELETE THIS LINE -- make depend depends on it.\n"
    )
    if not marker:
        if "$(MAKEDEPEND)" in make_rules:
            raise ValueError(f"{path} is missing the dependency marker")
        return set()
    result = set()
    for line in rules.replace("\\\n", " ").splitlines():
        if line.strip():
            targets, prerequisites = line.split(":", 1)
            for target in targets.split():
                for path_name in prerequisites.split():
                    result.add((target, path_name))
    return result


def rule_lines(rules):
    return [f"{target}: {prereq}\n" for target, prereq in sorted(rules)]


def built_test_rules(test_dir):
    """Yield object/source pairs for tests built from a matching .c file."""
    for obj in test_dir.rglob("*.o"):
        if obj.with_suffix(".c").is_file():
            target = obj.relative_to(test_dir)
            yield str(target), str(target.with_suffix(".c"))


def main():
    make = os.environ.get("MAKE", "make")
    before = {p: dependency_rules(p) for p in Path(".").rglob("Makefile")}
    subprocess.run([make, "depend"], check=True)
    ok = True
    for path, old in sorted(before.items()):
        new = dependency_rules(path)
        if old != new:
            ok = False
            sys.stdout.writelines(
                difflib.unified_diff(
                    rule_lines(old), rule_lines(new), str(path), str(path), n=0
                )
            )
        if path == Path("tests/Makefile"):
            for _, source in sorted(set(built_test_rules(path.parent)) - new):
                print(f"{path}: add {source} to SOURCES and run make depend")
                ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

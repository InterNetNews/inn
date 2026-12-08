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
        return None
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


def built_objects(directory):
    for root, dirs, files in os.walk(directory):
        # Libtool keeps its private PIC objects below .libs.
        if ".libs" in dirs:
            dirs.remove(".libs")
        for name in files:
            if name.endswith((".o", ".lo")):
                yield Path(root, name)


def missing_object_rules(directory, rules):
    """Report built objects missing a generated dependency on their source."""
    targets = {target for target, prereq in rules if prereq.endswith(".c")}
    for obj in sorted(built_objects(directory)):
        target = str(obj.relative_to(directory))
        source = obj.with_suffix(".c")
        if source.is_file():
            name = str(source.relative_to(directory))
            if (target, name) not in rules:
                yield f"include {name} in make depend for {target}"
        elif target not in targets:
            yield f"add a dependency rule for {target} and run make depend"


def main():
    make = os.environ.get("MAKE", "make")
    before = {p: dependency_rules(p) for p in Path(".").rglob("Makefile")}
    subprocess.run([make, "depend"], check=True)
    ok = True
    for path, old in sorted(before.items()):
        if old is None:
            continue
        new = dependency_rules(path)
        if new is None:
            raise ValueError(f"{path} lost the dependency marker")
        if old != new:
            ok = False
            sys.stdout.writelines(
                difflib.unified_diff(
                    rule_lines(old), rule_lines(new), str(path), str(path), n=0
                )
            )
        for message in missing_object_rules(path.parent, new):
            print(f"{path}: {message}")
            ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

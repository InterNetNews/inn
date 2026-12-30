"""Check an INN release commit and the source distribution built from it."""

import datetime
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tarfile
from dataclasses import asdict, dataclass
from pathlib import Path

UPSTREAM = "InterNetNews/inn"
NUMBER = r"(?:0|[1-9][0-9]*)"
VERSION = rf"({NUMBER}\.{NUMBER})\.({NUMBER})(rc[1-9][0-9]*)?"


def require(condition, message):
    if not condition:
        sys.exit(message)


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def committed_files(repo, commit):
    """Read the blobs from Git without checking out the release branch."""
    git = ["git", "-C", repo]
    tree = subprocess.check_output(
        git + ["ls-tree", "--full-tree", "-rz", commit]
    )
    blobs = {}
    for entry in tree.rstrip(b"\0").split(b"\0"):
        info, name = entry.split(b"\t", 1)
        _, kind, oid = info.split()
        require(kind == b"blob", f"Unexpected Git object for {name!r}")
        blobs[os.fsdecode(name)] = oid

    # Read the blobs in one batch. Git archive can omit or rewrite
    # files according to export-ignore or export-subst attributes.
    contents = subprocess.check_output(
        git + ["cat-file", "--batch"], input=b"\n".join(blobs.values()) + b"\n"
    )
    stream = io.BytesIO(contents)
    files = {}
    for name, oid in blobs.items():
        actual, kind, size = stream.readline().split()
        require(actual == oid and kind == b"blob", f"Cannot read {name}")
        files[name] = stream.read(int(size))
        require(stream.read(1) == b"\n", f"Incomplete blob for {name}")
    return files


def versions(tags):
    """Compare final releases numerically, ignoring nightly and RC tags."""
    return {
        tuple(map(int, tag.split("."))): tag
        for tag in tags
        if re.fullmatch(VERSION, tag) and "rc" not in tag
    }


@dataclass(frozen=True)
class Release:
    branch: str
    version: str
    commit: str
    validate_only: bool

    def __post_init__(self):
        match = re.fullmatch(VERSION, self.version)
        require(match, "Expected X.Y.Z or X.Y.ZrcN")
        series, patch, rc = match.groups()
        require(
            self.branch == series
            or (self.branch == "main" and patch == "0" and rc),
            "Wrong branch for this version",
        )
        require(re.fullmatch("[0-9a-f]{40}", self.commit), "Invalid commit")
        require(type(self.validate_only) is bool, "Invalid validation mode")

    @property
    def base(self):
        return self.version.split("rc")[0]

    @property
    def rc(self):
        return self.version[len(self.base) :]

    @property
    def archive(self):
        return f"inn-{self.version}.tar.gz"

    @property
    def label(self):
        return f"{self.rc} version" if self.rc else ""

    def check_refs(self, repository):
        series = self.base.rsplit(".", 1)[0]
        lines = output(
            "git",
            "ls-remote",
            "--refs",
            f"https://github.com/{repository}.git",
            f"refs/heads/{self.branch}",
            f"refs/heads/{series}",
            "refs/tags/*",
        )
        refs = {}
        for line in lines.splitlines():
            oid, ref = line.split()
            refs[ref] = oid
        require(
            refs.get(f"refs/heads/{self.branch}") == self.commit,
            "The source branch no longer points at the requested commit",
        )
        if self.branch == "main":
            require(
                f"refs/heads/{series}" not in refs,
                f"Use the existing {series} branch",
            )
        tags = [ref[10:] for ref in refs if ref.startswith("refs/tags/")]
        require(self.base not in tags, f"{self.base} is already tagged")
        if self.rc:
            for tag in tags:
                if re.fullmatch(re.escape(self.base) + r"rc[0-9]+", tag):
                    require(
                        int(tag.split("rc")[1]) < int(self.rc[2:]),
                        f"Candidate must follow {tag}",
                    )
        finals = versions(tags)
        target = tuple(map(int, self.base.split(".")))
        earlier = [v for v in finals if v < target]
        return finals[max(earlier)] if earlier else ""

    def check_source(self, root):
        def read(name):
            return (root / name).read_text(encoding="utf-8")

        template = read("Makefile.global.in")
        require(
            re.findall(r"^VERSION[ \t]*=[ \t]*(.*)$", template, re.M)
            == [self.base],
            "VERSION does not match",
        )
        require(
            re.findall(
                r"^AC_INIT\(\[INN\], \[([^]]+)\]", read("configure.ac"), re.M
            )
            == [self.base],
            "AC_INIT does not match",
        )
        extras = re.findall(
            r"^VERSION_EXTRA[ \t]*=[ \t]*(.*)$", template, re.M
        )
        require(
            extras in ([self.label], ["prerelease"]), "Wrong VERSION_EXTRA"
        )
        news = read("doc/pod/news.pod")
        dates = re.findall(
            r"^=head1 Changes in " + re.escape(self.base) + r" \(([^)]+)\)$",
            news,
            re.M,
        )
        require(len(dates) == 1, "Missing or ambiguous NEWS section")
        faq = f"The most recently released version of INN is {self.base}."
        pending = []
        if extras != [self.label]:
            pending.append("Set VERSION_EXTRA for the release")
        if self.rc:
            require(
                faq not in read("doc/FAQ"), "FAQ already announces the final"
            )
        else:
            try:
                datetime.date.fromisoformat(dates[0])
            except ValueError:
                pending.append("Date the NEWS section")
            if faq not in read("doc/FAQ"):
                pending.append("Update the FAQ")
            links = re.findall(
                r"https://innproject.org/docs/([^/>]+)/", read("readme.pod")
            )
            if set(links) != {self.base}:
                pending.append("Update the README manual links")
        for item in pending:
            print(item)
        require(self.validate_only or not pending, "Unprepared release commit")

    def check_archive(self, repo, directory=None):
        root = directory or repo
        path = root / self.archive
        require(
            list(root.glob("inn-*.tar.gz")) == [path]
            and path.is_file()
            and not path.is_symlink(),
            "Expected one archive named " + self.archive,
        )
        subprocess.run(["gzip", "-t", path], check=True)
        prefix = "inn-" + self.version
        files = committed_files(repo, self.commit)
        manifest = files["MANIFEST"].decode("utf-8").splitlines()[2:]
        if self.validate_only:
            files["Makefile.global.in"] = re.sub(
                rb"^(VERSION_EXTRA[ \t]*= )prerelease$",
                rb"\g<1>" + self.label.encode(),
                files["Makefile.global.in"],
                flags=re.M,
            )
        expected = {prefix: True}
        for line in manifest:
            name, description = line.split(None, 1)
            expected[f"{prefix}/{name}"] = description.endswith("(Directory)")
        readme = prefix + "/README.release-candidate"
        if self.rc:
            expected[readme] = False
        with tarfile.open(path, "r:gz") as tar:
            for member in tar:
                is_dir = expected.pop(member.name, None)
                require(
                    is_dir is not None
                    and ".." not in member.name.split("/")
                    and (member.isdir() if is_dir else member.isfile()),
                    f"Unexpected archive member {member.name!r}",
                )
                if member.isfile():
                    name = member.name[len(prefix) + 1 :]
                    if name in files:
                        require(
                            tar.extractfile(member).read() == files[name],
                            f"Changed {name} in archive",
                        )
            require(
                not expected, f"Missing archive entries {list(expected)[:5]}"
            )

            def read(name):
                return tar.extractfile(name).read().decode("utf-8")

            if self.rc:
                text = read(readme)
                require(
                    f"based on Git commit hash {self.commit}\n" in text
                    and f" in the {self.branch} branch.\n" in text,
                    "Wrong release candidate provenance",
                )
            template = read(prefix + "/Makefile.global.in")
            require(
                re.findall(r"^VERSION_EXTRA[ \t]*=[ \t]*(.*)$", template, re.M)
                == [self.label],
                "Wrong archive label",
            )
            return read(prefix + "/NEWS")

    def notes(self, news, previous):
        # Include any introductory upgrade section for this release only.
        split = re.split(
            r"(?=^(?:Changes in |Upgrading (?:to|from) ))", news, flags=re.M
        )
        changes = f"Changes in {self.base} ("
        for i, section in enumerate(split):
            if section.startswith(changes):
                text = section
                if i and split[i - 1].startswith("Upgrading "):
                    text = split[i - 1] + text
                break
        else:
            sys.exit("Cannot find the generated NEWS section")
        # pod2text indents the body, which Markdown treats as a code block.
        text = re.sub(r"^(Changes in |Upgrading )", r"## \1", text, flags=re.M)
        text = re.sub(r"^    ", "", text, flags=re.M)
        if previous:
            text += (
                f"\n[Full changes since {previous}]"
                f"(https://github.com/{UPSTREAM}/compare/{previous}...{self.version})\n"
            )
        return text


def inputs():
    env = os.environ
    return Release(
        env["BRANCH"],
        env["VERSION"],
        env["COMMIT"],
        json.loads(env["VALIDATE_ONLY"]),
    )


def main():
    release = inputs()
    root = Path("source")
    if sys.argv[1] == "resolve":
        previous = release.check_refs(os.environ["GITHUB_REPOSITORY"])
        print(f"previous={previous}")
    elif sys.argv[1] == "check":
        release.check_source(root)
    elif sys.argv[1] == "archive":
        news = release.check_archive(root)
        dist = Path("dist")
        dist.mkdir()
        (dist / "notes.md").write_text(
            release.notes(news, os.environ["PREVIOUS"]), encoding="utf-8"
        )
        path = (root / release.archive).rename(dist / release.archive)
        digest = sha256(path)
        (dist / (release.archive + ".sha256")).write_text(
            f"{digest}  {release.archive}\n", encoding="ascii"
        )
        metadata = dict(asdict(release), digest=digest)
        (dist / "release.json").write_text(
            json.dumps(metadata, indent=2) + "\n", encoding="utf-8"
        )
        print("digest=" + digest)
    else:
        sys.exit("Expected resolve, check or archive")


if __name__ == "__main__":
    main()

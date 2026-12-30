"""Offline tests of the release workflow. Run with python3 -B ci/release_test.py."""

import io
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from release import Release

SHA = "1" * 40


class ReleaseTest(unittest.TestCase):
    def test_versions(self):
        for branch, version in [
            ("main", "2.8.0rc1"),
            ("2.8", "2.8.0rc2"),
            ("2.8", "2.8.0"),
            ("2.7", "2.7.5rc11"),
            ("2.7", "2.7.5"),
        ]:
            self.assertEqual(
                Release(branch, version, SHA, True).archive,
                f"inn-{version}.tar.gz",
            )
        for branch, version in [
            ("main", "2.8.0"),
            ("main", "2.8.1rc1"),
            ("2.8", "2.7.5"),
            ("2.7", "v2.7.5"),
            ("2.7", "2.7.05"),
            ("2.7", "2.7.5rc0"),
            ("2.7", "2.7.5rc01"),
            ("2.7", "2.7.5rc1\n"),
            ("2.7", "2.7.5b1"),
        ]:
            with self.subTest(version=version), self.assertRaises(SystemExit):
                Release(branch, version, SHA, True)
        with self.assertRaises(SystemExit):
            Release("2.7", "2.7.5", "main", True)

    @patch("release.output")
    def test_refs(self, git):
        release = Release("2.7", "2.7.12rc11", SHA, False)
        refs = [f"{SHA} refs/heads/2.7"] + [
            f"{SHA} refs/tags/{tag}"
            for tag in ["nightly", "2.7.9", "2.7.10", "2.7.12rc9", "2.8.0"]
        ]
        git.return_value = "\n".join(refs)
        self.assertEqual(release.check_refs("example/inn"), "2.7.10")
        for ref in [
            "refs/tags/2.7.12",
            "refs/tags/2.7.12rc11",
            "refs/heads/2.7",
        ]:
            git.return_value = "\n".join(refs + ["0" * 40 + " " + ref])
            with self.assertRaises(SystemExit):
                release.check_refs("example/inn")
        git.return_value = f"{SHA} refs/heads/main\n{SHA} refs/heads/2.8"
        with self.assertRaises(SystemExit):
            Release("main", "2.8.0rc1", SHA, False).check_refs("example/inn")

    def test_notes(self):
        news = (
            "Upgrading from 2.7 to 2.8\n    * Important\nChanges in 2.8.0 (not yet released)\nNew\n"
            "Upgrading to 2.7.5\nOther\nChanges in 2.7.5 (not yet released)\nOld\n"
        )
        notes = Release("main", "2.8.0rc1", SHA, True).notes(news, "2.7.4")
        self.assertIn("## Upgrading from 2.7 to 2.8\n* Important", notes)
        self.assertNotIn("Other", notes)
        self.assertIn("compare/2.7.4...2.8.0rc1", notes)

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.release = Release("2.7", "2.7.5rc1", SHA, False)
        self.files = {
            "configure.ac": "AC_INIT([INN], [2.7.5], [list])\n",
            "Makefile.global.in": "VERSION = 2.7.5\nVERSION_EXTRA = rc1 version\n",
            "readme.pod": "https://innproject.org/docs/stable/install/\n",
            "doc/FAQ": "The most recently released version of INN is 2.7.4.\n",
            "doc/pod/news.pod": "=head1 Changes in 2.7.5 (not yet released)\n",
            "NEWS": "Changes in 2.7.5 (not yet released)\n",
        }
        for name, data in self.files.items():
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            (self.root / name).write_text(data)
        (self.root / "MANIFEST").write_text(
            "Header\n---\n"
            + "".join(f"{name} Description\n" for name in self.files)
        )
        self.files["README.release-candidate"] = (
            f"based on Git commit hash {SHA}\nmade on DATE in the 2.7 branch.\n"
        )

    def test_source(self):
        self.release.check_source(self.root)
        (self.root / "Makefile.global.in").write_text(
            "VERSION = 2.7.5\nVERSION_EXTRA = prerelease\n"
        )
        with self.assertRaises(SystemExit):
            self.release.check_source(self.root)
        Release("2.7", "2.7.5rc1", SHA, True).check_source(self.root)
        final = Release("2.7", "2.7.5", SHA, False)
        (self.root / "Makefile.global.in").write_text(
            "VERSION = 2.7.5\nVERSION_EXTRA =\n"
        )
        with self.assertRaises(SystemExit):
            final.check_source(self.root)
        (self.root / "readme.pod").write_text(
            "https://innproject.org/docs/2.7.5/install/\n"
        )
        (self.root / "doc/FAQ").write_text(
            "The most recently released version of INN is 2.7.5.\n"
        )
        (self.root / "doc/pod/news.pod").write_text(
            "=head1 Changes in 2.7.5 (2026-12-30)\n"
        )
        final.check_source(self.root)
        (self.root / "configure.ac").write_text(
            "AC_INIT([INN], [2.8.0], [list])\n"
        )
        with self.assertRaises(SystemExit):
            final.check_source(self.root)

    def make_archive(self, files):
        path = self.root / self.release.archive
        with tarfile.open(path, "w:gz") as tar:
            top = tarfile.TarInfo("inn-2.7.5rc1")
            top.type = tarfile.DIRTYPE
            tar.addfile(top)
            for name, data in files.items():
                member = tarfile.TarInfo(top.name + "/" + name)
                if isinstance(data, str):
                    data = data.encode()
                member.size = len(data)
                tar.addfile(member, io.BytesIO(data))
        return path

    def commit_source(self, rehearsal=False):
        def git(*args):
            return subprocess.check_output(
                ["git", "-C", self.root, *args], text=True
            ).strip()

        git("init", "-q")
        git(
            "add",
            "-f",
            "MANIFEST",
            "Makefile.global.in",
            "configure.ac",
            "readme.pod",
            "doc",
        )
        git(
            "-c",
            "user.name=INN Test",
            "-c",
            "user.email=test@example.invalid",
            "commit",
            "-qm",
            "Test release",
            "--no-gpg-sign",
        )
        commit = git("rev-parse", "HEAD")
        self.release = Release("2.7", "2.7.5rc1", commit, rehearsal)
        self.files["README.release-candidate"] = self.files[
            "README.release-candidate"
        ].replace(SHA, commit)

    def test_tracked_files(self):
        # Local export rules and working tree edits must not affect the check.
        self.files["doc/FAQ"] = b"original\x00\xff\n"
        (self.root / "doc/FAQ").write_bytes(self.files["doc/FAQ"])
        self.commit_source()
        (self.root / ".git/info").mkdir(exist_ok=True)
        (self.root / ".git/info/attributes").write_text(
            "doc/FAQ export-ignore\n"
        )
        self.files["NEWS"] = "Generated during packaging\n"
        self.make_archive(self.files)
        self.release.check_archive(self.root)
        self.files["doc/FAQ"] = b"changed\x00\xff\n"
        (self.root / "doc/FAQ").write_bytes(self.files["doc/FAQ"])
        self.make_archive(self.files)
        with self.assertRaisesRegex(SystemExit, "Changed doc/FAQ"):
            self.release.check_archive(self.root)

    def test_rehearsal_label(self):
        (self.root / "Makefile.global.in").write_text(
            "VERSION = 2.7.5\nVERSION_EXTRA = prerelease\n"
        )
        self.commit_source(rehearsal=True)
        self.make_archive(self.files)
        self.release.check_archive(self.root)
        self.files["Makefile.global.in"] += "# Other change\n"
        self.make_archive(self.files)
        with self.assertRaisesRegex(SystemExit, "Changed Makefile.global.in"):
            self.release.check_archive(self.root)

    def test_members(self):
        self.commit_source()
        path = self.make_archive(self.files)
        self.assertEqual(
            self.release.check_archive(self.root), self.files["NEWS"]
        )
        path.write_bytes(path.read_bytes()[:-8])
        with self.assertRaises(subprocess.CalledProcessError):
            self.release.check_archive(self.root)
        for extra in [
            "README.snapshot",
            "../other",
            "README.release-candidate",
            "readme.pod",
        ]:
            self.make_archive({**self.files, extra: "bad"})
            with self.subTest(extra=extra), self.assertRaises(SystemExit):
                self.release.check_archive(self.root)
        self.make_archive(self.files)
        (self.root / "inn-other.tar.gz").touch()
        with self.assertRaises(SystemExit):
            self.release.check_archive(self.root)
        del self.files["NEWS"]
        (self.root / "inn-other.tar.gz").unlink()
        self.make_archive(self.files)
        with self.assertRaises(SystemExit):
            self.release.check_archive(self.root)


if __name__ == "__main__":
    unittest.main()

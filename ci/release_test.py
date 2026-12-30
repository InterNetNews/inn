"""Offline tests of the release workflow. Run with python3 -B ci/release_test.py."""

import io
import json
import subprocess
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

import release_sign
from publish import Publication, download
from release import Release, require, sha256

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


class SignerTest(unittest.TestCase):
    @patch("release_sign.api")
    @patch("subprocess.check_output")
    def test_distribution(self, get, api):
        item = {"id": 42, "name": "distribution", "expired": False}
        for count in (0, 2):
            api.return_value = {
                "total_count": count,
                "artifacts": [item] * count,
            }
            with self.assertRaisesRegex(
                SystemExit, "exactly one distribution"
            ):
                release_sign.distribution("123")
        get.assert_not_called()
        data = dict(
            branch="2.7",
            version="2.7.5",
            commit=SHA,
            validate_only=False,
            digest="2" * 64,
        )
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as package:
            package.writestr("release.json", json.dumps(data))
            package.writestr("inn-2.7.5.tar.gz", b"tarball")
        get.return_value = buf.getvalue()
        api.return_value = {"total_count": 1, "artifacts": [item]}
        release, content = release_sign.distribution("123")
        self.assertEqual(release.source, Release("2.7", "2.7.5", SHA, False))
        self.assertEqual(content, b"tarball")
        api.assert_called_with("actions/runs/123/artifacts?name=distribution")
        get.assert_called_once()
        self.assertTrue(
            get.call_args.args[0][-1].endswith("/artifacts/42/zip")
        )

    @patch("release_sign.distribution")
    @patch("release_sign.api")
    def test_pending_approval(self, api, distribution):
        job = dict(
            repository={"full_name": "InterNetNews/inn"},
            path=".github/workflows/release.yaml",
            event="workflow_dispatch",
            head_branch="main",
            conclusion=None,
        )
        for pending in (
            [],
            [{"environment": {"name": "release-stage"}, "reviewers": []}],
        ):
            api.side_effect = [job, pending]
            with self.assertRaisesRegex(SystemExit, "release-stage approval"):
                release_sign.tested("123", "tag")
        distribution.assert_not_called()

    @patch("publish.api")
    @patch("subprocess.check_output")
    @patch("subprocess.run")
    def test_unapproved_key(self, run, get, api):
        source = Release("2.7", "2.7.5rc1", SHA, False)
        release = Publication(source, "123", "2" * 64)
        payload = (
            f"object {SHA}\ntype commit\ntag {release.tag}\n"
            f"tagger A\n\n{release.message}"
        ).encode()
        get.return_value = payload + b"-----BEGIN PGP SIGNATURE-----\n"
        api.return_value = {"value": "-----BEGIN PGP PUBLIC KEY BLOCK-----"}
        run.side_effect = [None, subprocess.CalledProcessError(1, "gpg")]
        with self.assertRaises(subprocess.CalledProcessError):
            release_sign.push_tag(release, "refs/tags/" + release.tag)
        api.assert_called_once_with(
            "environments/release-stage/variables/INN_RELEASE_KEYS"
        )
        self.assertEqual(run.call_args.kwargs["input"], payload)
        self.assertTrue(all(c.args[0][0] == "gpg" for c in run.call_args_list))

    @patch("subprocess.check_output")
    def test_incomplete_asset(self, request):
        with self.assertRaisesRegex(SystemExit, "Incomplete asset"):
            download(
                {
                    "name": "inn.tar.gz",
                    "id": 123,
                    "state": "starter",
                    "size": 0,
                }
            )
        request.assert_not_called()


class PublishTest(unittest.TestCase):
    """Simulate GitHub release and asset state across failed jobs."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.oid = "2" * 40
        self.record = None
        self.files = {}
        self.downloads = []
        self.updates = []
        self.latest = "2.7.4"
        self.lost_response = False
        for name, method in [
            ("api", self.api),
            ("upload", self.upload),
            ("download", self.download),
            ("verify", self.verify),
        ]:
            mock = patch("publish." + name, method)
            mock.start()
            self.addCleanup(mock.stop)

    def setup_release(self, tag):
        source = Release("2.7", tag, SHA, False)
        self.archive = self.root / source.archive
        self.archive.write_bytes(b"tarball")
        self.release = Publication(source, "123", sha256(self.archive))
        (self.root / "notes.md").write_text("Notes")
        (self.root / (source.archive + ".sha256")).write_bytes(
            self.release.checksum
        )
        self.tag = {
            "sha": self.oid,
            "tag": tag,
            "object": {"type": "commit", "sha": SHA},
            "verification": {
                "verified": False,
                "reason": "unknown_key",
                "signature": "signed tag",
                "payload": f"object {SHA}\ntype commit\ntag {tag}\ntagger A\n\n{self.release.message}",
            },
        }

    def api(self, path, *args, data=None):
        if path.startswith("git/ref/"):
            return {
                "ref": "refs/tags/" + self.release.tag,
                "object": {"type": "tag", "sha": self.oid},
            }
        if path == "git/tags/" + self.oid:
            return self.tag
        if path == "releases?per_page=100":
            return [[self.record] if self.record else []]
        if path == "releases/1/assets?per_page=100":
            return [[{"name": name} for name in self.files]]
        if path == "releases/latest":
            self.assertFalse(self.release.source.rc)
            return {"tag_name": self.latest}
        if path == "releases":
            self.assertIsNone(self.record)
            self.assertEqual(data["tag_name"], self.release.tag)
            self.assertNotIn("target_commitish", data)
            self.record = dict(data, id=1)
        elif path == "releases/1":
            if data:
                self.assertEqual(args, ("-X", "PATCH"))
                self.updates.append(data)
                self.record.update(data)
                if self.lost_response:
                    raise TimeoutError
        else:
            self.fail(path)
        return self.record

    def download(self, file):
        self.downloads.append(file["name"])
        return self.files[file["name"]]

    def upload(self, draft, file):
        self.assertTrue(draft["draft"])
        self.assertNotIn(file.name, self.files)
        self.files[file.name] = file.read_bytes()

    def verify(self, signature, archive):
        require(
            signature == b"signature" and archive == b"tarball",
            "Bad signature",
        )

    def stage(self):
        self.release.stage(self.archive)

    def publish(self):
        self.release.publish(self.oid, self.archive, "1")

    @patch("publish.verify")
    def test_tag(self, verify):
        self.setup_release("2.7.5rc1")
        info = self.tag["verification"]
        self.assertEqual(self.release.verify_tag(), self.oid)
        verify.assert_called_once_with(
            b"signed tag", info["payload"].encode(), None
        )
        info["verified"] = True
        verify.side_effect = subprocess.CalledProcessError(1, "gpg")
        with self.assertRaises(subprocess.CalledProcessError):
            self.release.verify_tag()
        info["signature"] = None
        with self.assertRaisesRegex(SystemExit, "Missing signed tag data"):
            self.release.verify_tag()
        info["signature"] = "signed tag"
        info["payload"] += "extra"
        with self.assertRaisesRegex(SystemExit, "does not match"):
            self.release.verify_tag()
        with self.assertRaisesRegex(SystemExit, "rehearsal"):
            Publication(Release("2.7", "2.7.5", SHA, True), "123", "1" * 64)

    def test_resume(self):
        self.setup_release("2.7.5rc1")
        self.stage()
        self.assertTrue(self.record["prerelease"])
        self.record["body"] = "Reviewed"
        del self.files[self.archive.name + ".sha256"]
        self.stage()
        self.assertEqual(self.record["body"], "Reviewed")
        self.lost_response = True
        with self.assertRaises(TimeoutError):
            self.publish()
        self.publish()
        self.stage()
        self.assertEqual(
            self.updates, [{"draft": False, "make_latest": "false"}]
        )

    def test_unchanged_draft(self):
        self.setup_release("2.7.5rc1")
        self.stage()
        self.downloads.clear()
        self.stage()
        self.assertCountEqual(self.downloads, self.files)

    def test_partial_conflict(self):
        self.setup_release("2.7.5")
        self.stage()
        for suffix in ("", ".sha256", ".asc"):
            with self.subTest(suffix=suffix):
                name = self.archive.name + suffix
                self.files = {name: b"wrong"}
                with self.assertRaises(SystemExit):
                    self.stage()
                self.assertEqual(self.files, {name: b"wrong"})

    def test_missing_upload(self):
        self.setup_release("2.7.5rc1")
        with patch("publish.upload"), self.assertRaises(SystemExit):
            self.stage()
        self.stage()
        self.publish()
        del self.files[self.archive.name]
        with self.assertRaises(SystemExit):
            self.stage()
        with self.assertRaises(SystemExit):
            self.publish()

    def test_conflict(self):
        self.setup_release("2.7.5rc2")
        self.stage()
        self.files[self.archive.name] = b"different"
        with self.assertRaises(SystemExit):
            self.stage()
        with self.assertRaises(SystemExit):
            self.publish()
        self.record["prerelease"] = False
        with self.assertRaisesRegex(SystemExit, "release type"):
            self.stage()
        self.assertFalse(self.updates)

    def test_changed_draft_or_tag(self):
        self.setup_release("2.7.5rc1")
        self.stage()
        with self.assertRaisesRegex(SystemExit, "Draft ID changed"):
            self.release.publish(self.oid, self.archive, "2")
        with self.assertRaisesRegex(SystemExit, "Release tag changed"):
            self.release.publish("0" * 40, self.archive, "1")
        self.assertFalse(self.updates)

    def test_final(self):
        self.setup_release("2.7.5")
        self.stage()
        with self.assertRaisesRegex(SystemExit, "Missing final signature"):
            self.publish()
        self.files[self.archive.name + ".asc"] = b"incorrect"
        with self.assertRaisesRegex(SystemExit, "Bad signature"):
            self.publish()
        self.files[self.archive.name + ".asc"] = b"signature"
        self.publish()
        self.assertEqual(
            self.updates, [{"draft": False, "make_latest": "true"}]
        )

    def test_older_branch(self):
        self.setup_release("2.7.10")
        self.latest = "2.8.0"
        self.stage()
        self.files[self.archive.name + ".asc"] = b"signature"
        self.publish()
        self.assertEqual(
            self.updates, [{"draft": False, "make_latest": "false"}]
        )


if __name__ == "__main__":
    unittest.main()

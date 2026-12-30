"""Stage and publish one verified INN distribution with the GitHub CLI."""

import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from release import UPSTREAM, inputs, require, sha256, versions

REPO = f"repos/{UPSTREAM}"


def api(path, *args, data=None):
    command = ["gh", "api", f"{REPO}/{path}", *args]
    if data is None:
        return json.loads(subprocess.check_output(command))
    return json.loads(
        subprocess.check_output(
            command + ["-H", "Content-Type: application/json", "--input", "-"],
            input=json.dumps(data).encode(),
        )
    )


def listing(path):
    pages = api(path + "?per_page=100", "--paginate", "--slurp")
    require(
        isinstance(pages, list)
        and pages
        and all(isinstance(p, list) for p in pages),
        f"Invalid response listing {path}",
    )
    return [item for page in pages for item in page]


def find_release(tag):
    # Looking up by tag alone would miss an existing draft.
    matches = [r for r in listing("releases") if r["tag_name"] == tag]
    require(len(matches) <= 1, f"Multiple releases for {tag}")
    return matches[0] if matches else None


def check_build(source):
    runs = api(
        "actions/workflows/build.yaml/runs?event=push"
        f"&head_sha={source.commit}&branch={source.branch}&per_page=1"
    )
    items = runs["workflow_runs"]
    require(
        items
        and items[0]["head_sha"] == source.commit
        and items[0]["head_branch"] == source.branch
        and items[0]["event"] == "push"
        and items[0]["conclusion"] == "success",
        "No successful push build for the source commit",
    )


def upload(draft, file):
    # Use the numeric ID even if the draft title changes during review.
    url = f"https://uploads.github.com/{REPO}/releases/{draft['id']}/assets"
    subprocess.run(
        [
            "gh",
            "api",
            f"{url}?name={file.name}",
            "--silent",
            "-H",
            "Content-Type: application/octet-stream",
            "--input",
            file,
        ],
        check=True,
    )


def download(asset):
    error = f"Incomplete asset {asset['name']}"
    require(asset["state"] == "uploaded" and asset["size"] > 0, error)
    data = subprocess.check_output(
        [
            "gh",
            "api",
            f"{REPO}/releases/assets/{asset['id']}",
            "-H",
            "Accept: application/octet-stream",
        ]
    )
    require(len(data) == asset["size"], error)
    return data


def verify(signature, data, environment=None):
    # A local signer reads the same public keys that Actions passes to
    # the job through its environment.
    if environment:
        keys = api(f"environments/{environment}/variables/INN_RELEASE_KEYS")[
            "value"
        ]
    else:
        keys = os.environ["INN_RELEASE_KEYS"]
    # Import only the approved public keys into an isolated keyring.
    with tempfile.TemporaryDirectory() as home:
        require(
            "-----BEGIN PGP PUBLIC KEY BLOCK-----" in keys,
            "Configure INN_RELEASE_KEYS in the release environment",
        )
        gpg = ["gpg", "--no-options", "--homedir", home, "--batch"]
        subprocess.run(gpg + ["--import"], input=keys.encode(), check=True)
        sig = Path(home) / "signature.asc"
        sig.write_bytes(signature)
        subprocess.run(gpg + ["--verify", sig, "-"], input=data, check=True)


class Publication:
    def __init__(self, source, run, digest):
        require(not source.validate_only, "Cannot publish a rehearsal")
        require(re.fullmatch("[1-9][0-9]*", run), "Invalid run ID")
        require(re.fullmatch("[a-f0-9]{64}", digest), "Invalid archive digest")
        self.source = source
        self.run = run
        self.digest = digest
        self.tag = source.version
        self.name = source.archive
        self.checksum = f"{digest}  {self.name}\n".encode()
        self.message = f"INN {self.tag} release tag\n\nSHA-256: {digest}\n"

    def check_payload(self, payload):
        header, _, message = payload.partition("\n\n")
        require(
            header.splitlines()[:3]
            == [
                f"object {self.source.commit}",
                "type commit",
                f"tag {self.tag}",
            ]
            and message == self.message,
            "Tag does not match the tested distribution",
        )

    def tag_id(self):
        ref = api(f"git/ref/tags/{self.tag}")
        require(
            ref["ref"] == f"refs/tags/{self.tag}"
            and ref["object"]["type"] == "tag",
            "Expected an annotated tag",
        )
        return ref["object"]["sha"]

    def verify_tag(self, environment=None):
        oid = self.tag_id()
        tag = api(f"git/tags/{oid}")
        require(
            tag["sha"] == oid
            and tag["tag"] == self.tag
            and tag["object"]["type"] == "commit"
            and tag["object"]["sha"] == self.source.commit,
            "Wrong tag or target commit",
        )
        # Verify the signed bytes against the approved release keys.
        info = tag["verification"]
        require(
            info["payload"] and info["signature"], "Missing signed tag data"
        )
        self.check_payload(info["payload"])
        verify(
            info["signature"].encode(), info["payload"].encode(), environment
        )
        return oid

    def check_release(self, item):
        require(
            item
            and item["tag_name"] == self.tag
            and item["prerelease"] == bool(self.source.rc),
            "Missing release or wrong tag or release type",
        )

    def assets(self, item):
        files = listing(f"releases/{item['id']}/assets")
        found = {f["name"]: f for f in files}
        allowed = {self.name, self.name + ".sha256"}
        if not self.source.rc:
            allowed.add(self.name + ".asc")
        require(
            len(found) == len(files) and found.keys() <= allowed,
            "Duplicate or unexpected assets",
        )
        return found

    def check_assets(self, item, archive, *, staging=False):
        """Verify existing assets and return any files left to stage."""
        files = self.assets(item)
        missing = []
        data = archive.read_bytes()
        for name, expected in [
            (self.name, data),
            (self.name + ".sha256", self.checksum),
        ]:
            if name not in files:
                require(staging, f"Missing {name}")
                missing.append(archive.with_name(name))
            else:
                require(
                    download(files[name]) == expected,
                    f"Conflicting {name}, inspect the release",
                )
        if not self.source.rc:
            signature = self.name + ".asc"
            if signature in files:
                verify(download(files[signature]), data)
            else:
                require(staging, "Missing final signature")
        return missing

    def stage(self, archive):
        draft = find_release(self.tag)
        if draft is None:
            notes = (archive.parent / "notes.md").read_text(encoding="utf-8")
            # The signed tag already exists. Specifying a target commit
            # can require workflow permissions on maintenance branches.
            draft = api(
                "releases",
                data={
                    "tag_name": self.tag,
                    "draft": True,
                    "name": "INN " + self.tag,
                    "prerelease": bool(self.source.rc),
                    "body": notes,
                },
            )
        self.check_release(draft)
        if draft["draft"]:
            checksum = archive.with_name(self.name + ".sha256")
            require(
                checksum.read_bytes() == self.checksum, "Wrong checksum file"
            )
        missing = self.check_assets(draft, archive, staging=draft["draft"])
        for file in missing:
            upload(draft, file)
        if missing:
            require(
                not self.check_assets(draft, archive, staging=True),
                "Incomplete draft after upload",
            )
        return draft

    def publish(self, oid, archive, release_id):
        draft = find_release(self.tag)
        self.check_release(draft)
        require(str(draft["id"]) == release_id, "Draft ID changed")
        self.check_assets(draft, archive)
        if draft["draft"]:
            promote = False
            if not self.source.rc:
                latest = api("releases/latest")["tag_name"]
                finals = versions([latest, self.source.base])
                require(latest in finals.values(), "Unexpected latest release")
                promote = finals[max(finals)] == self.tag
            require(self.tag_id() == oid, "Release tag changed")
            api(
                f"releases/{release_id}",
                "-X",
                "PATCH",
                data={
                    "draft": False,
                    "make_latest": "true" if promote else "false",
                },
            )
        public = api(f"releases/{release_id}")
        self.check_release(public)
        require(
            not public["draft"] and self.tag_id() == oid,
            "Check the published release and tag",
        )
        self.check_assets(public, archive)
        return public


def main():
    operation = sys.argv[1]
    env = os.environ
    require(
        operation in ("stage", "publish")
        and env["GITHUB_REPOSITORY"] == UPSTREAM
        and env["GITHUB_REF"] == "refs/heads/main"
        and env["GITHUB_EVENT_NAME"] == "workflow_dispatch",
        "Release writes require a manual upstream main run",
    )
    release = Publication(inputs(), env["GITHUB_RUN_ID"], env["DIGEST"])
    approvals = api(f"actions/runs/{release.run}/approvals")
    require(
        any(
            a["state"] == "approved"
            and any(
                e["name"] == "release-" + operation for e in a["environments"]
            )
            for a in approvals
        ),
        "Missing release environment approval",
    )
    archive = Path("dist") / release.name
    require(sha256(archive) == release.digest, "Wrong distribution")
    check_build(release.source)
    oid = release.verify_tag()
    if operation == "stage":
        result = release.stage(archive)
        with open(env["GITHUB_OUTPUT"], "a") as out:
            print(f"release_id={result['id']}\ntag_id={oid}", file=out)
    else:
        require(oid == env["TAG_ID"], "Tag changed after staging")
        result = release.publish(oid, archive, env["RELEASE_ID"])
    with open(env["GITHUB_STEP_SUMMARY"], "a") as summary:
        print(f"[INN {release.tag}]({result['html_url']})", file=summary)


if __name__ == "__main__":
    main()

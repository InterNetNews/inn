#!/usr/bin/env python3
"""Sign a tested INN release locally while its workflow awaits approval."""

import argparse
import io
import json
import os
import re
import subprocess
import sys
import zipfile
from pathlib import Path

sys.dont_write_bytecode = True
from publish import (
    REPO,
    Publication,
    api,
    check_build,
    download,
    find_release,
    upload,
    verify,
)
from release import UPSTREAM, Release, output, require, sha256


def distribution(run):
    # Failed jobs may reuse the distribution. A full rerun can produce
    # two different archives under the same run ID.
    result = api(f"actions/runs/{run}/artifacts?name=distribution")
    items = result["artifacts"]
    require(
        result["total_count"] == len(items) == 1
        and items[0]["name"] == "distribution"
        and not items[0]["expired"],
        "Expected exactly one distribution artifact for this run",
    )
    artifact = items[0]["id"]
    data = subprocess.check_output(
        ["gh", "api", f"{REPO}/actions/artifacts/{artifact}/zip"]
    )
    with zipfile.ZipFile(io.BytesIO(data)) as package:
        metadata = json.loads(package.read("release.json"))
        digest = metadata.pop("digest")
        release = Publication(Release(**metadata), run, digest)
        return release, package.read(release.name)


def tested(run, operation):
    require(re.fullmatch("[1-9][0-9]*", run), "Invalid run ID")
    path = f"actions/runs/{run}"
    job = api(path)
    require(
        job["repository"]["full_name"] == UPSTREAM
        and job["path"] == ".github/workflows/release.yaml"
        and job["event"] == "workflow_dispatch"
        and job["head_branch"] == "main"
        and job["conclusion"] is None,
        "Expected an active upstream release run",
    )
    env = "release-stage" if operation == "tag" else "release-publish"
    pending = api(path + "/pending_deployments")
    require(
        any(
            p["environment"]["name"] == env and p["reviewers"] for p in pending
        ),
        f"Run is not waiting for {env} approval",
    )
    # Staging can only request approval after all archive tests pass.
    release, content = distribution(run)
    check_build(release.source)
    return release, content


def confirm(release, action):
    print(
        f"INN {release.tag} from {release.source.branch} at {release.source.commit}"
    )
    print(f"SHA-256 {release.digest}  {release.name}")
    require(
        input(f"Type {release.tag} to {action}: ") == release.tag, "Cancelled"
    )


def tag(release, archive):
    require(not find_release(release.tag), "Release or draft already exists")
    confirm(release, "create and push the signed tag")
    release.source.check_refs(UPSTREAM)
    ref = "refs/tags/" + release.tag
    # A failed push can leave a perfectly good signed tag locally.
    if not output("git", "tag", "--list", release.tag):
        subprocess.run(
            [
                "git",
                "-c",
                "gpg.format=openpgp",
                "tag",
                "-s",
                "-m",
                release.message,
                release.tag,
                release.source.commit,
            ],
            check=True,
        )
    push_tag(release, ref)
    require(
        release.tag_id() == output("git", "rev-parse", ref),
        "Unexpected remote tag",
    )
    print(
        f"Keep {archive} through publication. Review the tag before approving release-stage."
    )


def push_tag(release, ref):
    # Check the exact signed bytes against both jobs' approved keys before
    # publishing the tag, including when retrying a failed push.
    raw = subprocess.check_output(["git", "cat-file", "tag", ref])
    payload, marker, signature = raw.partition(
        b"-----BEGIN PGP SIGNATURE-----"
    )
    require(marker, "Expected an OpenPGP-signed tag")
    release.check_payload(payload.decode("utf-8"))
    for environment in ("release-stage", "release-publish"):
        verify(marker + signature, payload, environment)
    subprocess.run(
        [
            "git",
            "push",
            "--no-follow-tags",
            f"https://github.com/{UPSTREAM}.git",
            f"{ref}:{ref}",
        ],
        check=True,
    )


def sign_archive(release, archive):
    require(not release.source.rc, "Only finals require a detached signature")
    release.verify_tag("release-publish")
    draft = find_release(release.tag)
    release.check_release(draft)
    require(draft["draft"], "Release already published")
    files = release.assets(draft)
    require(
        set(files) == {release.name, release.name + ".sha256"},
        "Check draft assets",
    )
    data = download(files[release.name])
    require(
        archive.read_bytes() == data
        and download(files[release.name + ".sha256"]) == release.checksum,
        "Draft differs from the signed tag or saved archive",
    )
    confirm(release, "sign the draft archive and upload its signature")
    sig = archive.with_name(release.name + ".asc")
    if not sig.exists():
        subprocess.run(
            ["gpg", "--detach-sign", "--armor", archive], check=True
        )
    verify(sig.read_bytes(), data, "release-publish")
    upload(draft, sig)
    print("Review the draft and signature before approving release-publish.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=["tag", "archive"])
    parser.add_argument("run")
    args = parser.parse_args()
    require("GITHUB_ACTIONS" not in os.environ, "Run this helper locally")
    release, content = tested(args.run, args.operation)
    directory = Path("inn-release-" + args.run)
    directory.mkdir(mode=0o700, exist_ok=True)
    archive = directory / release.name
    if not archive.exists():
        with archive.open("xb") as dest:
            dest.write(content)
    require(sha256(archive) == release.digest, "Wrong archive digest")
    release.source.check_archive(Path.cwd(), directory)
    if args.operation == "tag":
        tag(release, archive)
    else:
        sign_archive(release, archive)


if __name__ == "__main__":
    main()

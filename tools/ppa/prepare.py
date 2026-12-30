# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Prepare unsigned PPA sources from the exact published upstream archive."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tarfile

UPSTREAM = "5e28575421a92750a60537b18cd9e78c0572dcd7"
VERSION = "0.4.0"
SERIES = {"jammy": "22.04", "noble": "24.04", "resolute": "26.04", "stonking": "26.10"}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def git(repo, *args):
    return subprocess.check_output(["git", "-c", f"safe.directory={repo}", "-C", str(repo), *args])


def members(archive):
    result = {}
    with tarfile.open(archive, "r:gz") as tar:
        for item in tar:
            path = PurePosixPath(item.name)
            if path.is_absolute() or ".." in path.parts or path.parts[0] != "hymalloc-0.4.0":
                raise ValueError("invalid upstream archive member")
            if item.isdir():
                continue
            name = str(PurePosixPath(*path.parts[1:]))
            if name in result:
                raise ValueError("duplicate upstream member")
            if item.isfile():
                result[name] = (tar.extractfile(item).read(), item.mode, "file")
            elif item.issym():
                target = PurePosixPath(item.linkname)
                if target.is_absolute() or ".." in target.parts:
                    raise ValueError("unsafe upstream symlink")
                result[name] = (item.linkname.encode(), item.mode, "symlink")
            else:
                raise ValueError("unsupported upstream member")
    return result


def source_match(archive, source):
    for name, (data, mode, kind) in members(archive).items():
        file = source / name
        if kind == "symlink":
            if not file.is_symlink() or file.readlink().as_posix().encode() != data:
                raise ValueError("upstream source link changed: " + name)
        elif file.is_symlink() or not file.is_file() or file.read_bytes() != data:
            raise ValueError("upstream source changed: " + name)
        elif bool(file.stat().st_mode & 0o111) != bool(mode & 0o111):
            raise ValueError("upstream source mode changed: " + name)


def prepare(args):
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("Prepare source packages only in GitHub Actions.")
    repo, out = args.upstream.resolve(), args.output.resolve()
    if git(repo, "rev-parse", "HEAD").decode().strip() != UPSTREAM:
        raise ValueError("wrong upstream release commit")
    expected = {}
    for entry in git(repo, "ls-tree", "-rz", "--full-tree", "HEAD").split(b"\0"):
        if not entry: continue
        head, name = entry.split(b"\t", 1)
        mode, kind, blob = head.decode().split()
        if kind != "blob" or mode not in ("100644", "100755", "120000"):
            raise ValueError("unsupported tracked upstream entry")
        expected[name.decode()] = (git(repo, "cat-file", "blob", blob),
                                   0o777 if mode == "120000" else int(mode[-3:], 8),
                                   "symlink" if mode == "120000" else "file")
    if members(args.archive) != expected:
        raise ValueError("published source differs from the pinned upstream commit")
    epoch = int(git(repo, "show", "-s", "--format=%ct", "HEAD"))
    date = datetime.fromtimestamp(epoch, timezone.utc).strftime("%a, %d %b %Y %H:%M:%S +0000")
    out.mkdir(parents=True, exist_ok=True)
    orig = out / f"hymalloc_{VERSION}.orig.tar.gz"
    shutil.copyfile(args.archive, orig)
    packaging = Path(__file__).with_name("debian")
    for series in SERIES:
        work = Path("/tmp/ppa-source") / series
        work.mkdir(parents=True, exist_ok=False)
        shutil.copyfile(orig, work / orig.name)
        subprocess.run(["tar", "xzf", str(orig), "-C", str(work)], check=True)
        source = work / f"hymalloc-{VERSION}"
        shutil.copytree(packaging, source / "debian")
        rules = source / "debian/rules"
        rules.chmod(0o755)
        changelog = source / "debian/changelog"
        changelog.write_text(changelog.read_text().replace("@SERIES@", series).replace("@DATE@", date))
        subprocess.run(["dpkg-buildpackage", "-S", "-sa", "-us", "-uc"], cwd=source, check=True)
        source_match(orig, source)
        stem = f"hymalloc_{VERSION}-1~ppa1~{series}1"
        for suffix in (".dsc", ".debian.tar.xz", "_source.changes", "_source.buildinfo"):
            shutil.copyfile(work / (stem + suffix), out / (stem + suffix))
    files = {p.name: sha(p) for p in sorted(out.iterdir()) if p.is_file()}
    manifest = {"schema": 1, "upstream_commit": UPSTREAM, "upstream_sha256": sha(orig),
                "version": VERSION, "series": SERIES, "files": files}
    (out / "ppa-manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print("Prepared four unsigned source uploads from", UPSTREAM)


def check(args):
    data = json.loads((args.output / "ppa-manifest.json").read_text())
    expected = {f"hymalloc_{VERSION}.orig.tar.gz"}
    for series in SERIES:
        stem = f"hymalloc_{VERSION}-1~ppa1~{series}1"
        expected.update(stem + suffix for suffix in
                        (".dsc", ".debian.tar.xz", "_source.changes", "_source.buildinfo"))
    if (data["schema"] != 1 or data["upstream_commit"] != UPSTREAM
            or data["version"] != VERSION or data["series"] != SERIES
            or set(data["files"]) != expected):
        raise ValueError("unexpected PPA source plan")
    for name, digest in data["files"].items():
        if sha(args.output / name) != digest:
            raise ValueError("PPA source file checksum changed: " + name)
    if data["upstream_sha256"] != data["files"][f"hymalloc_{VERSION}.orig.tar.gz"]:
        raise ValueError("wrong upstream source archive checksum")
    print("All unsigned PPA source checksums agree")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(required=True)
    p = sub.add_parser("prepare")
    p.add_argument("--upstream", type=Path, required=True)
    p.add_argument("--archive", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.set_defaults(function=prepare)
    p = sub.add_parser("check")
    p.add_argument("--output", type=Path, required=True)
    p.set_defaults(function=check)
    p = sub.add_parser("source-match")
    p.add_argument("--archive", type=Path, required=True)
    p.add_argument("--source", type=Path, required=True)
    p.set_defaults(function=lambda a: source_match(a.archive, a.source))
    args = parser.parse_args()
    args.function(args)

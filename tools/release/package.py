# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Deterministic tracked-source packages and strict native release audits."""
import argparse
import gzip
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import platform
import re
import subprocess
import tarfile
from urllib.parse import quote, urlsplit

VERSION = "0.4.0"
ARCHES = {"x86_64": "x64", "aarch64": "arm64"}
C_EXPORTS = """malloc free calloc realloc reallocarray memalign posix_memalign
aligned_alloc valloc pvalloc free_sized free_aligned_sized malloc_usable_size
malloc_trim mallopt mallinfo mallinfo2 malloc_stats malloc_info __libc_malloc
__libc_free __libc_calloc __libc_realloc __libc_memalign __libc_valloc
__libc_pvalloc __posix_memalign""".split()
CXX_EXPORTS = """_Znwm _Znam _ZnwmRKSt9nothrow_t _ZnamRKSt9nothrow_t
_ZnwmSt11align_val_t _ZnamSt11align_val_t
_ZnwmSt11align_val_tRKSt9nothrow_t _ZnamSt11align_val_tRKSt9nothrow_t
_ZdlPv _ZdaPv _ZdlPvm _ZdaPvm _ZdlPvRKSt9nothrow_t _ZdaPvRKSt9nothrow_t
_ZdlPvSt11align_val_t _ZdaPvSt11align_val_t
_ZdlPvmSt11align_val_t _ZdaPvmSt11align_val_t
_ZdlPvSt11align_val_tRKSt9nothrow_t _ZdaPvSt11align_val_tRKSt9nothrow_t""".split()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def command(*argv):
    return subprocess.check_output(argv, text=True)


def git(repo, *args, binary=False):
    return subprocess.check_output(["git", "-c", f"safe.directory={repo}", "-C",
                                    str(repo), *args], text=not binary)


def audit(library, output):
    output.mkdir(parents=True, exist_ok=True)
    symbols = command("readelf", "--dyn-syms", "-W", str(library))
    dynamic = command("readelf", "-d", str(library))
    exports = {line.split()[0] for line in command(
        "nm", "-D", "--defined-only", "--format=posix", str(library)).splitlines()}
    if exports != set(C_EXPORTS + CXX_EXPORTS):
        raise ValueError("unexpected exported symbols: " + str(exports ^ set(C_EXPORTS + CXX_EXPORTS)))
    if re.findall(r"\(SONAME\).*\[([^]]+)\]", dynamic) != ["libhymalloc.so.0"]:
        raise ValueError("wrong library SONAME")
    if re.findall(r"\(NEEDED\).*\[([^]]+)\]", dynamic) != ["libc.so.6"]:
        raise ValueError("unexpected runtime library dependency")
    versions = set(re.findall(r"GLIBC_([0-9]+(?:\.[0-9]+)+)", symbols))
    if not versions or "GLIBC_PRIVATE" in symbols or any(
            tuple(map(int, value.split("."))) > (2, 34) for value in versions):
        raise ValueError("the release binary requires more than glibc 2.34")
    (output / "symbols.txt").write_text(symbols)
    (output / "dynamic.txt").write_text(dynamic)
    (output / "exports.txt").write_text("\n".join(sorted(exports)) + "\n")
    result = {"sha256": digest(library.read_bytes()), "soname": "libhymalloc.so.0",
              "glibc_versions": sorted(versions, key=lambda s: tuple(map(int, s.split(".")))),
              "exports": sorted(exports), "architecture": platform.machine()}
    (output / "audit.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


def tracked(repo):
    files = {}
    for record in git(repo, "ls-tree", "-rz", "--full-tree", "HEAD", binary=True).split(b"\0"):
        if not record:
            continue
        meta, name = record.split(b"\t", 1)
        mode, kind, object_id = meta.decode().split()
        name = name.decode()
        if kind != "blob" or mode not in ("100644", "100755", "120000"):
            raise ValueError("unsupported source entry: " + name)
        if name.startswith("bench/payload-order/"):
            raise ValueError("the unfinished mechanism draft must not be released")
        files[name] = (git(repo, "cat-file", "blob", object_id, binary=True),
                       int(mode[-3:], 8) if mode != "120000" else 0o777,
                       "symlink" if mode == "120000" else "file")
    return files


def rewrite_links(name, data, included, sources, commit):
    def replace(match):
        target = match.group(1)
        url = urlsplit(target)
        if url.scheme or url.netloc or not url.path or url.path.startswith("/"):
            return match.group(0)
        parts = []
        for part in (PurePosixPath(name).parent / url.path).parts:
            if part == "..":
                if not parts:
                    raise ValueError("documentation link escapes package: " + target)
                parts.pop()
            elif part != ".":
                parts.append(part)
        path = "/".join(parts)
        if path in included:
            return match.group(0)
        if path not in sources:
            raise ValueError(f"broken relative link in {name}: {target}")
        link = f"https://github.com/Denny-Lin/hymalloc/blob/{commit}/{quote(path)}"
        return "](" + link + ("#" + url.fragment if url.fragment else "") + ")"
    return re.sub(r"\]\(([^\s)]+)\)", replace, data.decode()).encode()


def catalog(files):
    return {name: {"sha256": digest(data), "mode": mode, "type": kind}
            for name, (data, mode, kind) in sorted(files.items())}


def archive(path, prefix, files, epoch):
    directories = {prefix}
    for name in files:
        directories.update(str(parent) for parent in (PurePosixPath(prefix) / name).parents
                           if str(parent) != ".")
    with path.open("wb") as raw, gzip.GzipFile(fileobj=raw, filename="", mode="wb", mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tar:
            entries = {name: None for name in directories}
            entries.update({prefix + "/" + name: value for name, value in files.items()})
            for name, entry in sorted(entries.items()):
                info = tarfile.TarInfo(name)
                info.uid = info.gid = 0
                info.uname = info.gname = "root"
                info.mtime = epoch
                if entry is None:
                    info.type, info.mode = tarfile.DIRTYPE, 0o755
                    tar.addfile(info)
                else:
                    data, info.mode, kind = entry
                    if kind == "symlink":
                        info.type, info.linkname = tarfile.SYMTYPE, data.decode()
                        tar.addfile(info)
                    else:
                        info.size = len(data)
                        tar.addfile(info, io.BytesIO(data))
    path.with_name(path.name + ".sha256").write_text(f"{digest(path.read_bytes())}  {path.name}\n")


def check_archive(path, prefix, expected, epoch):
    observed, seen = {}, set()
    with tarfile.open(path, "r:gz") as tar:
        for info in tar:
            parts = PurePosixPath(info.name)
            if (info.name in seen or parts.is_absolute() or ".." in parts.parts
                    or not (info.name == prefix or info.name.startswith(prefix + "/"))
                    or info.uid != 0 or info.gid != 0 or info.mtime != epoch):
                raise ValueError("invalid archive member: " + info.name)
            seen.add(info.name)
            if info.isdir():
                continue
            if info.issym():
                target = PurePosixPath(info.linkname)
                if target.is_absolute() or ".." in target.parts:
                    raise ValueError("unsafe archive link")
                data, kind = info.linkname.encode(), "symlink"
            elif info.isfile():
                data, kind = tar.extractfile(info).read(), "file"
            else:
                raise ValueError("unexpected archive member type")
            observed[info.name[len(prefix) + 1:]] = {"sha256": digest(data),
                                                  "mode": info.mode, "type": kind}
    if observed != expected:
        raise ValueError("archive files differ from the planned contents")


def make(args):
    repo, output = args.repo.resolve(), args.output.resolve()
    arch = ARCHES[platform.machine()]
    commit = git(repo, "rev-parse", "HEAD").strip()
    epoch = int(git(repo, "show", "-s", "--format=%ct", "HEAD"))
    sources = tracked(repo)
    if (f'#define HYMALLOC_VERSION "{VERSION}"'.encode() not in sources["src/version.h"][0]
            or f'version: "{VERSION}"'.encode() not in sources["CITATION.cff"][0]):
        raise ValueError("release source and citation versions disagree")
    output.mkdir(parents=True, exist_ok=True)
    binary = {name: entry for name, entry in sources.items()
              if name.endswith((".md", ".csv")) or name.startswith("doc/")
              or name in ("AUTHORS", "LICENSE", "CITATION.cff")
              or name in ("bench/compare/versions.json", "bench/compare/baseline.json")}
    template = sources["tools/release/README.binary.md"][0]
    binary.pop("tools/release/README.binary.md")
    binary["README.md"] = (template.replace(b"@VERSION@", VERSION.encode()).replace(
        b"@COMMIT@", commit.encode()), 0o644, "file")
    for name, (data, mode, kind) in list(binary.items()):
        if name.endswith(".md"):
            binary[name] = (rewrite_links(name, data, binary, sources, commit), mode, kind)
    lib = "lib/libhymalloc.so"
    binary[lib + "." + VERSION] = (args.library.read_bytes(), 0o755, "file")
    binary[lib] = (b"libhymalloc.so.0", 0o777, "symlink")
    binary[lib + ".0"] = (f"libhymalloc.so.{VERSION}".encode(), 0o777, "symlink")
    audit_result = audit(args.library, output / "metadata")
    specs = [(f"hymalloc-v{VERSION}-linux-{arch}", binary), (f"hymalloc-{VERSION}", sources)]
    manifest = {"schema": 1, "version": VERSION, "source_commit": commit,
                "epoch": epoch, "architecture": arch, "library": audit_result, "archives": {}}
    for prefix, files in specs:
        name = prefix + ".tar.gz" if prefix.endswith(arch) else f"hymalloc-v{VERSION}-source.tar.gz"
        archive(output / name, prefix, files, epoch)
        planned = catalog(files)
        check_archive(output / name, prefix, planned, epoch)
        manifest["archives"][name] = {"prefix": prefix, "files": planned,
                                      "sha256": digest((output / name).read_bytes())}
    (output / f"release-manifest-{arch}.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print(f"Packaged {len(sources)} tracked source files at {commit} for {arch}")


def check(args):
    output = args.output.resolve()
    arch = ARCHES[platform.machine()]
    manifest = json.loads((output / f"release-manifest-{arch}.json").read_text())
    if manifest["version"] != VERSION or manifest["architecture"] != arch:
        raise ValueError("wrong native release packages")
    for name, data in manifest["archives"].items():
        if digest((output / name).read_bytes()) != data["sha256"]:
            raise ValueError("archive checksum mismatch")
        check_archive(output / name, data["prefix"], data["files"], manifest["epoch"])
    print("Validated both archive contents and checksums")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    p = sub.add_parser("make")
    p.add_argument("--repo", type=Path, required=True)
    p.add_argument("--library", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.set_defaults(function=make)
    p = sub.add_parser("check")
    p.add_argument("--output", type=Path, required=True)
    p.set_defaults(function=check)
    p = sub.add_parser("audit")
    p.add_argument("--library", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.set_defaults(function=lambda a: audit(a.library, a.output))
    args = parser.parse_args()
    args.function(args)

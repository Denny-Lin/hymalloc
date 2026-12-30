# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Shared identities and raw-record handling for GitHub-only ARM diagnosis."""
import hashlib
import json
import math
import os
from pathlib import Path, PurePosixPath
import re
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "compare"))
from run import capture, parse_calls
from contract import validate_usage

SOURCE_TREE = "9262a9773761689e1f516fc783a7a18c4f9532f4"
OLD_COMMIT = "87fe0f33a5e4e1695d383a54165e89d63d89d611"
EVENT_NAMES = json.loads(Path(__file__).with_name("config.json").read_text())["events"]
FAMILIES = ("old", "current", "same", "line-hold", "small-hold",
            "all-hold", "plain-mmap", "small-off")
PROFILES = tuple(f"{name}-{budget}" for name in FAMILIES for budget in (10, 50))
TRACE_PROFILES = tuple(f"{name}-{budget}" for name in ("old", "current", "trace")
                       for budget in (10, 50))
CALLS = (("tiny", 4), ("mix", 4), ("burst", 4), ("peak", 4), ("large", 1), ("large", 4))
CALL_NAMES = tuple(f"{name}{threads}" for name, threads in CALLS)


def family(profile):
    name, budget = profile.rsplit("-", 1)
    if budget not in ("10", "50") or name not in FAMILIES + ("trace",):
        raise ValueError("unknown diagnostic profile")
    return name, int(budget)


def validate_manifest(manifest):
    if (manifest["schema"] != 1 or manifest["src_tree"] != SOURCE_TREE
            or manifest["old_commit"] != OLD_COMMIT
            or not re.fullmatch(r"[0-9a-f]{40}", manifest["current_commit"])):
        raise ValueError("wrong diagnostic source identities")
    if set(manifest["libraries"]) != (set(FAMILIES) - {"same"}) | {"trace"}:
        raise ValueError("missing diagnostic intervention")
    fixed = manifest["fixed_manifest"]
    expected = "58fee0a31eeab79d7a44868b095b511b6b01d1f275956cf364a293e5897586ba"
    if (manifest["sha256"].get("diagnosis/metadata/fixed-manifest.json") != expected
            or fixed["source_commit"] != "47d1998623298f56f5e30d0db7fbea710b13bb99"):
        raise ValueError("wrong fixed ARM bundle")
    if fixed["architecture"] != "aarch64":
        raise ValueError("not a native ARM bundle")
    for name, digest in fixed["sha256"].items():
        if manifest["sha256"].get("bundle/" + name) != digest:
            raise ValueError("changed original fixed bundle: " + name)
    for name, lib in manifest["libraries"].items():
        if lib["path"] != f"diagnosis/lib/{name}.so":
            raise ValueError("wrong library path")
        if manifest["sha256"].get(lib["path"]) != lib["sha256"]:
            raise ValueError("missing library checksum")
        if lib["version"] != ("0.3.0" if name == "old" else "0.3.1-dev"):
            raise ValueError("wrong library version")
        if bool(lib["traced"]) != (name == "trace"):
            raise ValueError("wrong instrumentation mode")
    for name, digest in manifest["sha256"].items():
        p = PurePosixPath(name)
        if p.is_absolute() or ".." in p.parts or str(p) != name:
            raise ValueError("invalid checksum path")
        if not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise ValueError("invalid checksum")
    if manifest["events"] != EVENT_NAMES:
        raise ValueError("invalid diagnostic event definition")


def verify_files(root):
    manifest = json.loads((root / "diagnosis/manifest.json").read_text())
    validate_manifest(manifest)
    required = ("diagnosis/bin/verify.so", "diagnosis/bin/split-calls",
                "diagnosis/bin/split-large")
    if any(name not in manifest["sha256"] for name in required):
        raise ValueError("missing diagnostic helper identity")
    for name, expected in manifest["sha256"].items():
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != expected:
            raise ValueError("hash mismatch: " + name)
    original = json.loads((root / "diagnosis/metadata/fixed-manifest.json").read_bytes())
    if original != manifest["fixed_manifest"]:
        raise ValueError("manifest differs from its pinned original bytes")
    return manifest


def environment(root, manifest, profile):
    name, budget = family(profile)
    lib = manifest["libraries"]["current" if name == "same" else name]
    return {
        "PATH": os.defpath, "LANG": "C", "LC_ALL": "C",
        "LD_PRELOAD": str(root / "diagnosis/bin/verify.so") + ":" + str(root / lib["path"]),
        "GLIBC_TUNABLES": f"glibc.pthread.rseq=0:glibc.malloc.trim_overhead={budget}",
        "HYMALLOC_VERBOSE": "1", "BENCH_COUNTS": "1",
        "DIAG_PROFILE": profile, "DIAG_PROVIDER": str(root / lib["path"]),
        "DIAG_LIBC": str(root / "bundle/runtime/libc.so.6"),
        "DIAG_TRACED": str(int(lib["traced"])),
    }


def verification(stderr, manifest, profile):
    name, budget = family(profile)
    lib = manifest["libraries"]["current" if name == "same" else name]
    if "DIAG_ERROR" in stderr or "ERROR: ld.so" in stderr:
        raise ValueError("provider or loader failure")
    startup = re.findall(r"^DIAG_VERIFY (.+)$", stderr, re.M)
    end = re.findall(r"^DIAG_FINISH (.+)$", stderr, re.M)
    if len(startup) != 1 or len(end) != 1:
        raise ValueError("missing or repeated verification/completion")
    fields = dict(token.split("=", 1) for token in startup[0].split())
    if fields != {"profile": profile, "libc": "2.44", "traced": str(int(lib["traced"]))}:
        raise ValueError("incorrect runtime identity")
    finish = dict(token.split("=", 1) for token in end[0].split())
    if finish["profile"] != profile or not finish["remaining_events"].isdigit():
        raise ValueError("incorrect completion identity")
    events = int(finish["remaining_events"])
    if events >= 1 << len(manifest["events"]) or (not lib["traced"] and events != 0):
        raise ValueError("invalid remaining trace events")
    banners = re.findall(r"^hymalloc (.+)$", stderr, re.M)
    expected = (re.escape(lib["version"]) + r" by Hungyu Lin <dennylin0707@gmail\.com>, "
                r"https://github\.com/Denny-Lin/hymalloc: release budget "
                + re.escape(f"{budget / 10:.1f}") + r"%")
    if len(banners) != 1 or re.fullmatch(expected, banners[0]) is None:
        raise ValueError("wrong actual version or release budget")
    return fields


def command(root, folder, argv):
    path = str(root / "bundle/runtime") + ":" + str(root / "diagnosis/lib")
    path += ":/usr/lib/aarch64-linux-gnu:/lib/aarch64-linux-gnu"
    return [str(root / "bundle/bin/measure"), "/dev/null", str(folder / "stdout"),
            str(folder / "stderr"), str(root / "bundle/runtime/ld-linux-aarch64.so.1"),
            "--inhibit-cache", "--library-path", path, *argv]


def invoke(root, out, manifest, phase, test, profile, round_id, argv,
           timeout=300, override=None):
    raw = f"raw/{phase}/{round_id:02d}/{test}/{profile}"
    folder = out / raw
    folder.mkdir(parents=True, exist_ok=False)
    env = environment(root, manifest, profile)
    if override:
        env.update(override)
    arguments = command(root, folder, argv)
    row = {"phase": phase, "test": test, "profile": profile, "round": round_id,
           "raw": raw, "argv": arguments, "environment": env, "started_unix": time.time()}
    status, stdout, stderr = capture(arguments, env, timeout)
    row["launcher_status"] = status
    (folder / "launcher.stdout").write_text(stdout)
    (folder / "launcher.stderr").write_text(stderr)
    (folder / "invocation.json").write_text(json.dumps(row, indent=2) + "\n")
    if status != 0:
        raise ValueError(f"launcher failure {status}: {folder}")
    usage = json.loads(stdout)
    validate_usage(usage)
    row.update(usage)
    if usage["wait_status"] != 0 or stderr:
        raise ValueError(f"child failure {usage['wait_status']}: {folder}")
    row["verification"] = verification((folder / "stderr").read_text(), manifest, profile)
    return row, (folder / "stdout").read_text()


def numeric(value):
    return isinstance(value, (int, float)) and math.isfinite(value) and value >= 0


def task_argv(root, phase, test, seed):
    if phase in ("calls", "split-calls"):
        known = {f"{name}{threads}": (name, threads) for name, threads in CALLS}
        name, threads = known[test]
        executable = "bundle/bin/calls" if phase == "calls" else "diagnosis/bin/split-calls"
        return [str(root / executable), name, str(threads), str(seed)]
    if phase == "programs" and test == "malloc-large":
        return [str(root / "bundle/bin/malloc-large")]
    if phase == "split-large" and test == "malloc-large":
        # Match the upstream program's fixed mt19937 seed, not the call seed.
        return [str(root / "diagnosis/bin/split-large"), "42"]
    raise ValueError("unknown workload")


def grid(rounds):
    return {(phase, r, test, profile)
            for phase, tests, profiles in (
                ("calls", CALL_NAMES, PROFILES), ("programs", ("malloc-large",), PROFILES),
                ("split-calls", CALL_NAMES, TRACE_PROFILES),
                ("split-large", ("malloc-large",), TRACE_PROFILES))
            for r in range(1, rounds + 1) for test in tests for profile in profiles}


def parse_payload(phase, stdout, traced=False, iterations=2000, seed=42):
    if phase == "programs":
        if stdout.strip():
            raise ValueError("unexpected output from fixed malloc-large")
        return None
    data = json.loads(stdout)
    if phase == "calls":
        return parse_calls(stdout)
    if phase == "split-calls":
        base = {k: data[k] for k in ("allocation_rate", "elapsed_s", "malloc_count",
                                    "free_count", "malloc_ns", "free_ns")}
        parse_calls(json.dumps(base))
        if data["diagnostic"] is not True or data["event_getter"] is not traced:
            raise ValueError("wrong split-call instrumentation")
        count = data["malloc_count"]
        if data["alloc_only_count"] != count or data["write_only_count"] != count:
            raise ValueError("split allocation counts do not partition calls")
        for key in ("alloc_only_ns", "write_only_ns"):
            values = data[key]
            if len(values) != 3 or any(not numeric(x) for x in values) or values != sorted(values):
                raise ValueError("invalid split-call quantiles")
        times = data["phase_ns"]
        if (set(times) != {"allocation", "writes", "malloc_and_writes", "free"}
                or any(not numeric(x) for x in times.values())
                or times["allocation"] + times["writes"] != times["malloc_and_writes"]):
            raise ValueError("invalid split-call phase accounting")
        if len(data["events"]) != 32:
            raise ValueError("incomplete split-call event grid")
        for fn in ("malloc", "free"):
            totals = data[fn + "_tail_total_calls"]
            if (len(totals) != 3 or totals != sorted(totals, reverse=True)
                    or any(not isinstance(x, int) or not 0 < x <= data[fn + "_count"] for x in totals)):
                raise ValueError("invalid observed tail population")
        masks = {"malloc": 0, "free": 0}
        for bit, event in enumerate(data["events"]):
            if event["bit"] != bit:
                raise ValueError("wrong diagnostic event order")
            for fn in ("malloc", "free"):
                total = event[fn + "_calls"]
                tails = event[fn + "_tail_calls"]
                if (not isinstance(total, int) or not 0 <= total <= data[fn + "_count"]
                        or len(tails) != 3 or any(not isinstance(x, int) or not 0 <= x <= min(total, denominator)
                                                 for x, denominator in zip(tails, data[fn + "_tail_total_calls"]))
                        or tails != sorted(tails, reverse=True)):
                    raise ValueError("invalid trace event count or tail")
                if not traced and total != 0:
                    raise ValueError("trace events in an uninstrumented library")
                if bit >= len(EVENT_NAMES) and total != 0:
                    raise ValueError("unknown trace event")
                if total:
                    masks[fn] |= 1 << bit
        if any(data[fn + "_event_mask"] != mask for fn, mask in masks.items()):
            raise ValueError("trace mask differs from per-event counts")
        return data
    if phase == "split-large":
        if (data["kind"] != "split-large" or data["diagnostic"] is not True
                or data["iterations"] != iterations or data["seed"] != seed
                or data["allocation_count"] != iterations
                or not 0 <= data["free_count"] <= iterations
                or data["event_getter"] is not traced):
            raise ValueError("wrong split-large work or instrumentation")
        if not iterations * (5 << 20) <= data["bytes_written"] <= iterations * (25 << 20):
            raise ValueError("split-large did not report all payload bytes")
        if set(data["phases"]) != {"allocation", "writes", "old_free"}:
            raise ValueError("incomplete split-large phases")
        total = 0
        for item in data["phases"].values():
            if item["count"] != iterations or not numeric(item["total_ns"]) or not numeric(item["minor_faults"]):
                raise ValueError("invalid split-large phase")
            total += item["total_ns"]
            if len(item["event_calls"]) != 32 or any(not isinstance(x, int) or not 0 <= x <= iterations
                                                     for x in item["event_calls"]):
                raise ValueError("invalid split-large event counts")
            if not traced and (item["event_mask"] or any(item["event_calls"])):
                raise ValueError("unexpected split-large trace events")
            if (any(item["event_calls"][len(EVENT_NAMES):])
                    or item["event_mask"] != sum(1 << bit for bit, n in enumerate(item["event_calls"]) if n)):
                raise ValueError("invalid split-large event mask")
            if len(item["quantiles_ns"]) != 3:
                raise ValueError("incomplete split-large quantiles")
            for count, value in zip((1000, 10000, 100000), item["quantiles_ns"]):
                if (value is None) != (iterations < count) or (value is not None and not numeric(value)):
                    raise ValueError("unsupported or invalid split-large tail")
        if (total != data["phase_ns"] or data["phase_ns"] + data["unmeasured_loop_ns"] != data["total_ns"]
                or not numeric(data["unmeasured_loop_ns"]) or data["total_ns"] <= 0):
            raise ValueError("invalid split-large total accounting")
        return data
    raise ValueError("unknown result phase")

# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Fixed competitor suite. Run only on GitHub, one allocator at a time.

Each invocation keeps stdout, stderr, launcher output, argv and exit status.
The common loader/runtime and the provider verifier apply to every profile.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import random
import re
import signal
import subprocess
import time

from contract import BASELINE, validate_fixed_files, validate_manifest, validate_usage

PROFILES = ("glibc", "glibc-same", "glibc-trim", "google", "google-bg",
            "jemalloc", "mimalloc", "hymalloc-1", "hymalloc-5")
CALLS = (("tiny", 1), ("tiny", 4), ("mix", 1), ("mix", 4),
         ("burst", 1), ("burst", 4), ("peak", 1), ("peak", 4),
         ("cross", 4), ("large", 1), ("large", 4))
OWN_TIME = {
    "larsonN": r"Throughput =\s*([\d.]+) operations per second",
    "larsonN-sized": r"Throughput =\s*([\d.]+) operations per second",
    "xmalloc-testN": r"free/sec:\s*([\d.]+) M",
    "rptestN": r"(\d+) memory ops/CPU second",
}


def programs(bundle):
    b = bundle / "bin"
    data = bundle / "input"
    return {
        "cfrac": [str(b / "cfrac"), "17545186520507317056371138836327483792789528"],
        "espresso": [str(b / "espresso"), str(data / "largest.espresso")],
        "barnes": [str(b / "barnes")],
        "larsonN": [str(b / "larson"), "5", "8", "1000", "5000", "100", "4141", "4"],
        "larsonN-sized": [str(b / "larson-sized"), "5", "8", "1000", "5000", "100", "4141", "4"],
        "alloc-test1": [str(b / "alloc-test"), "1"],
        "alloc-testN": [str(b / "alloc-test"), "4"],
        "xmalloc-testN": [str(b / "xmalloc-test"), "-w", "4", "-t", "5", "-s", "64"],
        "cache-scratch1": [str(b / "cache-scratch"), "1", "1000", "1", "2000000", "4"],
        "cache-scratchN": [str(b / "cache-scratch"), "4", "1000", "1", "2000000", "4"],
        "cache-thrash1": [str(b / "cache-thrash"), "1", "1000", "1", "2000000", "4"],
        "cache-thrashN": [str(b / "cache-thrash"), "4", "1000", "1", "2000000", "4"],
        "malloc-large": [str(b / "malloc-large")],
        "mstressN": [str(b / "mstress"), "4", "50", "25"],
        "rptestN": [str(b / "rptest"), "4", "0", "1", "2", "500", "1000", "100", "8", "16000"],
    }


def parse_reported(test, stdout):
    matches = re.findall(OWN_TIME[test], stdout)
    if len(matches) != 1 or not math.isfinite(float(matches[0])) or float(matches[0]) <= 0:
        raise ValueError(f"missing program result: {test}")
    return float(matches[0]) * (1e6 if test == "xmalloc-testN" else 1)


def verify_bundle(bundle):
    manifest = json.loads((bundle / "manifest.json").read_text())
    validate_manifest(manifest)
    for name, expected in manifest["sha256"].items():
        path = bundle / name
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
        if actual != expected:
            raise ValueError(f"bundle hash mismatch: {name}")
    validate_fixed_files(manifest, (bundle / "metadata/fixed-manifest.json").read_bytes())
    return manifest


def environment(bundle, profile):
    if profile not in PROFILES:
        raise ValueError(f"unknown profile: {profile}")
    provider = (bundle / "runtime/libc.so.6" if profile.startswith("glibc")
                else bundle / "lib" / {
                    "google": "libgoogle_tcmalloc.so",
                    "google-bg": "libgoogle_tcmalloc.so",
                    "jemalloc": "libjemalloc.so",
                    "mimalloc": "libmimalloc.so",
                    "hymalloc-1": "libhymalloc.so",
                    "hymalloc-5": "libhymalloc.so",
                }[profile])
    preload = str(bundle / "lib/verify.so")
    if not profile.startswith("glibc"):
        preload += ":" + str(provider)
    env = {
        "PATH": os.defpath, "LANG": "C", "LC_ALL": "C",
        "LD_PRELOAD": preload,
        # Google's own rseq area must be able to register. Every profile has
        # the same glibc setting, and both Google modes must prove per-CPU use.
        "GLIBC_TUNABLES": "glibc.pthread.rseq=0",
        "BENCH_PROFILE": profile,
        "BENCH_PROVIDER": str(provider),
        "BENCH_LIBC": str(bundle / "runtime/libc.so.6"),
        "BENCH_COUNTS": "1",
    }
    if profile.startswith("hymalloc-"):
        budget = "10" if profile == "hymalloc-1" else "50"
        env["GLIBC_TUNABLES"] += ":glibc.malloc.trim_overhead=" + budget
        env["HYMALLOC_VERBOSE"] = "1"
    return env


def parse_verification(stderr, profile):
    if "ERROR: ld.so" in stderr or "BENCH_VERIFY_ERROR" in stderr:
        raise ValueError(f"loader/provider error for {profile}")
    lines = re.findall(r"^BENCH_VERIFY (.+)$", stderr, re.M)
    finished = re.findall(r"^BENCH_FINISH (.+)$", stderr, re.M)
    if len(lines) != 1 or len(finished) != 1:
        raise ValueError(f"missing or duplicate verification for {profile}")
    fields = dict(token.split("=", 1) for token in lines[0].split())
    end = dict(token.split("=", 1) for token in finished[0].split())
    if fields["profile"] != profile or fields["libc"] != "2.44" or end["profile"] != profile:
        raise ValueError(f"wrong verification for {profile}")
    if fields["background"] != str(int(profile in ("google-bg", "glibc-trim"))):
        raise ValueError(f"wrong maintenance mode for {profile}")
    if profile.startswith("google"):
        if fields["per_cpu"] != "1" or int(fields["short_ns"]) <= 0 or int(fields["long_ns"]) <= 0:
            raise ValueError("Google fast mode or getters unavailable")
    if profile.startswith("hymalloc-"):
        banners = re.findall(r"^hymalloc (.+)$", stderr, re.M)
        version = re.escape(BASELINE["hymalloc"]["version"])
        budget = "1.0" if profile == "hymalloc-1" else "5.0"
        expected = (version + r" by Hungyu Lin <dennylin0707@gmail\.com>, "
                    r"https://github\.com/Denny-Lin/hymalloc: release budget "
                    + re.escape(budget) + "%")
        if len(banners) != 1 or re.fullmatch(expected, banners[0]) is None:
            raise ValueError("wrong or missing actual hymalloc version/budget")
        fields["hymalloc_version"] = BASELINE["hymalloc"]["version"]
        fields["hymalloc_budget_percent"] = budget
    fields["trims"] = int(end["trims"])
    return fields


def capture(argv, env, timeout):
    proc = subprocess.Popen(argv, env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True, start_new_session=True)
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        stdout, stderr = proc.communicate()
        return 124, stdout, stderr
    return proc.returncode, stdout, stderr


def command_line(bundle, manifest, directory, argv, test):
    stdout_file = directory / "stdout"
    stderr_file = directory / "stderr"
    stdin_file = str(bundle / "input/barnes") if test == "barnes" else "/dev/null"
    loader = str(bundle / manifest["loader"])
    library_path = str(bundle / "runtime") + ":" + str(bundle / "lib")
    # The host's libstdc++ and libgcc may be needed. They use the already
    # loaded fixed libc, whose identity is checked inside every process.
    library_path += ":" + manifest["system_library_path"]
    return [str(bundle / "bin/measure"), stdin_file, str(stdout_file),
            str(stderr_file), loader, "--inhibit-cache", "--library-path",
            library_path, *argv]


def validate_planned_invocation(row, plan, manifest):
    bundle, out = Path(plan["bundle_root"]), Path(plan["out_root"])
    if not bundle.is_absolute() or not out.is_absolute():
        raise ValueError("missing absolute execution roots")
    if row["phase"] == "calls":
        commands = {f"{mode}{n}": [str(bundle / "bin/calls"), mode, str(n),
                                 str(plan["seed"] * 1000 + row["round"])]
                    for mode, n in CALLS}
    else:
        commands = programs(bundle)
    directory = out / row["raw"]
    expected = command_line(bundle, manifest, directory, commands[row["test"]], row["test"])
    if row["argv"] != expected or row["environment"] != environment(bundle, row["profile"]):
        raise ValueError("invocation differs from planned workload or configuration")


def invoke(bundle, out, manifest, profile, argv, phase, test, round_id,
           timeout=600, override=None):
    directory = out / "raw" / phase / f"{round_id:02d}" / test / profile
    directory.mkdir(parents=True, exist_ok=False)
    stdout_file = directory / "stdout"
    stderr_file = directory / "stderr"
    command = command_line(bundle, manifest, directory, argv, test)
    env = environment(bundle, profile)
    if override:
        env.update(override)
    started = time.time()
    status, launcher_out, launcher_err = capture(command, env, timeout)
    (directory / "launcher.stdout").write_text(launcher_out)
    (directory / "launcher.stderr").write_text(launcher_err)
    record = {"phase": phase, "test": test, "round": round_id, "profile": profile,
              "argv": command, "environment": env, "started_unix": started,
              "launcher_status": status, "raw": str(directory.relative_to(out))}
    (directory / "invocation.json").write_text(json.dumps(record, indent=2) + "\n")
    if status != 0:
        raise ValueError(f"launcher failed ({status}): {directory}")
    usage = json.loads(launcher_out)
    validate_usage(usage)
    if usage["wait_status"] != 0:
        raise ValueError(f"program failed ({usage['wait_status']}): {directory}")
    if any(not math.isfinite(usage[k]) or usage[k] <= 0
           for k in ("elapsed_s", "max_rss_kb")) or usage["cpu_s"] < 0:
        raise ValueError(f"invalid usage: {directory}")
    stdout, stderr = stdout_file.read_text(), stderr_file.read_text()
    verification = parse_verification(stderr, profile)
    record.update(usage, verification=verification)
    return record, stdout


def parse_calls(stdout):
    data = json.loads(stdout)
    expected = {"allocation_rate", "elapsed_s", "malloc_count", "free_count",
                "malloc_ns", "free_ns"}
    if set(data) != expected:
        raise ValueError("wrong calls result fields")
    if any(not isinstance(data[k], int) or data[k] <= 0
           for k in ("malloc_count", "free_count")):
        raise ValueError("invalid calls sample counts")
    if any(not math.isfinite(data[k]) or data[k] <= 0
           for k in ("allocation_rate", "elapsed_s")):
        raise ValueError("invalid calls rate or duration")
    if not math.isclose(data["allocation_rate"],
                        data["malloc_count"] / data["elapsed_s"], rel_tol=1e-6):
        raise ValueError("inconsistent calls rate")
    for key in ("malloc_ns", "free_ns"):
        values = data[key]
        if len(values) != 3 or any(not math.isfinite(x) or x < 0 for x in values):
            raise ValueError("invalid calls quantiles")
        if values != sorted(values):
            raise ValueError("unsorted calls quantiles")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--rounds", type=int, default=12)
    parser.add_argument("--seed", type=int, required=True)
    args = parser.parse_args()
    if args.rounds < 2 or args.rounds % 2:
        parser.error("rounds must be positive random/reverse pairs")
    bundle, out = args.bundle.resolve(), args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if (out / "results.jsonl").exists():
        raise ValueError("results already exist")
    manifest = verify_bundle(bundle)
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (out / "fixed-manifest.json").write_bytes((bundle / "metadata/fixed-manifest.json").read_bytes())
    plan = {"schema": 1, "rounds": args.rounds, "seed": args.seed,
            "bundle_root": str(bundle), "out_root": str(out),
            "profiles": list(PROFILES), "programs": list(programs(bundle)),
            "calls": [f"{mode}{threads}" for mode, threads in CALLS]}
    (out / "plan.json").write_text(json.dumps(plan, indent=2) + "\n")
    rng = random.Random(args.seed)
    order = {}
    with (out / "results.jsonl").open("x") as results:
        def save(record):
            results.write(json.dumps(record, sort_keys=True) + "\n")
            results.flush()

        for profile in PROFILES:
            for test in ("cfrac", "espresso", "barnes"):
                record, _ = invoke(bundle, out, manifest, profile,
                                   programs(bundle)[test], "warmup", test, 0)
                save(record)
        for phase in ("programs", "calls"):
            loads = programs(bundle) if phase == "programs" else {
                f"{mode}{threads}": [str(bundle / "bin/calls"), mode, str(threads)]
                for mode, threads in CALLS}
            for round_id in range(1, args.rounds + 1):
                for test, argv in loads.items():
                    key = phase, test
                    order[key] = (rng.sample(list(PROFILES), len(PROFILES))
                                  if round_id % 2 else order[key][::-1])
                    for position, profile in enumerate(order[key]):
                        command = argv + [str(args.seed * 1000 + round_id)] if phase == "calls" else argv
                        record, stdout = invoke(bundle, out, manifest, profile,
                                                command, phase, test, round_id)
                        record["position"] = position
                        if phase == "calls":
                            record["calls"] = parse_calls(stdout)
                        elif test in OWN_TIME:
                            record["reported_value"] = parse_reported(test, stdout)
                        save(record)
                print(f"{phase} round {round_id}/{args.rounds} complete", flush=True)
    (out / "complete.json").write_text(json.dumps({"schema": 1, "complete": True}) + "\n")


if __name__ == "__main__":
    main()

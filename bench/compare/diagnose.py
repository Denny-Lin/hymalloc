# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GitHub-only backtrace of a failed positive check, never a measurement."""
import json
import os
from pathlib import Path
import sys

from run import capture


def main():
    out = Path(sys.argv[1]).resolve()
    for path in sorted((out / "raw/check").rglob("invocation.json")):
        record = json.loads(path.read_text())
        usage_file = path.parent / "launcher.stdout"
        try:
            usage = json.loads(usage_file.read_text())
        except (OSError, ValueError):
            continue
        if record["launcher_status"] != 0 or usage["wait_status"] == 0:
            continue
        # The first four arguments are our static measurement parent and its
        # three I/O paths. Debug the actual loader/program, not that parent.
        argv = record["argv"][4:]
        if not argv:
            raise ValueError("missing failed program")
        command = ["gdb", "--quiet", "--batch", "--nx", "--nh",
                   "-ex", "set pagination off",
                   "-ex", "set debuginfod enabled off",
                   "-ex", "set disable-randomization off",
                   "-ex", "set startup-with-shell off"]
        runtime = Path(argv[0]).parent
        command += ["-ex", "add-auto-load-safe-path " + str(runtime / "libthread_db.so.1"),
                    "-ex", "set libthread-db-search-path " + str(runtime),
                    "-ex", "set $bench_program_path = " + json.dumps(argv[4])]
        for key, value in record["environment"].items():
            if "\n" in key + value or "\r" in key + value:
                raise ValueError("invalid diagnostic environment")
            command += ["-ex", f"set environment {key} {value}"]
        command += ["-ex", "run", "-ex", "p $_siginfo",
                    "-ex", "source " + str(Path(__file__).with_name("rseq_gdb.py").resolve()),
                    "-ex", "info registers", "-ex", "x/12i $pc-16",
                    "-ex", "info sharedlibrary", "-ex", "info proc mappings",
                    "-ex", "thread apply all bt full",
                    "--args", *argv]
        # Preload applies only to the inferior. It must never interpose GDB.
        env = os.environ.copy()
        for key in ("LD_PRELOAD", "LD_LIBRARY_PATH", "GLIBC_TUNABLES"):
            env.pop(key, None)
        status, stdout, stderr = capture(command, env, 120)
        (out / "diagnostic.txt").write_text(stdout + "\n" + stderr)
        (out / "diagnostic.json").write_text(json.dumps({
            "failed_invocation": str(path), "command": command,
            "debugger_status": status,
        }, indent=2) + "\n")
        print("Saved backtrace for", record["profile"], record["test"],
              "debugger status", status, flush=True)
        return
    print("No failed positive program available for a backtrace", flush=True)


if __name__ == "__main__":
    main()

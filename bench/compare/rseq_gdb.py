# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Read stopped workers' kernel rseq registrations from GDB, not the inferior."""
import ctypes
import json
from pathlib import Path
import sys

import gdb


class RseqConfiguration(ctypes.Structure):
    _fields_ = [("pointer", ctypes.c_uint64), ("size", ctypes.c_uint32),
                ("signature", ctypes.c_uint32), ("flags", ctypes.c_uint32),
                ("pad", ctypes.c_uint32)]


def area(inferior, address):
    data = bytes(inferior.read_memory(address, 32))
    result = {"address": hex(address), "bytes": data.hex(),
              "cpu_id_start": int.from_bytes(data[:4], sys.byteorder),
              "cpu_id": int.from_bytes(data[4:8], sys.byteorder),
              "rseq_cs": hex(int.from_bytes(data[8:16], sys.byteorder)),
              "flags": int.from_bytes(data[16:20], sys.byteorder)}
    cs = int.from_bytes(data[8:16], sys.byteorder)
    if cs:
        try:
            desc = bytes(inferior.read_memory(cs, 32))
            result["descriptor"] = {
                "bytes": desc.hex(),
                "version": int.from_bytes(desc[:4], sys.byteorder),
                "flags": int.from_bytes(desc[4:8], sys.byteorder),
                "start": hex(int.from_bytes(desc[8:16], sys.byteorder)),
                "post_commit_offset": int.from_bytes(desc[16:24], sys.byteorder),
                "abort": hex(int.from_bytes(desc[24:32], sys.byteorder)),
            }
            abort = int.from_bytes(desc[24:32], sys.byteorder)
            if abort >= 4:
                result["abort_signature"] = bytes(inferior.read_memory(abort - 4, 4)).hex()
        except gdb.error as error:
            result["descriptor_error"] = str(error)
    return result


def main():
    inferior = gdb.selected_inferior()
    if not inferior.pid:
        print("RSEQ_DIAGNOSTIC no live inferior")
        return
    program = gdb.parse_and_eval("$bench_program_path").string()
    try:
        # The inferior was started through ld.so, so add the actual PIE's
        # symbols at its mapping bias before asking GDB to unwind workers.
        for line in Path(f"/proc/{inferior.pid}/maps").read_text().splitlines():
            fields = line.split(maxsplit=5)
            if len(fields) == 6 and fields[5] == program and int(fields[2], 16) == 0:
                with open(program, "rb") as source:
                    header = source.read(20)
                byteorder = "little" if header[5] == 1 else "big"
                bias = (int(fields[0].split("-")[0], 16)
                        if int.from_bytes(header[16:18], byteorder) == 3 else 0)
                gdb.execute("add-symbol-file " + json.dumps(program) + " -o " + hex(bias))
                break
    except (OSError, gdb.error) as error:
        print("RSEQ_DIAGNOSTIC symbol loading:", error)

    ptrace = ctypes.CDLL(None, use_errno=True).ptrace
    ptrace.restype = ctypes.c_long
    ptrace.argtypes = [ctypes.c_uint, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p]
    original = gdb.selected_thread()
    try:
        for thread in inferior.threads():
            thread.switch()
            tid = thread.ptid[1] or thread.ptid[0]
            config = RseqConfiguration()
            ctypes.set_errno(0)
            # PTRACE_GET_RSEQ_CONFIGURATION takes the output size as addr.
            status = ptrace(0x420F, tid, ctypes.sizeof(config), ctypes.byref(config))
            item = {"tid": tid, "ptrace_status": status, "errno": ctypes.get_errno()}
            if status >= 0:
                item["registration"] = {"pointer": hex(config.pointer), "size": config.size,
                                        "signature": hex(config.signature), "flags": config.flags}
                if config.pointer:
                    try:
                        item["kernel_area"] = area(inferior, config.pointer)
                    except gdb.error as error:
                        item["kernel_area_error"] = str(error)
            for name, expression in (("google_pointer", "(void *)&__rseq_abi"),
                                     ("glibc_size", "(unsigned int)__rseq_size"),
                                     ("glibc_offset", "(long)__rseq_offset"),
                                     ("tpidr", "$tpidr"), ("fs_base", "$fs_base")):
                try:
                    item[name] = int(gdb.parse_and_eval(expression))
                except (gdb.error, TypeError) as error:
                    item[name + "_error"] = str(error)
            tp = item.get("tpidr", item.get("fs_base"))
            if tp is not None and "glibc_offset" in item:
                try:
                    item["glibc_area"] = area(inferior, tp + item["glibc_offset"])
                except gdb.error as error:
                    item["glibc_area_error"] = str(error)
            print("RSEQ_DIAGNOSTIC " + json.dumps(item, sort_keys=True))
    finally:
        if original is not None:
            original.switch()


main()

#!/usr/bin/env python3
"""H-OPT's ARM (SHADER-SYSTEM-1 stage 8, OPEN CALL 5): A MEASURING ARM, built once, measured once, reverted by a new commit.

Each offline ray-tier module (a glslang `-x --vn` header) through `spirv-opt -O --target-env=vulkan1.2`; the optimised
words replace the header's ONLY if `spirv-val --relax-block-layout --target-env vulkan1.2` passes them, else the original
is kept and named. One line per module on stdout.
Run: SpvOptArm.py [--dry] <header_spv.h>...   (--dry: report only, write nothing)
"""
import os
import re
import struct
import subprocess
import sys
import tempfile

HEAD = re.compile(r"^(.*?=\s*\{)(.*?)(\}\s*;\s*)$", re.S)


def one(path, dry):
    text = open(path).read()
    m = HEAD.match(text)
    words = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{8})", m.group(2))] if m else []
    name = os.path.basename(path)
    if not words or words[0] != 0x07230203:
        return "SpvOptArm: KEPT %s (not a SPIR-V header)" % name
    with tempfile.TemporaryDirectory() as d:
        src, dst = os.path.join(d, "in.spv"), os.path.join(d, "out.spv")
        with open(src, "wb") as f:
            f.write(struct.pack("<%dI" % len(words), *words))
        o = subprocess.run(["spirv-opt", "-O", "--target-env=vulkan1.2", src, "-o", dst], capture_output=True, text=True)
        if o.returncode != 0:
            return "SpvOptArm: KEPT %s (spirv-opt FAIL: %s)" % (name, (o.stderr.strip().splitlines() or ["?"])[0])
        v = subprocess.run(["spirv-val", "--relax-block-layout", "--target-env", "vulkan1.2", dst],
                           capture_output=True, text=True)
        if v.returncode != 0:
            return "SpvOptArm: KEPT %s (INVALID: %s)" % (name, (v.stderr.strip().splitlines() or ["?"])[0])
        data = open(dst, "rb").read()
    opt = struct.unpack("<%dI" % (len(data) // 4), data)
    if not dry:
        rows = [",".join("0x%08x" % w for w in opt[i:i + 8]) for i in range(0, len(opt), 8)]
        with open(path, "w") as f:
            f.write(m.group(1) + "\n\t" + ",\n\t".join(rows) + "\n" + m.group(3))
    return "SpvOptArm: OPTIMISED %s %d -> %d words" % (name, len(words), len(opt))


def main():
    args = sys.argv[1:]
    dry = bool(args) and args[0] == "--dry"
    for p in args[1:] if dry else args:
        print(one(p, dry), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Build "Big Memory.dsk", a floppy with the application in bigmemory.s.

Needs m68k-elf-as, m68k-elf-ld and m68k-elf-objcopy (brew install m68k-elf-binutils), and
hfsutils.
"""

import binascii
import os
import pathlib
import struct
import subprocess
import tempfile

HERE = pathlib.Path(__file__).parent
NAME = b"Big Memory"
PARTITION = 6 * 1024 * 1024
BELOW_A5 = 256  # QuickDraw's globals


def assemble():
    with tempfile.TemporaryDirectory() as d:
        o, elf, raw = (f"{d}/{x}" for x in ("a.o", "a.elf", "a.bin"))
        subprocess.run(["m68k-elf-as", "-m68000", "--register-prefix-optional", "-o", o, HERE / "bigmemory.s"],
                       check=True)
        subprocess.run(["m68k-elf-ld", "-Ttext=0", "-e", "0", "-o", elf, o], check=True)
        subprocess.run(["m68k-elf-objcopy", "-O", "binary", "-j", ".text", elf, raw], check=True)
        return pathlib.Path(raw).read_bytes()


def resource_fork(resources):
    """A resource fork from (type, id, data)."""
    body, types, refs = b"", b"", b""
    kinds = sorted({r[0] for r in resources})
    for kind in kinds:
        own = [r for r in resources if r[0] == kind]
        types += struct.pack(">4sHH", kind, len(own) - 1, 2 + 8 * len(kinds) + len(refs))
        for _, rid, data in own:
            refs += struct.pack(">hhII", rid, -1, len(body), 0)
            body += struct.pack(">I", len(data)) + data
    types = struct.pack(">H", len(kinds) - 1) + types
    rmap = struct.pack(">IHHHH", 0, 0, 0, 28, 28 + len(types) + len(refs)) + types + refs
    head = struct.pack(">IIII", 256, 256 + len(body), len(body), 16 + len(rmap))
    return head + bytes(240) + body + head + rmap


def main():
    code0 = struct.pack(">IIIIHHHH", 40, BELOW_A5, 8, 32, 0, 0x3F3C, 1, 0xA9F0)
    size = struct.pack(">HII", 0x5880, PARTITION, PARTITION)  # 32-bit clean
    fork = resource_fork([(b"CODE", 0, code0), (b"CODE", 1, assemble()), (b"SIZE", -1, size)])
    h = bytearray(128)
    h[1] = len(NAME)
    h[2:2 + len(NAME)] = NAME
    h[65:73] = b"APPLBigM"
    h[87:91] = struct.pack(">I", len(fork))
    h[122:124] = b"\x81\x81"  # MacBinary II
    h[124:126] = struct.pack(">H", binascii.crc_hqx(bytes(h[:124]), 0))
    out = HERE / (NAME.decode() + ".dsk")
    out.write_bytes(bytes(800 * 1024))
    with tempfile.TemporaryDirectory() as d:
        app = pathlib.Path(d) / "app.bin"
        app.write_bytes(bytes(h) + fork + bytes(-len(fork) % 128))
        env = dict(os.environ, HOME=d)  # for these processes only: hfsutils keeps its state there
        for command in ["hformat", "-l", "Big Disk", out], ["hcopy", "-m", app, ":"], ["humount"]:
            subprocess.run(command, env=env, check=True, stdout=subprocess.DEVNULL)
    print(f"{out}: {len(fork)} bytes of resources")


if __name__ == "__main__":
    main()

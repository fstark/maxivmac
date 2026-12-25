#!/usr/bin/env python3
"""Build "maxivmac Ethernet.bin", the extension in ethernet.s, as a MacBinary file.

Needs m68k-elf-as, m68k-elf-ld and m68k-elf-objcopy (brew install m68k-elf-binutils).
Copy it to a disk with: hcopy -m "maxivmac Ethernet.bin" ":System Folder:Extensions:"
"""

import binascii
import pathlib
import struct
import subprocess
import tempfile

HERE = pathlib.Path(__file__).parent
NAME = b"maxivmac Ethernet"


def assemble():
    with tempfile.TemporaryDirectory() as d:
        o, elf, raw = (f"{d}/{x}" for x in ("a.o", "a.elf", "a.bin"))
        subprocess.run(["m68k-elf-as", "-m68000", "--register-prefix-optional", "-o", o, HERE / "ethernet.s"], check=True)
        subprocess.run(["m68k-elf-ld", "-Ttext=0", "-o", elf, o], check=True)
        subprocess.run(["m68k-elf-objcopy", "-O", "binary", "-j", ".text", elf, raw], check=True)
        return pathlib.Path(raw).read_bytes()


def resource_fork(rtype, rid, attrs, data):
    """A resource fork with one resource."""
    body = struct.pack(">I", len(data)) + data
    types = struct.pack(">H4sHH", 0, rtype, 0, 10)
    ref = struct.pack(">hhI I", rid, -1, attrs << 24, 0)
    rmap = bytes(16) + struct.pack(">IHHHH", 0, 0, 0, 28, 28 + len(types) + len(ref)) + types + ref
    head = struct.pack(">IIII", 256, 256 + len(body), len(body), len(rmap))
    return head + bytes(240) + body + head + rmap[16:]


def main():
    code = assemble()
    fork = resource_fork(b"INIT", 128, 0x50, code)  # in the system heap, locked
    h = bytearray(128)
    h[1] = len(NAME)
    h[2:2 + len(NAME)] = NAME
    h[65:73] = b"INITMaXE"
    h[87:91] = struct.pack(">I", len(fork))
    h[122:124] = b"\x81\x81"  # MacBinary II
    h[124:126] = struct.pack(">H", binascii.crc_hqx(bytes(h[:124]), 0))
    out = HERE / (NAME.decode() + ".bin")
    out.write_bytes(bytes(h) + fork + bytes(-len(fork) % 128))
    print(f"{out}: {len(code)} bytes of code")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): the running PC build's guest memory read from outside (ReadProcessMemory; read only, no
debugger, no write): where a value is kept and what is around it, without a build or a log line.

    python tools/guest_mem.py find  HEX [HEX ...]    every aligned big-endian word equal to a value (guest addresses)
    python tools/guest_mem.py dump  ADDR [BYTES]     words and the strings their values point at
    python tools/guest_mem.py str   ADDR             the C string at a guest address

The process: --pid N, else the one renut.exe running. The guest's virtual base: --base HEX (the log's "Guest memory
arena mapped: virtual base"), 0x100000000 by default. Only committed, readable pages are read.
"""
import ctypes
import ctypes.wintypes as wt
import struct
import subprocess
import sys

PROCESS_VM_READ, PROCESS_QUERY_INFORMATION = 0x10, 0x400
MEM_COMMIT = 0x1000
READABLE = {0x02, 0x04, 0x08, 0x20, 0x40, 0x80}  # READONLY, READWRITE, WRITECOPY, EXECUTE_READ, _READWRITE, _WRITECOPY


class MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_uint64), ('AllocationBase', ctypes.c_uint64), ('AllocationProtect', wt.DWORD),
                ('__a', wt.DWORD), ('RegionSize', ctypes.c_uint64), ('State', wt.DWORD), ('Protect', wt.DWORD),
                ('Type', wt.DWORD), ('__b', wt.DWORD)]


k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]


def arg(args, name, default):
    if name in args:
        i = args.index(name)
        v = args[i + 1]
        del args[i:i + 2]
        return v
    return default


def renut_pid():
    out = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq renut.exe', '/FO', 'CSV', '/NH'], capture_output=True,
                         text=True).stdout
    pids = [int(line.split('","')[1]) for line in out.splitlines() if line.startswith('"renut.exe"')]
    if len(pids) != 1:
        sys.exit('renut.exe processes running: %d (pass --pid)' % len(pids))
    return pids[0]


class Guest:
    def __init__(self, pid, base):
        self.h = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, False, pid)
        if not self.h:
            sys.exit('OpenProcess failed: %d' % ctypes.get_last_error())
        self.base = base

    def read(self, va, size):
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t(0)
        if not k32.ReadProcessMemory(self.h, self.base + va, buf, size, ctypes.byref(got)):
            return None
        return buf.raw[:got.value]

    def regions(self):
        addr, end = self.base, self.base + (1 << 32)
        mbi = MBI()
        while addr < end and k32.VirtualQueryEx(self.h, addr, ctypes.byref(mbi), ctypes.sizeof(mbi)):
            size = mbi.RegionSize
            if mbi.State == MEM_COMMIT and (mbi.Protect & 0xFF) in READABLE and not (mbi.Protect & 0x100):
                yield mbi.BaseAddress - self.base, min(size, end - mbi.BaseAddress)
            addr = mbi.BaseAddress + size

    def cstr(self, va, limit=96):
        b = self.read(va, limit)
        if not b:
            return None
        s = b.split(b'\0')[0]
        return s.decode('latin1') if len(s) >= 3 and all(32 <= c < 127 for c in s) else None


def main():
    args = sys.argv[1:]
    base = int(arg(args, '--base', '0x100000000'), 16)
    pid = int(arg(args, '--pid', '0')) or renut_pid()
    g = Guest(pid, base)
    cmd, rest = args[0], args[1:]
    if cmd == 'find':
        want = [struct.pack('>I', int(v, 16)) for v in rest]
        for va, size in g.regions():
            for off in range(0, size, 1 << 22):
                chunk = g.read(va + off, min(1 << 22, size - off))
                if not chunk:
                    continue
                for w in want:
                    i = chunk.find(w)
                    while i != -1:
                        if i % 4 == 0:
                            print('%s at %08X' % (w.hex().upper(), va + off + i), flush=True)
                        i = chunk.find(w, i + 1)
    elif cmd == 'dump':
        va = int(rest[0], 16)
        size = int(rest[1], 16) if len(rest) > 1 else 0x80
        b = g.read(va, size) or b''
        for i in range(0, len(b) - 3, 4):
            v = struct.unpack('>I', b[i:i + 4])[0]
            s = g.cstr(v) if 0x10000 < v < 0xF0000000 else None
            f = struct.unpack('>f', b[i:i + 4])[0]
            print('%08X: %08X  %-14.6g %s' % (va + i, v, f, ('-> "%s"' % s) if s else ''))
    elif cmd == 'str':
        print(g.cstr(int(rest[0], 16), 256))
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()

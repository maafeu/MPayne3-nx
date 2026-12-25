#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): where a running renut.exe's threads spend their time, by sampling their stacks.

tools/pc_thread_stacks.py takes one snapshot; this one loads the symbols once and takes --count snapshots --every
seconds apart. Each thread is suspended only while its stack is walked (raw addresses); the names are looked up
after it is resumed, once per address. Per thread (named by SetThreadDescription when the runtime set one), it lists
the commonest places: the leaf function, and the first two guest functions (sub_8xxxxxxx) on the stack, which say
which game code is waiting or running there. Read-only for the process apart from the short suspensions.

  python tools/pc_stack_sample.py [--pid N] [--count 40] [--every 0.5] [--frames 48] [--top 8] [--out FILE]
"""
import argparse
import collections
import ctypes
import ctypes.wintypes as wt
import os
import re
import sys
import time

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pc_thread_stacks as pts  # noqa: E402

k32, dbg = pts.k32, pts.dbg
k32.GetThreadDescription.argtypes = [wt.HANDLE, ctypes.POINTER(ctypes.c_wchar_p)]
GUEST = re.compile(r'(?:__imp__)?(sub_8[0-9A-F]{7})')
SYMBOL_INFO_SIZE = pts.SYMBOL_INFO.Name.offset + 1 + 3  # 84 + Name[1], padded to 88


def thread_name(ht):
    p = ctypes.c_wchar_p()
    try:
        if k32.GetThreadDescription(ht, ctypes.byref(p)) >= 0 and p.value:
            return p.value
    except OSError:
        pass
    return ''


def walk(hproc, ht, frames, fta, gmb, ctx_base):
    ctypes.memset(ctx_base, 0, 1232)
    ctypes.c_uint32.from_address(ctx_base + 0x30).value = pts.CONTEXT_FULL
    if not k32.GetThreadContext(ht, ctypes.c_void_p(ctx_base)):
        return None
    sf = pts.STACKFRAME64()
    sf.AddrPC.Offset, sf.AddrPC.Mode = ctypes.c_uint64.from_address(ctx_base + 0xF8).value, 3
    sf.AddrStack.Offset, sf.AddrStack.Mode = ctypes.c_uint64.from_address(ctx_base + 0x98).value, 3
    sf.AddrFrame.Offset, sf.AddrFrame.Mode = ctypes.c_uint64.from_address(ctx_base + 0xA0).value, 3
    out = []
    for _ in range(frames):
        if not dbg.StackWalk64(pts.MACHINE_AMD64, hproc, ht, ctypes.byref(sf), ctypes.c_void_p(ctx_base), None, fta,
                               gmb, None):
            break
        if not sf.AddrPC.Offset:
            break
        out.append(sf.AddrPC.Offset)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--pid', type=int)
    ap.add_argument('--name', default='renut.exe')
    ap.add_argument('--count', type=int, default=40)
    ap.add_argument('--every', type=float, default=0.5)
    ap.add_argument('--frames', type=int, default=48)
    ap.add_argument('--top', type=int, default=8)
    ap.add_argument('--out')
    a = ap.parse_args()
    pid = a.pid or (pts.find_pid(a.name) or [None])[0]
    if not pid:
        sys.exit('no process ' + a.name)
    hproc = k32.OpenProcess(pts.PROCESS_ALL_ACCESS, False, pid)
    dbg.SymSetOptions(0x2 | 0x200)  # UNDNAME, FAIL_CRITICAL_ERRORS (no line numbers: faster)
    dbg.SymInitializeW(hproc, None, True)
    fta = pts.FTA(dbg.SymFunctionTableAccess64)
    gmb = pts.GMB(dbg.SymGetModuleBase64)
    raw = ctypes.create_string_buffer(1232 + 16)
    ctx_base = (ctypes.addressof(raw) + 15) & ~15
    samples = collections.defaultdict(list)  # tid -> [addresses]
    names = {}
    for i in range(a.count):
        for tid in pts.threads(pid):
            ht = k32.OpenThread(pts.THREAD_ALL_ACCESS, False, tid)
            if not ht:
                continue
            if tid not in names:
                names[tid] = thread_name(ht)
            k32.SuspendThread(ht)
            try:
                st = walk(hproc, ht, a.frames, fta, gmb, ctx_base)
            finally:
                k32.ResumeThread(ht)
                k32.CloseHandle(ht)
            if st:
                samples[tid].append(st)
        time.sleep(a.every)
    cache = {}

    def nm(addr):
        if addr not in cache:
            sym = pts.SYMBOL_INFO()
            # sizeof(SYMBOL_INFO) with its one-character Name is 88 on x64; pc_thread_stacks.py's
            # ctypes.sizeof(...) - 512 + 1 gives 89 (the structure's tail padding), which SymFromAddr refuses.
            sym.SizeOfStruct = SYMBOL_INFO_SIZE
            sym.MaxNameLen = 500
            disp = ctypes.c_uint64(0)
            cache[addr] = (sym.Name.decode(errors='replace') if dbg.SymFromAddr(hproc, addr, ctypes.byref(disp),
                                                                                  ctypes.byref(sym)) else '0x%X' % addr)
        return cache[addr]

    lines = ['pid %d, %d snapshots %.2f s apart' % (pid, a.count, a.every)]
    for tid, sts in sorted(samples.items(), key=lambda kv: names.get(kv[0], '')):
        places = collections.Counter()
        for st in sts:
            fns = [nm(x) for x in st]
            guest = []
            for f in fns:
                m = GUEST.search(f)
                if m and m.group(1) not in guest:
                    guest.append(m.group(1))
                if len(guest) == 2:
                    break
            leaf = next((f for f in fns if not f.startswith(('ntdll', 'Nt', 'Zw', 'KERNELBASE'))), fns[0])
            places['%s | %s' % (leaf[:70], ' <- '.join(guest) or '-')] += 1
        lines.append('== thread %d "%s" (%d samples)' % (tid, names.get(tid, ''), len(sts)))
        for place, n in places.most_common(a.top):
            lines.append('   %5.1f %%  %s' % (100.0 * n / len(sts), place))
    dbg.SymCleanup(hproc)
    text = '\n'.join(lines) + '\n'
    if a.out:
        open(a.out, 'w').write(text)
    sys.stdout.write(text)


if __name__ == '__main__':
    main()

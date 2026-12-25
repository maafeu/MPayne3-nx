#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): functions that write a non-volatile register without saving it, for non_volatile_as_local.

read_before_write.py finds callees that read a non-volatile their caller set up. The other direction is a callee that
WRITES one and does not restore it (an interprocedural convention: MSVC's LTCG may give a static function's callers a
non-volatile as an output or a clobber). With non_volatile_as_local the callee's write goes to its own local and the
caller keeps its old value, so a caller that reads the register after the call sees something else than on the 360.

Run on code generated WITHOUT the option (every use spelled ctx.X). A register counts as saved when the function calls a
__save* helper whose range covers it, or stores its unchanged value to the stack (r1-relative) before writing it.
r14-r31, f14-f31, v14-v31 (v64-v127 are kept in ctx by non_volatile_as_local_keep and left out).

  python tools/nonvolatile_clobber_scan.py app/generated [--callers]

--callers: for each clobbering function, the functions that call it (bl) and read the clobbered register somewhere
after the call in their text (a cheap over-approximation, for reading by hand).
"""
import glob
import os
import re
import sys

NV = [f'r{i}' for i in range(14, 32)] + [f'f{i}' for i in range(14, 32)] + [f'v{i}' for i in range(14, 32)]
NVSET = set(NV)
fn_re = re.compile(r'^DEFINE_REX_FUNC\(([A-Za-z_][A-Za-z0-9_]*)\) \{$')
helper_re = re.compile(r'(?<![A-Za-z0-9])__(save|rest)(gprlr|fpr|vmx)_(\d+)\(ctx')
# a write of ctx.X: "ctx.r30.u64 = ...", "ctx.f14.f64 = ...", a vector store into ctx.vN
w_scalar = re.compile(r'(?:\bctx\.|\bll_)([rf](?:1[4-9]|2\d|3[01]))\.(?:u64|s64|u32|s32|f64|u8|u16)\s*=(?!=)')
w_loop_out = re.compile(r'REX_LOOP_OUT\(ll_([rfv](?:1[4-9]|2\d|3[01])),')
w_vec = re.compile(r'simde_mm_store_(?:si128|ps)\(\(?(?:simde__m128i\*)?\)?\s*ctx\.(v(?:1[4-9]|2\d|3[01]))\.')
w_vec_lane = re.compile(r'\bctx\.(v(?:1[4-9]|2\d|3[01]))\.(?:u32|f32|u16|u8|s32|u64)\[\d+\]\s*=(?!=)')
# a store of the register's value to the stack: REX_STORE_D_U64(ctx.r1.u32, -16, ctx.r30.u64) and the float/vector forms
st_stack = re.compile(r'REX_STORE_\w+\((?:ctx\.r1|r1l)\.u32,\s*-?\d+,\s*ctx\.([rf](?:1[4-9]|2\d|3[01]))\.')
st_stack_vec = re.compile(r'ctx\.r1\.u32[^;]*;\s*$')
call_re = re.compile(r'__imp__(sub_[0-9A-F]{8})\(ctx, base\)')


def helper_covers(kind, n):
    if kind == 'gprlr':
        return {f'r{i}' for i in range(n, 32)}
    if kind == 'fpr':
        return {f'f{i}' for i in range(n, 32)}
    return {f'v{i}' for i in range(n, 32)} if n < 64 else set()


def scan(gen):
    funcs = {}
    for path in sorted(glob.glob(os.path.join(gen, 'renut_recomp.*.cpp'))):
        cur = None
        for line in open(path, encoding='utf-8', errors='ignore'):
            m = fn_re.match(line)
            if m:
                cur = {'lines': [], 'file': os.path.basename(path)}
                funcs[m.group(1)] = cur
                continue
            if cur is not None:
                cur['lines'].append(line.rstrip('\n'))
    result = {}
    for name, f in funcs.items():
        saved, written, first_write = set(), set(), {}
        pending_vec_stack = None
        for i, line in enumerate(f['lines']):
            for m in helper_re.finditer(line):
                if m.group(1) == 'save':
                    saved |= helper_covers(m.group(2), int(m.group(3)))
            m = st_stack.search(line)
            if m and m.group(1) not in written:
                saved.add(m.group(1))
            # stvx vN to the stack: "ea = ctx.r1.u32 + ..." then "simde_mm_store_si128(... REX_RAW_ADDR(ea) ..., ctx.vN ...)"
            if ('ctx.r1.u32' in line or 'r1l.u32' in line) and line.lstrip().startswith(('ea =', 'temp.u32 =')):
                pending_vec_stack = i
            if pending_vec_stack is not None and i - pending_vec_stack <= 2 and 'REX_RAW_ADDR' in line:
                for v in re.findall(r'ctx\.(v(?:1[4-9]|2\d|3[01]))\.', line):
                    if v not in written:
                        saved.add(v)
            for rx in (w_scalar, w_vec, w_vec_lane, w_loop_out):
                for m in rx.finditer(line):
                    reg = m.group(1)
                    if reg not in written:
                        written.add(reg)
                        first_write[reg] = i
        clob = sorted(written - saved, key=lambda r: (r[0], int(r[1:])))
        if clob:
            result[name] = clob
    return funcs, result


def main():
    gen = sys.argv[1]
    funcs, result = scan(gen)
    print(f'# {len(funcs)} functions, {len(result)} write a non-volatile they do not save')
    callers = {}
    if '--callers' in sys.argv:
        for name, f in funcs.items():
            for i, line in enumerate(f['lines']):
                for m in call_re.finditer(line):
                    if m.group(1) in result:
                        callers.setdefault(m.group(1), []).append((name, i))
    for name in sorted(result):
        line = f'{name} {" ".join(result[name])}  ({funcs[name]["file"]})'
        print(line)
        for caller, i in callers.get(name, []):
            after = funcs[caller]['lines'][i + 1:]
            reads = [r for r in result[name] if any(re.search(r'\bctx\.' + r + r'\b', a) for a in after)]
            if reads:
                print(f'    <= {caller} reads {" ".join(reads)} after the call')


if __name__ == '__main__':
    main()

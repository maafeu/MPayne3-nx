# MPayne3-nx (2026-12-03): the constants a pixel shader really reads at one pixel of one draw, from RenderDoc's shader
# debugger (run inside qrenderdoc; tools/rdc_run.ps1 sets the environment). rdc_consts.py reads each bound buffer at its
# descriptor's offset; the debugger's constant blocks are what the shader saw (dynamic offsets and all).
#   RDC_IN = capture, RDC_OUT = folder for debug_pixel.txt, RDC_EVENT = event, RDC_X / RDC_Y = pixel,
#   RDC_REGS = "35,49,57" registers to print from each block (all non-zero ones when empty)
import os
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
EVENT = int(os.environ.get("RDC_EVENT", "0"))
X = int(os.environ.get("RDC_X", "0"))
Y = int(os.environ.get("RDC_Y", "0"))
REGS = [int(r) for r in os.environ.get("RDC_REGS", "").split(",") if r.strip()]
log = open(os.path.join(OUT, "debug_pixel.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


def floats(var):
    return [var.value.f32v[i] for i in range(max(1, var.columns))]


def walk(var, prefix, depth=0):
    if var.members:
        for k, m in enumerate(var.members):
            if depth == 0 and REGS and k not in REGS and not m.members:
                continue
            walk(m, prefix + "/" + (m.name or str(k)), depth + 1)
    else:
        v = floats(var)
        if REGS or any(abs(x) > 1e-12 for x in v):
            say("   ", prefix, " ".join("%.6g" % x for x in v))


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    controller.SetFrameEvent(EVENT, True)
    inputs = rd.DebugPixelInputs()
    trace = controller.DebugPixel(X, Y, inputs)
    if trace is None or trace.debugger is None:
        say("event", EVENT, "pixel", X, Y, ": not debuggable")
    else:
        say("event", EVENT, "pixel", X, Y)
        for b, block in enumerate(trace.constantBlocks):
            say("  block", b, block.name, "members", len(block.members))
            # A block's first member is often the array itself (the shader's c0..c255 struct member).
            if len(block.members) == 1 and block.members[0].members:
                walk(block.members[0], block.name)
            else:
                walk(block, block.name)
        states = controller.ContinueDebug(trace.debugger)
        last = None
        while states:
            last = states[-1]
            states = controller.ContinueDebug(trace.debugger)
        if last is not None:
            for change in last.changes:
                a = change.after
                if a.name and ("_8" in a.name or "out" in a.name.lower()):
                    say("  final", a.name, " ".join("%.6g" % x for x in floats(a)))
        controller.FreeTrace(trace)
    controller.Shutdown()
    cap.Shutdown()
except Exception:
    say("ERROR", traceback.format_exc())
say("done")
log.close()
os._exit(0)

# MPayne3-nx (2026-12-17): what each draw of a pass does to its colour target, to compare two renderers' same pass draw
# by draw (run inside qrenderdoc; tools/rdc_run.ps1 sets the environment, -First / -Last the events).
#   RDC_IN = capture, RDC_OUT = folder for steps.txt, RDC_FIRST / RDC_LAST = events, RDC_WHITE = the value shown as white
#   (default 8), RDC_PNG = 1 to save the target after each draw
# For each draw: the event, vertices, the target's mean (every 37th texel) and by how much the draw changed it.
import os
import struct
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
FIRST, LAST = int(os.environ.get("RDC_FIRST", "0")), int(os.environ.get("RDC_LAST", "1000000000"))
WHITE = float(os.environ.get("RDC_WHITE", "8"))
PNG = os.environ.get("RDC_PNG", "1") == "1"
log = open(os.path.join(OUT, "steps.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


def flat(actions, out):
    for a in actions:
        out.append(a)
        flat(a.children, out)
    return out


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    tex = {int(t.resourceId): t for t in controller.GetTextures()}
    before = {}
    for a in flat(controller.GetRootActions(), []):
        if not (a.flags & rd.ActionFlags.Drawcall) or not FIRST <= a.eventId <= LAST:
            continue
        controller.SetFrameEvent(a.eventId, True)
        rid = a.outputs[0]
        t = tex.get(int(rid))
        if t is None:
            say(a.eventId, "no colour target")
            continue
        name = t.format.Name()
        data = controller.GetTextureData(rid, rd.Subresource(0, 0, 0))
        comps, width = t.format.compCount, t.format.compByteWidth
        code = {2: "e", 4: "f", 1: "B"}[width]
        s, n, bad = [0.0] * comps, 0, 0
        for i in range(0, t.width * t.height, 37):
            v = struct.unpack_from("<%d%s" % (comps, code), data, i * comps * width)
            if any(x != x or abs(x) > 1e30 for x in v if code != "B"):
                bad += 1
                continue
            for c in range(comps):
                s[c] += v[c]
            n += 1
        m = [x / max(n, 1) for x in s]
        was = before.get(int(rid), [0.0] * comps)
        before[int(rid)] = m
        say(a.eventId, "verts", a.numIndices, "x", a.numInstances, "tex", int(rid), "%dx%d" % (t.width, t.height), name[:20],
            "mean", " ".join("%.4f" % x for x in m), "| change", " ".join("%+.4f" % (x - y) for x, y in zip(m, was)),
            ("NaN/inf %d" % bad) if bad else "")
        if PNG:
            save = rd.TextureSave()
            save.resourceId = rid
            save.destType = rd.FileType.PNG
            save.alpha = rd.AlphaMapping.Discard
            save.comp.blackPoint = 0.0
            save.comp.whitePoint = WHITE if "FLOAT" in name else 1.0
            controller.SaveTexture(save, os.path.join(OUT, "step_e%d.png" % a.eventId))
    controller.Shutdown()
    say("done")
except Exception:
    say(traceback.format_exc())
os._exit(0)

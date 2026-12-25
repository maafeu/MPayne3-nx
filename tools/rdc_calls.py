# MPayne3-nx (2026-12-03): the API calls of a capture between two events with their parameters, from RenderDoc's
# structured data (run inside qrenderdoc; tools/rdc_run.ps1 sets RDC_IN / RDC_OUT / RDC_FIRST / RDC_LAST): the
# descriptor set binds and their dynamic offsets before a draw, for instance.
#   RDC_MATCH = only calls whose name contains it (e.g. "BindDescriptorSets"), empty for all
import os
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
FIRST = int(os.environ.get("RDC_FIRST", "0"))
LAST = int(os.environ.get("RDC_LAST", "1000000000"))
MATCH = os.environ.get("RDC_MATCH", "")
log = open(os.path.join(OUT, "calls.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


def show(obj, depth):
    if depth > 4:
        return
    for k in range(obj.NumChildren()):
        c = obj.GetChild(k)
        if c.NumChildren():
            say("  " * depth + c.name + ":")
            show(c, depth + 1)
        else:
            text = c.AsString() if c.type.basetype in (rd.SDBasic.String, rd.SDBasic.Enum) else ""
            if not text:
                v = c.data.basic
                bt = c.type.basetype
                text = (v.i if bt == rd.SDBasic.SignedInteger else v.d if bt == rd.SDBasic.Float else
                        int(v.id) if bt == rd.SDBasic.Resource else v.u)
            say("  " * depth + c.name, "=", text)


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    sfile = controller.GetStructuredFile()

    def visit(actions):
        for a in actions:
            if FIRST <= a.eventId <= LAST:
                for ev in a.events:
                    chunk = sfile.chunks[ev.chunkIndex]
                    if MATCH and MATCH not in chunk.name:
                        continue
                    say("event", ev.eventId, chunk.name)
                    show(chunk, 1)
            visit(a.children)

    visit(controller.GetRootActions())
    controller.Shutdown()
    cap.Shutdown()
except Exception:
    say("ERROR", traceback.format_exc())
say("done")
log.close()
os._exit(0)

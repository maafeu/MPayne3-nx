# MPayne3-nx (2026-12-03): the adaptive restore's draws in a capture (run inside qrenderdoc through tools/rdc_run.ps1):
# for each draw from RDC_FIRST to RDC_LAST, its vertex count, its colour / depth targets and its vertex shader's output
# positions (the first three vertices), so a pass the restore_select_vs collapses (corners at -2,-2,0,1) shows as such.
#   RDC_IN = capture, RDC_OUT = folder for restore_vs.txt, RDC_FIRST / RDC_LAST = event range
import os
import struct
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
FIRST = int(os.environ.get("RDC_FIRST", "0"))
LAST = int(os.environ.get("RDC_LAST", "1000000000"))
log = open(os.path.join(OUT, "restore_vs.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


def flatten(actions, out):
    for a in actions:
        out.append(a)
        flatten(a.children, out)
    return out


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    actions = flatten(controller.GetRootActions(), [])
    for a in actions:
        if not (a.flags & rd.ActionFlags.Drawcall) or a.eventId < FIRST or a.eventId > LAST:
            continue
        controller.SetFrameEvent(a.eventId, True)
        state = controller.GetPipelineState()
        outs = [str(int(o.resource)) for o in state.GetOutputTargets() if o.resource != rd.ResourceId.Null()]
        depth = state.GetDepthTarget()
        dname = str(int(depth.resource)) if depth.resource != rd.ResourceId.Null() else "-"
        mesh = controller.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
        pos = []
        if mesh.vertexResourceId != rd.ResourceId.Null() and mesh.vertexByteStride:
            data = controller.GetBufferData(mesh.vertexResourceId, mesh.vertexByteOffset, 0)
            for v in range(min(3, len(data) // mesh.vertexByteStride)):
                x, y, z, w = struct.unpack_from("4f", data, v * mesh.vertexByteStride)
                pos.append("(%.2f %.2f %.2f %.2f)" % (x, y, z, w))
        collapsed = len(pos) == 3 and all(p.startswith("(-2.00 -2.00") for p in pos)
        say("event", a.eventId, "verts", a.numIndices, "out", ",".join(outs) or "-", "depth", dname,
            "COLLAPSED" if collapsed else "drawn", " ".join(pos))
    controller.Shutdown()
    cap.Shutdown()
    say("done")
except Exception:
    say("ERROR", traceback.format_exc())
log.close()
os._exit(0)

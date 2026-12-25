# MPayne3-nx (2026-12-03): the stencil of the depth target bound at chosen events of a RenderDoc capture, saved as
# PNGs (one byte a pixel: the stencil value) for a histogram of the bits in use (run inside qrenderdoc, like
# rdc_stencil.py, which needs the resource id; this one takes the target from the event's pipeline state).
#   RDC_IN = capture, RDC_OUT = folder for stencil_at.txt and stencil_eN.png, RDC_EVENTS = "e1,e2,..."
import os
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
EVENTS = [int(e) for e in os.environ.get("RDC_EVENTS", "").split(",") if e.strip()]
log = open(os.path.join(OUT, "stencil_at.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    textures = {int(t.resourceId): t for t in controller.GetTextures()}
    for event in EVENTS:
        controller.SetFrameEvent(event, True)
        depth = controller.GetPipelineState().GetDepthTarget()
        rid = int(depth.resource)
        tex = textures.get(rid)
        if tex is None:
            say("event", event, "no depth target")
            continue
        say("event", event, "depth target", rid, tex.width, tex.height, tex.format.Name())
        save = rd.TextureSave()
        save.resourceId = tex.resourceId
        save.destType = rd.FileType.PNG
        save.mip = 0
        save.slice.sliceIndex = 0
        save.channelExtract = 1
        save.comp.blackPoint = 0.0
        save.comp.whitePoint = 1.0
        ok = controller.SaveTexture(save, os.path.join(OUT, "stencil_e%d.png" % event))
        say("  stencil", "saved" if ok == rd.ResultCode.Succeeded else ok)
        for (x, y) in ((640, 360), (300, 300), (700, 600), (100, 650)):
            v = controller.PickPixel(tex.resourceId, x, y, rd.Subresource(0, 0, 0), rd.CompType.Typeless)
            say("  pixel", x, y, "float", ["%.6f" % f for f in v.floatValue[:2]], "uint", list(v.uintValue[:2]))
    controller.Shutdown()
    cap.Shutdown()
    say("done")
except Exception:
    say("ERROR", traceback.format_exc())
log.close()
os._exit(0)

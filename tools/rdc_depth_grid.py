# MPayne3-nx (2026-12-03): the depth and stencil of the depth target bound at one event of a RenderDoc capture, picked on
# a grid (run inside qrenderdoc, like rdc_stencil_at.py), for tools/check_restore_stencil.py --depth.
#   RDC_IN = capture, RDC_OUT = folder for depth_grid.txt, RDC_EVENT = the event, RDC_STEP = grid step in pixels (8)
# depth_grid.txt: "x y depth_bits stencil" a line, the depth as its float32 bits in hex.
import os
import struct
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
EVENT = int(os.environ.get("RDC_EVENT", "0"))
STEP = int(os.environ.get("RDC_STEP", "8"))
log = open(os.path.join(OUT, "depth_grid.txt"), "w")

try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    textures = {int(t.resourceId): t for t in controller.GetTextures()}
    controller.SetFrameEvent(EVENT, True)
    rid = int(controller.GetPipelineState().GetDepthTarget().resource)
    tex = textures[rid]
    log.write("# event %d depth target %d %dx%d %s step %d\n" % (EVENT, rid, tex.width, tex.height, tex.format.Name(), STEP))
    for y in range(STEP // 2, tex.height, STEP):
        for x in range(STEP // 2, tex.width, STEP):
            v = controller.PickPixel(tex.resourceId, x, y, rd.Subresource(0, 0, 0), rd.CompType.Typeless)
            bits = struct.unpack("<I", struct.pack("<f", v.floatValue[0]))[0]
            log.write("%d %d %08x %d\n" % (x, y, bits, int(round(v.floatValue[1] * 255.0))))
    controller.Shutdown()
    cap.Shutdown()
    log.write("# done\n")
except Exception:
    log.write("# ERROR " + traceback.format_exc())
log.close()
os._exit(0)

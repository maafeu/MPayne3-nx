# MPayne3-nx (2026-12-03): where a run of floats sits in a buffer of a capture (run inside qrenderdoc; tools/rdc_run.ps1
# sets the environment), next to the offsets the draw's constant blocks are bound at: to tell an upload written to one
# place and bound at another from an upload never written.
#   RDC_IN = capture, RDC_OUT = folder for find_floats.txt, RDC_EVENT = event, RDC_FLOATS = "1,1,0.4545454,0" (matched
#   to 1e-5), RDC_RESOURCE = resource id number (default: every constant block's buffer at the event)
import os
import struct
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
EVENT = int(os.environ.get("RDC_EVENT", "0"))
WANT = [float(f) for f in os.environ.get("RDC_FLOATS", "").split(",") if f.strip()]
log = open(os.path.join(OUT, "find_floats.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    controller.SetFrameEvent(EVENT, True)
    st = controller.GetPipelineState()
    buffers = {}
    for stage, label in ((rd.ShaderStage.Vertex, "vs"), (rd.ShaderStage.Pixel, "ps")):
        for i, used in enumerate(st.GetConstantBlocks(stage, False)):
            d = used.descriptor
            if d.resource == rd.ResourceId.Null():
                continue
            say(label, "block", i, "resource", int(d.resource), "offset", d.byteOffset, "size", d.byteSize,
                "access set", used.access.index if hasattr(used, "access") else "?")
            buffers[int(d.resource)] = d.resource
    for b in controller.GetBuffers():
        if int(b.resourceId) in buffers:
            say("buffer", int(b.resourceId), "length", b.length)
            raw = controller.GetBufferData(b.resourceId, 0, b.length)
            n = len(raw) // 4
            vals = struct.unpack_from("<%df" % n, raw)
            hits = 0
            for j in range(0, n - len(WANT) + 1, 4):
                if all(abs(vals[j + k] - WANT[k]) < 1e-5 for k in range(len(WANT))):
                    say("  match at byte", j * 4, "(block-relative register at offset", j * 4 % 4096, ")")
                    # RDC_REG = the register the run is in, RDC_DUMP = "first-last": those registers around the match
                    # (a Vulkan capture shows dynamic uniform blocks without their offsets).
                    if os.environ.get("RDC_DUMP"):
                        a, b2 = (int(x) for x in os.environ["RDC_DUMP"].split("-"))
                        base = j - 4 * int(os.environ["RDC_REG"])
                        for r in range(a, b2 + 1):
                            if 0 <= base + 4 * r <= n - 4:
                                say("    [%3d]" % r, " ".join("%12.6g" % v for v in vals[base + 4 * r:base + 4 * r + 4]))
                    hits += 1
                    if hits >= 40:
                        break
            say("  matches", hits)
    controller.Shutdown()
    cap.Shutdown()
except Exception:
    say("ERROR", traceback.format_exc())
say("done")
log.close()
os._exit(0)

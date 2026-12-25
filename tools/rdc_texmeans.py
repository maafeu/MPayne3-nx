# MPayne3-nx (2026-12-13): the mean of each channel of every texture of chosen sizes in a RenderDoc capture, at a
# chosen event (run inside qrenderdoc; tools/rdc_run.ps1 sets the environment). At the capture's first event it shows
# what the frame before the capture left in its targets (the live run's values), to compare two runs' intermediate
# images where the capture does not hold the draws that wrote them. Each texture is also saved as PNG.
#   RDC_IN = capture, RDC_OUT = folder for texmeans.txt, RDC_SIZES = "672x378,1280x720,..." (default those two) or
#   "float" (every float texture of 64 x 64 or more), RDC_EVENT = event to replay to (default 1: the capture's start)
import os
import struct
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
EVENT = int(os.environ.get("RDC_EVENT", "1"))
# RDC_SIZES = "float": every float texture of 64 x 64 or more, whatever its size.
ALL_FLOAT = os.environ.get("RDC_SIZES", "") == "float"
SIZES = [] if ALL_FLOAT else [tuple(int(v) for v in s.split("x"))
                              for s in os.environ.get("RDC_SIZES", "672x378,1280x720").split(",") if s.strip()]
log = open(os.path.join(OUT, "texmeans.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


def means(t, data):
    name = t.format.Name()
    n = t.width * t.height
    step = 5  # every 5th texel: enough for a mean
    comps = t.format.compCount
    width = t.format.compByteWidth
    if width == 2 and "FLOAT" in name:
        code = "e"
    elif width == 4 and "FLOAT" in name:
        code = "f"
    elif width == 1 and "UNORM" in name:
        code = "B"
    else:
        return None
    texel = comps * width
    sums = [0.0] * comps
    count = 0
    for i in range(0, n, step):
        vals = struct.unpack_from("<%d%s" % (comps, code), data, i * texel)
        for c in range(comps):
            v = vals[c]
            if code == "B":
                v = v / 255.0
            if v == v and abs(v) < 1e30:  # NaN and the huge clear values left out
                sums[c] += v
        count += 1
    out = [s / count for s in sums]
    if "B8G8R8A8" in name:
        out = [out[2], out[1], out[0], out[3]]
    return out


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    controller.SetFrameEvent(EVENT, True)
    say("event", EVENT)
    for t in controller.GetTextures():
        if t.arraysize != 1 or t.msSamp > 1:
            continue
        if ALL_FLOAT:
            if "FLOAT" not in t.format.Name() or t.width < 64 or t.height < 64:
                continue
        elif (t.width, t.height) not in SIZES:
            continue
        try:
            data = controller.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0))
            m = means(t, data)
        except Exception as e:
            say("tex %d %dx%d %s read failed %s" % (int(t.resourceId), t.width, t.height, t.format.Name(), e))
            continue
        if m is None:
            say("tex %d %dx%d %s (format not decoded)" % (int(t.resourceId), t.width, t.height, t.format.Name()))
            continue
        png = "tex_%d_%dx%d.png" % (int(t.resourceId), t.width, t.height)
        s = rd.TextureSave()
        s.resourceId = t.resourceId
        s.destType = rd.FileType.PNG
        s.alpha = rd.AlphaMapping.Discard
        controller.SaveTexture(s, os.path.join(OUT, png))
        say("tex %d %dx%d %s mean %s %s" % (int(t.resourceId), t.width, t.height, t.format.Name(),
                                            " ".join("%.4f" % v for v in m), png))
    controller.Shutdown()
    cap.Shutdown()
    say("done")
except Exception:
    say("ERROR", traceback.format_exc())
log.close()
os._exit(0)

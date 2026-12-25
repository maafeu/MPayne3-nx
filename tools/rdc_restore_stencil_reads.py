# MPayne3-nx (2026-12-10, handheld; run HH_move468's shootdodge prompt): after each EDRAM depth restore in a capture,
# the draws on the restored depth that have the stencil test on, up to the next restore of that depth or a clear of it,
# with what each does to the stencil: whether it READS the restored bytes (a compare other than always / never reads
# the compare mask; an increment, decrement or invert reads the write mask) or only writes them (replace or zero with
# an "always" compare). The question it answers: are a restore's stencil passes needed at all (no draw reads a byte
# before something else rewrites it or a clear drops it)? The restore's depth pass is found as in
# tools/rdc_restore_order.py (no colour target, the depth bound, three vertices, depth ALWAYS with writes, a texture);
# its own one-bit stencil passes (no colour target, three vertices, the same texture) are skipped. Run inside
# qrenderdoc through tools/rdc_run.ps1:  RDC_IN = capture, RDC_OUT = folder for restore_stencil_reads.txt
import os
import traceback
from collections import Counter

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
LIMIT = int(os.environ.get("RDC_LIMIT", "60"))  # draws listed after each restore
log = open(os.path.join(OUT, "restore_stencil_reads.txt"), "w")


def say(*parts):
    log.write(" ".join(str(p) for p in parts) + "\n")
    log.flush()


def flatten(actions, out):
    for a in actions:
        out.append(a)
        flatten(a.children, out)
    return out


def ps_textures(state):
    out = set()
    try:
        for used in state.GetReadOnlyResources(rd.ShaderStage.Pixel, True):
            for d in used.descriptors if hasattr(used, "descriptors") else [used.descriptor]:
                if d.resource != rd.ResourceId.Null():
                    out.add(d.resource)
    except Exception:
        pass
    return out


def name(v):
    return str(v).split(".")[-1]


READS_OPS = ("IncrementAndClamp", "DecrementAndClamp", "IncrementAndWrap", "DecrementAndWrap", "Invert")


def face_use(f):
    """('reads' | 'writes' | 'none', text) for one stencil face."""
    func = name(f.function)
    ops = [name(f.failOperation), name(f.depthFailOperation), name(f.passOperation)]
    text = "%s cmp %02X wr %02X ref %02X ops %s" % (func, f.compareMask & 0xFF, f.writeMask & 0xFF,
                                                    f.reference & 0xFF, "/".join(ops))
    reads = (func not in ("AlwaysTrue", "NeverPass") and (f.compareMask & 0xFF)) or \
            (any(o in READS_OPS for o in ops) and (f.writeMask & 0xFF))
    writes = (f.writeMask & 0xFF) and any(o not in ("Keep",) for o in ops)
    return ("reads" if reads else "writes" if writes else "none"), text


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    sfile = controller.GetStructuredFile()
    textures = {t.resourceId: t for t in controller.GetTextures()}
    actions = flatten(controller.GetRootActions(), [])
    null = rd.ResourceId.Null()
    open_restores = {}  # D -> {"event", "C", "listed", "reads", "writes", "summary"}
    finished = []

    def close(D, why, at):
        r = open_restores.pop(D)
        r["end"] = "%s at event %d" % (why, at)
        finished.append(r)
        say("  restore of event", r["event"], "ends:", r["end"], "| stencil reads", r["reads"], "writes-only",
            r["writes"], "listed", r["listed"])

    for a in actions:
        outs = [o for o in a.outputs if o != null]
        if a.flags & rd.ActionFlags.Clear:
            if a.depthOut != null and a.depthOut in open_restores:
                say("event", a.eventId, "clear on D", int(a.depthOut), ":", a.GetName(sfile))
                close(a.depthOut, "clear (" + a.GetName(sfile) + ")", a.eventId)
            continue
        if not (a.flags & rd.ActionFlags.Drawcall) or a.depthOut == null:
            continue
        controller.SetFrameEvent(a.eventId, True)
        state = controller.GetPipelineState()
        ds = controller.GetVulkanPipelineState().depthStencil
        func = name(ds.depthFunction)
        texs = ps_textures(state)
        D = a.depthOut
        restore_pass = (not outs and a.numIndices == 3 and ds.depthTestEnable and ds.depthWriteEnable and
                        func == "AlwaysTrue" and len(texs) >= 1)
        if restore_pass:
            if D in open_restores:
                close(D, "the next restore", a.eventId)
            C = sorted(texs, key=lambda r: int(r))[0]
            t = textures.get(D)
            summary = ""
            try:
                raw = controller.GetTextureData(C, rd.Subresource(0, 0, 0))
                lows = Counter(raw[0::4])
                bit_or, bit_and = 0, 0xFF
                for v in lows:
                    bit_or |= v
                    bit_and &= v
                summary = "%d low-byte values (%s) OR %02X AND %02X" % (
                    len(lows), ", ".join("%02X %d" % (v, n) for v, n in lows.most_common(6)), bit_or, bit_and)
            except Exception as e:
                summary = "bytes ? %s" % e
            say("event", a.eventId, "RESTORE of D", int(D), "%dx%d" % (t.width, t.height) if t else "", "from C",
                int(C), ":", summary)
            open_restores[D] = {"event": a.eventId, "C": C, "listed": 0, "reads": 0, "writes": 0, "summary": summary}
            continue
        if D not in open_restores:
            continue
        r = open_restores[D]
        if not outs and a.numIndices == 3 and r["C"] in texs:
            continue  # the restore's own stencil passes
        if not ds.stencilTestEnable:
            continue
        fu, ft = face_use(ds.frontFace)
        bu, bt = face_use(ds.backFace)
        use = "reads" if "reads" in (fu, bu) else "writes" if "writes" in (fu, bu) else "none"
        r["reads" if use == "reads" else "writes"] += 1 if use != "none" else 0
        if r["listed"] < LIMIT:
            r["listed"] += 1
            say("  event", a.eventId, use.upper(), "outs", len(outs), "idx", a.numIndices, "depth", func,
                "test", ds.depthTestEnable, "write", ds.depthWriteEnable, "| front", ft, "| back", bt)
    for D in list(open_restores):
        close(D, "the end of the capture", 0)
    say("restores", len(finished), "done")
    controller.Shutdown()
    cap.Shutdown()
except Exception:
    say("ERROR", traceback.format_exc())
log.close()
os._exit(0)

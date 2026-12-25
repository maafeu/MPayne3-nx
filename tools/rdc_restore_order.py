# MPayne3-nx (2026-12-03, mpayne3_restore_lazy): the EDRAM depth restore's order in a capture (run inside qrenderdoc
# through tools/rdc_run.ps1). The restore's depth pass (no colour target, the depth target bound, three vertices, depth
# test ALWAYS with writes) names the depth target D and the colour C whose words it reads (its pixel shader's texture).
# From then on, C written (a draw into it, a clear of it, a copy into it) makes D "owed a restore" until the next restore
# depth pass; a whole clear of D pays it too (nothing of the words is left). The check: no draw that tests or writes
# depth or stencil on D, no draw sampling D and no copy from D while D is owed one. With the lazy restore that is the
# whole exactness argument for the deferral (the restore itself is the same code, checked by check_restore_stencil.py).
#   RDC_IN = capture, RDC_OUT = folder for restore_order.txt
import os
import traceback
from collections import Counter

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
log = open(os.path.join(OUT, "restore_order.txt"), "w")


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


try:
    cap = rd.OpenCaptureFile()
    if cap.OpenFile(IN, "", None) != rd.ResultCode.Succeeded:
        raise RuntimeError("open file")
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    sfile = controller.GetStructuredFile()
    textures = {t.resourceId: t for t in controller.GetTextures()}
    actions = flatten(controller.GetRootActions(), [])
    D = C = None
    owed = False
    owed_since = 0
    counts = {"restores": 0, "uses": 0, "binds without use": 0, "C writes": 0, "D clears": 0,
              "D clears while owed": 0, "violations": 0, "restores while not owed": 0}
    for a in actions:
        null = rd.ResourceId.Null()
        outs = [o for o in a.outputs if o != null]
        if a.flags & rd.ActionFlags.Clear:
            if C is not None and C in outs:
                counts["C writes"] += 1
                if not owed:
                    owed, owed_since = True, a.eventId
            if D is not None and a.depthOut == D:
                counts["D clears"] += 1
                if owed:
                    counts["D clears while owed"] += 1
                    say("event", a.eventId, "clear of D while owed (since", owed_since, "):", a.GetName(sfile))
                    owed = False  # (a whole clear of both planes; a part clear would have been preceded by a restore)
            continue
        if a.flags & (rd.ActionFlags.Copy | rd.ActionFlags.Resolve):
            if C is not None and a.copyDestination == C:
                counts["C writes"] += 1
                if not owed:
                    owed, owed_since = True, a.eventId
            if D is not None and a.copySource == D and owed:
                counts["violations"] += 1
                say("event", a.eventId, "VIOLATION: copy from D while owed (since", owed_since, ")")
            continue
        if not (a.flags & rd.ActionFlags.Drawcall):
            continue
        if D is not None and a.depthOut != D and not (C is not None and C in outs) and not owed:
            continue  # nothing of interest (and D is not sampled when nothing is owed)
        controller.SetFrameEvent(a.eventId, True)
        state = controller.GetPipelineState()
        vk = controller.GetVulkanPipelineState()
        ds = vk.depthStencil
        func = str(ds.depthFunction).split(".")[-1]
        texs = ps_textures(state)
        restore_pass = (not outs and a.depthOut != null and a.numIndices == 3 and ds.depthTestEnable and
                        ds.depthWriteEnable and func == "AlwaysTrue" and len(texs) >= 1)
        if restore_pass:
            if D is None:
                D = a.depthOut
                C = sorted(texs, key=lambda r: int(r))[0]
                t = textures.get(D)
                c = textures.get(C)
                say("D", int(D), "%dx%d %s" % (t.width, t.height, t.format.Name()) if t else "", "C", int(C),
                    "%dx%d %s" % (c.width, c.height, c.format.Name()) if c else "", "from event", a.eventId)
            if a.depthOut == D:
                counts["restores"] += 1
                if not owed:
                    counts["restores while not owed"] += 1
                owed = False
                # the words' low bytes (the stencil the restore writes): which bits vary, so how many one-bit passes
                # an exact restore needs from a 00 start (bits set somewhere) or an FF start (bits clear somewhere)
                try:
                    raw = controller.GetTextureData(C, rd.Subresource(0, 0, 0))
                    lows = Counter(raw[0::4])
                    bit_or, bit_and = 0, 0xFF
                    for v in lows:
                        bit_or |= v
                        bit_and &= v
                    top = ", ".join("%02X %d" % (v, n) for v, n in lows.most_common(6))
                    say("event", a.eventId, "restore", counts["restores"], "low bytes:", len(lows), "values (", top,
                        ") OR %02X AND %02X: passes from 00 %d, from FF %d" %
                        (bit_or, bit_and, bin(bit_or).count("1"), bin(~bit_and & 0xFF).count("1")))
                except Exception as e:
                    say("event", a.eventId, "restore bytes ?", e)
                continue
        if D is None:
            continue
        if C in outs:
            counts["C writes"] += 1
            if not owed:
                owed, owed_since = True, a.eventId
        if D in texs and owed:
            counts["violations"] += 1
            say("event", a.eventId, "VIOLATION: D sampled while owed (since", owed_since, ")")
        if a.depthOut == D:
            uses = ds.stencilTestEnable or (ds.depthTestEnable and (func != "AlwaysTrue" or ds.depthWriteEnable))
            # the restore's own stencil passes (no colour target, three vertices, C sampled) follow its depth pass
            if not outs and a.numIndices == 3 and C in texs:
                continue
            if uses:
                counts["uses"] += 1
                if owed:
                    counts["violations"] += 1
                    say("event", a.eventId, "VIOLATION: a draw uses D while owed (since", owed_since, "): test",
                        ds.depthTestEnable, "write", ds.depthWriteEnable, "func", func, "stencil", ds.stencilTestEnable)
            else:
                counts["binds without use"] += 1
    say("counts", counts)
    controller.Shutdown()
    cap.Shutdown()
    say("done")
except Exception:
    say("ERROR", traceback.format_exc())
log.close()
os._exit(0)

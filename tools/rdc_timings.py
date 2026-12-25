# MPayne3-nx (2026-12-14): the GPU time of each pass of a RenderDoc capture, on this PC's GPU (run inside qrenderdoc;
# tools/rdc_run.ps1 sets the environment), to see which passes make a heavy scene heavy (the stadium against the
# opening). RenderDoc's EventGPUDuration counter for every draw, dispatch and clear; the passes as tools/rdc_passes.py
# makes them (each run of consecutive draws into the same colour target, else the same depth target).
#   RDC_IN = capture, RDC_OUT = folder for timings.txt, RDC_REPEAT = replays to average (default 3)
# timings.txt: the frame's total, then each pass (events, draws, target size and format, microseconds, the share of
# the frame), then the passes again by time, the heaviest first, and the 25 heaviest draws with their pass.
# Times are this PC's GPU running Ryujinx's translation of the Switch build's commands: for the ranking of passes, not
# the console's milliseconds.
import os
import traceback

import renderdoc as rd

IN = os.environ.get("RDC_IN")
OUT = os.environ.get("RDC_OUT")
REPEAT = int(os.environ.get("RDC_REPEAT", "3"))
log = open(os.path.join(OUT, "timings.txt"), "w")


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
    status = cap.OpenFile(IN, "", None)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("open file: %s" % status)
    result = cap.OpenCapture(rd.ReplayOptions(), None)
    status, controller = result if isinstance(result, tuple) else (rd.ResultCode.Succeeded, result)
    if status != rd.ResultCode.Succeeded:
        raise RuntimeError("open capture: %s" % status)
    textures = {t.resourceId: t for t in controller.GetTextures()}
    actions = flatten(controller.GetRootActions(), [])
    by_eid = {a.eventId: a for a in actions}
    counters = controller.EnumerateCounters()
    if rd.GPUCounter.EventGPUDuration not in counters:
        raise RuntimeError("no EventGPUDuration counter on this replay")
    total = {}
    for _ in range(REPEAT):
        for r in controller.FetchCounters([rd.GPUCounter.EventGPUDuration]):
            v = r.value.d if r.value.d else float(r.value.u64)
            total[r.eventId] = total.get(r.eventId, 0.0) + v
    us = {eid: 1e6 * v / REPEAT for eid, v in total.items()}
    frame_us = sum(us.values())
    work = [a for a in actions if a.flags & (rd.ActionFlags.Drawcall | rd.ActionFlags.Dispatch | rd.ActionFlags.Clear)]
    say("capture", os.path.basename(IN), "| actions", len(actions), "timed events", len(us), "| frame %.1f us" % frame_us,
        "(sum of the events, %d replays averaged)" % REPEAT)

    passes = []  # [target, first eid, last eid, draws, us]
    for a in work:
        target = a.outputs[0] if len(a.outputs) and a.outputs[0] != rd.ResourceId.Null() else a.depthOut
        t_us = us.get(a.eventId, 0.0)
        if passes and passes[-1][0] == target:
            passes[-1][2] = a.eventId
            passes[-1][3] += 1
            passes[-1][4] += t_us
        else:
            passes.append([target, a.eventId, a.eventId, 1, t_us])

    def desc(target):
        t = textures.get(target)
        return "%dx%d %s msaa%d" % (t.width, t.height, t.format.Name(), t.msSamp) if t else "?"

    say("passes", len(passes))
    for i, (target, first, last, count, t_us) in enumerate(passes):
        say("%3d events %6d-%6d draws %5d target %6d %-34s %9.1f us %5.1f %%"
            % (i, first, last, count, int(target), desc(target), t_us, 100.0 * t_us / max(frame_us, 1e-9)))
    say("")
    say("by time:")
    for i, p in sorted(enumerate(passes), key=lambda ip: -ip[1][4])[:30]:
        target, first, last, count, t_us = p
        say("%3d events %6d-%6d draws %5d %-34s %9.1f us %5.1f %%"
            % (i, first, last, count, desc(target), t_us, 100.0 * t_us / max(frame_us, 1e-9)))
    say("")
    say("heaviest draws:")
    owner = {}
    for i, (target, first, last, count, t_us) in enumerate(passes):
        for eid in range(first, last + 1):
            owner[eid] = i
    for eid, t_us in sorted(us.items(), key=lambda kv: -kv[1])[:25]:
        a = by_eid.get(eid)
        name = a.GetName(controller.GetStructuredFile()) if a else "?"
        say("event %6d %9.1f us pass %3s %s" % (eid, t_us, owner.get(eid, "-"), name[:90]))
    controller.Shutdown()
    cap.Shutdown()
except Exception:
    say(traceback.format_exc())
log.close()
os._exit(0)

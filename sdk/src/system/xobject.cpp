/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <mutex>
#include <vector>
#include <algorithm>  // MPayne3-nx: the wait census (kernel_wait_census_s)
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <rex/latched_switch.h>  // port 459
#include <rex/logging.h>         // MPayne3-nx: the wait census
#include <rex/thread.h>

#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/logging.h>  // port 534
#include <rex/memory/utils.h>
#include <rex/stream.h>
#include <rex/system/thread_state.h>
#include <rex/system/kernel_state.h>
#include <rex/system/util/string_utils.h>  // For TranslateAnsiStringAddress
#include <rex/system/wait_registry.h>
#include <rex/system/xobject.h>
#include <rex/system/stale_stash_rule.h>  // port 534 (tested)
// #include <rex/kernel/xboxkrnl/private.h>  // TODO: JIT only
#include <rex/system/xenumerator.h>
#include <rex/system/xevent.h>
#include <rex/system/xfile.h>
#include <rex/system/xmodule.h>
#include <rex/system/xmutant.h>
#include <rex/system/xnotifylistener.h>
#include <rex/system/xsemaphore.h>
#include <rex/system/xsymboliclink.h>
#include <rex/system/xthread.h>
#include <rex/sys_counters.h>

#include "global_lock_spin.h"

// Port 534 (wwe2k14-nx, its 7a289a92; rex/system/stale_stash_rule.h): a stashed handle is answered for an event,
// mutant or semaphore header only when it names a live object of that kind; a critical section's initialisation clears
// the wait list words (kernel/xboxkrnl/xboxkrnl_rtl.cpp).
REXCVAR_DEFINE_BOOL(kernel_stale_stash_check, true, "Kernel",
                    "A dispatcher header's stashed handle (memory that once held a kernel object) is used for an "
                    "event, mutant or semaphore only when it names a live object of that kind, else a new object "
                    "replaces it; a critical section's initialisation clears its stash, as the 360 kernel's does. "
                    "false: any stash is used as it is (a reused section could signal another object)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// Port 472: see SetMutexReleasedDuringGuestWaits (rex/system/xobject.h).
namespace {
thread_local std::mutex* t_mutex_released_during_waits = nullptr;
// Gives the thread's mutex up for one blocking wait (none for a poll, which does not block).
class GuestWaitRelease {
 public:
  explicit GuestWaitRelease(bool blocks) : mutex_(blocks ? t_mutex_released_during_waits : nullptr) {
    if (mutex_)
      mutex_->unlock();
  }
  ~GuestWaitRelease() {
    if (mutex_)
      mutex_->lock();
  }
  GuestWaitRelease(const GuestWaitRelease&) = delete;
  GuestWaitRelease& operator=(const GuestWaitRelease&) = delete;

 private:
  std::mutex* mutex_;
};
}  // namespace

void rex::system::SetMutexReleasedDuringGuestWaits(std::mutex* mutex) {
  t_mutex_released_during_waits = mutex;
}

// Port 166 (from fnxf_xiii): a wait with an absolute timeout (a guest system time) waits until that time; it timed out
// at once before (0 ms). A fix, so off by default here.
REXCVAR_DEFINE_BOOL(banjo_wait_absolute_timeouts, false, "Kernel",
                    "A guest wait with an absolute timeout waits until that time by the guest clock (off: it times out "
                    "at once, as before)");

// Port 167 (from fnxf_xiii, its notes of 2026-10-22 and 10-25): wait_registry.h WaitGuestCallers.
void rex::system::waitreg::WaitGuestCallers(uint32_t out[5]) {
  for (int i = 0; i < 5; ++i)
    out[i] = 0;
  auto* thread = rex::system::XThread::GetCurrentThread();
  auto* ts = rex::runtime::ThreadState::Get();
  if (!thread || !ts || !ts->context() || !thread->is_guest_thread())
    return;
  out[0] = uint32_t(ts->context()->lr);
  // The guest stack's back chain: each frame's word 0 is the caller's r1, and a function that calls saves its LR at
  // -8 from that. Only inside the thread's own stack (KTHREAD stack_limit..stack_base): the outermost frame's back
  // chain points at the stack's top, past which nothing is mapped (fnxf_xiii read guest 0x70300000 there and faulted).
  auto* kt = thread->guest_object<rex::system::X_KTHREAD>();
  const uint32_t stack_high = kt ? uint32_t(kt->stack_base) : 0, stack_low = kt ? uint32_t(kt->stack_limit) : 0;
  auto in_stack = [&](uint32_t a) { return stack_low && a >= stack_low && a + 4 <= stack_high; };
  auto* mem = rex::system::kernel_state()->memory();
  uint32_t frame = ts->context()->r1.u32;
  for (int i = 1; i < 5 && in_stack(frame); ++i) {
    const uint32_t prev = rex::memory::load_and_swap<uint32_t>(mem->TranslateVirtual(frame));
    if (prev <= frame || !in_stack(prev - 8))
      break;
    out[i] = rex::memory::load_and_swap<uint32_t>(mem->TranslateVirtual(prev - 8));
    frame = prev;
  }
}

// MPayne3-nx (2026-12-10/11): the wait census, for the fights' main thread, which waits 25 % of a heavy frame: the
// profile's host stacks stop at the nearest guest function (the generated code keeps no frame pointer), so they say
// that it waits (the game's semaphore helper sub_82C65938, WaitForMultipleObjects) but not for what. With
// kernel_wait_census_s = N, each guest thread sums its waits (XObject::Wait, WaitMultiple, SignalAndWait; polls with a
// timeout of 0 too, and the SDK's yield or sleep after a timeout, MaybeYield, inside the time) by where they come
// from. The guest's own stack cannot say (this build's generated calls set no guest LR, so every saved LR is 0: run
// WC_dk), so the key is the first code addresses on the host stack above the wait (waitreg::ScanHostReturns: the
// generated functions' return addresses, as offsets into the ELF; tools/wait_census_log.py names them). A wait that an
// object ended notes who last set or released that object: the thread and the code addresses above its set
// (CensusNoteSignal, from every event set and pulse, semaphore and mutant release). Every N seconds a thread that
// waits logs its "[wait census]" lines (from its own next wait: a thread that stopped waiting logs nothing).
// Diagnostics only: the guest sees the same results; the counting adds a little time to each wait and each signal.
REXCVAR_DEFINE_INT32(kernel_wait_census_s, 0, "Kernel",
                     "Diagnostics (MPayne3-nx): every N seconds each guest thread that waited logs [wait census] "
                     "lines: its wait time by where it waits (code addresses on the host stack), the object, polls and "
                     "timeouts, and who last set or released the object. The guest sees the same results. 0: off");

// MPayne3-nx (2026-12-15): the sums say what a thread waits for, not which of those waits the frame is made of: a job the
// main thread waits for may itself have started late. With kernel_wait_trace_ms = N (and kernel_wait_census_s = S), the
// first N ms of every S seconds are written down event by event: each guest wait with its begin, its end, the thread's
// CPU time at both and the object that ended it, and each set and release with its time, thread and place. The log's
// "[wait trace]" lines of one window are enough to walk the critical path backwards (tools/wait_path.py): from the main
// thread's last instruction to the wait before it, to the thread that ended that wait, and so on. Diagnostics only.
REXCVAR_DEFINE_INT32(kernel_wait_trace_ms, 0, "Kernel",
                     "Diagnostics (MPayne3-nx), with kernel_wait_census_s = S: the first N ms of every S seconds, each "
                     "guest wait and each set or release is logged with its times ([wait trace] lines; "
                     "tools/wait_path.py). The guest sees the same results. 0: off");

namespace rex::system::waitreg {
int64_t CensusPeriodNs();
namespace {

constexpr int kCensusLabels = 256;
char g_census_label[kCensusLabels][48];
std::atomic<int> g_census_labels{0};
thread_local int t_census_label = -1;  // -1: not yet, -2: none

// The calling thread's index in the labels (its name when it first waited or signalled; host threads too).
int CensusLabel() {
  if (t_census_label != -1) return t_census_label;
  t_census_label = -2;
  const int i = g_census_labels.fetch_add(1, std::memory_order_relaxed);
  if (i < kCensusLabels) {
    auto* thread = XThread::GetCurrentThread();
    auto* host = rex::thread::Thread::GetCurrentThread();
    std::string name = thread && thread->thread() ? thread->thread()->name() : host ? host->name() : std::string("host");
    std::snprintf(g_census_label[i], sizeof(g_census_label[i]), "%s", name.c_str());
    t_census_label = i;
  }
  return t_census_label;
}

const char* CensusLabelName(int label) { return label >= 0 ? g_census_label[label] : "?"; }

constexpr int kWaitWords = 12;  // code addresses a wait is keyed on
constexpr int kSetWords = 10;   // code addresses noted for a set

// Who last set or released each object, by its first handle.
struct CensusSignal {
  std::atomic<uint32_t> handle{0};
  std::atomic<int32_t> label{-2};
  std::atomic<uint32_t> where[kSetWords] = {};
};
constexpr size_t kCensusSignals = 4096;  // a power of two
CensusSignal g_census_signals[kCensusSignals];

CensusSignal* CensusSignalOf(uint32_t handle, bool claim) {
  const size_t home = size_t((handle * 0x9E3779B1u) >> 20) & (kCensusSignals - 1);
  for (size_t i = 0; i < 8; ++i) {
    CensusSignal& e = g_census_signals[(home + i) & (kCensusSignals - 1)];
    uint32_t cur = e.handle.load(std::memory_order_relaxed);
    if (cur == handle) return &e;
    if (cur == 0) {
      if (!claim) return nullptr;
      if (e.handle.compare_exchange_strong(cur, handle, std::memory_order_relaxed) || cur == handle) return &e;
    }
  }
  return nullptr;
}

constexpr int kCensusEntries = 256;  // a power of two
struct CensusEntry {
  uint32_t key[kWaitWords];
  bool used;
  uint32_t type, handle, objects;
  uint32_t waits, polls, timeouts;
  uint64_t ns, max_ns;
  int32_t set_label;
  uint32_t set_where[kSetWords];
  uint32_t set_seen;
};
struct CensusTable {
  CensusEntry e[kCensusEntries];
  uint64_t start_ns;
  uint32_t dropped;
};
thread_local std::unique_ptr<CensusTable> t_census;

const char* CensusTypeName(uint32_t type) {
  static const char* kNames[] = {"undefined", "enumerator", "event",  "file",    "iocompletion",
                                 "module",    "mutant",     "notify", "semaphore", "session",
                                 "socket",    "symlink",    "thread", "timer"};
  return type < sizeof(kNames) / sizeof(kNames[0]) ? kNames[type] : "?";
}

std::string CensusWords(const uint32_t* words, int count) {
  std::string s;
  for (int i = 0; i < count && words[i] != 0; ++i) {
    if (i) s += ' ';
    s += fmt::format("{:x}", words[i]);
  }
  return s.empty() ? std::string("-") : s;
}

void CensusPrint(CensusTable& t, uint64_t now) {
  const double secs = double(now - t.start_ns) / 1e9;
  uint64_t total = 0;
  uint64_t waits = 0, polls = 0;
  static thread_local int order[kCensusEntries];
  int n = 0;
  for (int i = 0; i < kCensusEntries; ++i) {
    if (!t.e[i].used) continue;
    total += t.e[i].ns;
    waits += t.e[i].waits;
    polls += t.e[i].polls;
    order[n++] = i;
  }
  if (secs <= 0.0 || (double(total) / 1e6 / secs < 0.5 && double(polls) / secs < 50.0)) return;
  std::sort(order, order + n, [&](int a, int b) { return t.e[a].ns > t.e[b].ns; });
  auto* thread = XThread::GetCurrentThread();
  const std::string name =
      thread && thread->thread() ? thread->thread()->name() : std::string(CensusLabelName(CensusLabel()));
  REXLOG_INFO("[wait census] {} (system id {}): {:.1f} s, {:.2f} ms a second waiting, {:.0f} waits and {:.0f} polls a "
              "second{}",
              name, rex::thread::current_thread_system_id(), secs, double(total) / 1e6 / secs, double(waits) / secs,
              double(polls) / secs, t.dropped ? fmt::format(" ({} not counted: table full)", t.dropped) : std::string());
  int shown = 0;
  for (int k = 0; k < n && shown < 14; ++k) {
    const CensusEntry& e = t.e[order[k]];
    const double ms_s = double(e.ns) / 1e6 / secs;
    if (ms_s < 0.1 && double(e.polls) / secs < 50.0) continue;
    ++shown;
    std::string set_by = e.set_seen ? fmt::format("set by {} [{}] ({} of {})", CensusLabelName(e.set_label),
                                                  CensusWords(e.set_where, kSetWords), e.set_seen, e.waits + e.polls)
                                    : std::string("no set seen");
    REXLOG_INFO("[wait census]   {:6.2f} ms/s  {:6.0f} waits/s {:6.0f} polls/s {:6.0f} timeouts/s  max {:6.2f} ms  {} "
                "{:08X}{}  at [{}]  {}",
                ms_s, double(e.waits) / secs, double(e.polls) / secs, double(e.timeouts) / secs,
                double(e.max_ns) / 1e6, CensusTypeName(e.type), e.handle,
                e.objects > 1 ? fmt::format(" (+{})", e.objects - 1) : std::string(), CensusWords(e.key, kWaitWords),
                set_by);
  }
}

// --- the wait trace (kernel_wait_trace_ms) ---
constexpr int kTraceWords = 6;    // code addresses kept for an event
constexpr int kTraceHandles = 8;  // objects of one wait kept
struct TraceEvent {
  uint64_t t0, t1;      // a wait's begin and end; a signal's time (t1 = 0)
  uint64_t cpu0, cpu1;  // the thread's CPU time then (ticks of 19.2 MHz on the Switch)
  uint32_t handles[kTraceHandles];
  uint32_t ended_by;
  int32_t label;
  uint16_t objects, type;
  uint8_t timed_out;
  std::atomic<uint8_t> ready;
  uint32_t where[kTraceWords];
};
constexpr uint32_t kTraceEvents = 1u << 15;
std::unique_ptr<TraceEvent[]> g_trace;
std::atomic<uint32_t> g_trace_next{0};
std::atomic<uint64_t> g_trace_window{0};   // the window the buffer holds (its start / the period)
std::atomic<uint64_t> g_trace_printed{0};  // the last window printed

int64_t TraceNs() {
  static const int64_t ns = [] {
    const int32_t ms = REXCVAR_GET(kernel_wait_trace_ms);
    if (ms <= 0) return int64_t(0);
    g_trace = std::make_unique<TraceEvent[]>(kTraceEvents);
    REXLOG_INFO("[wait trace] on: the first {} ms of every census period", ms);
    return int64_t(ms) * 1000000;
  }();
  return ns;
}

// An event's slot when the time is inside a window (nullptr: outside, or the buffer is full).
TraceEvent* TraceSlot(uint64_t now) {
  const int64_t length = TraceNs();
  if (length == 0) return nullptr;
  const uint64_t period = uint64_t(CensusPeriodNs());
  if (period == 0 || now % period >= uint64_t(length)) return nullptr;
  const uint64_t window = now / period;
  uint64_t held = g_trace_window.load(std::memory_order_acquire);
  if (held != window) {
    // A new window: the first event of it empties the buffer (the last one was printed long ago).
    if (held > window || !g_trace_window.compare_exchange_strong(held, window, std::memory_order_acq_rel)) {
      if (g_trace_window.load(std::memory_order_acquire) != window) return nullptr;
    } else {
      g_trace_next.store(0, std::memory_order_release);
    }
  }
  const uint32_t i = g_trace_next.fetch_add(1, std::memory_order_acq_rel);
  if (i >= kTraceEvents) return nullptr;
  TraceEvent& e = g_trace[i];
  e.ready.store(0, std::memory_order_relaxed);
  return &e;
}

// Prints a finished window, once, from whichever thread's wait comes first after it.
void TraceMaybePrint(uint64_t now) {
  const int64_t length = TraceNs();
  if (length == 0) return;
  const uint64_t period = uint64_t(CensusPeriodNs());
  if (now % period < uint64_t(length) + 50000000) return;  // (50 ms for waits that began inside it)
  const uint64_t window = g_trace_window.load(std::memory_order_acquire);
  uint64_t printed = g_trace_printed.load(std::memory_order_relaxed);
  if (window == 0 || printed == window ||
      !g_trace_printed.compare_exchange_strong(printed, window, std::memory_order_acq_rel))
    return;
  const uint32_t n = std::min(g_trace_next.load(std::memory_order_acquire), kTraceEvents);
  const uint64_t start = window * period;
  auto us = [&](uint64_t t) { return t == 0 ? 0.0 : double(int64_t(t - start)) / 1000.0; };
  REXLOG_INFO("[wait trace] window {} of {} ms: {} events{}", window, length / 1000000, n,
              n == kTraceEvents ? " (the buffer was full)" : "");
  const int labels = std::min(g_census_labels.load(std::memory_order_relaxed), kCensusLabels);
  for (int i = 0; i < labels; ++i) REXLOG_INFO("[wait trace] L {} {}", i, g_census_label[i]);
  for (uint32_t i = 0; i < n; ++i) {
    const TraceEvent& e = g_trace[i];
    if (!e.ready.load(std::memory_order_acquire)) continue;
    if (e.t1 == 0) {
      REXLOG_INFO("[wait trace] S {} {:.1f} {:.1f} {:08X} [{}]", e.label, us(e.t0), double(e.cpu0) / 19.2, e.handles[0],
                  CensusWords(e.where, kTraceWords));
    } else {
      REXLOG_INFO("[wait trace] W {} {:.1f} {:.1f} {:.1f} {:.1f} {} {} {:08X} {} [{}] [{}]", e.label, us(e.t0), us(e.t1),
                  double(e.cpu0) / 19.2, double(e.cpu1) / 19.2, CensusTypeName(e.type), e.objects, e.ended_by,
                  e.timed_out, CensusWords(e.handles, kTraceHandles), CensusWords(e.where, kTraceWords));
    }
  }
}

}  // namespace

void CensusNoteSignal(uint32_t handle, uint32_t kind) {
  (void)kind;
  CensusSignal* r = CensusSignalOf(handle, true);
  if (r == nullptr) return;
  uint32_t where[kSetWords] = {};
  ScanHostReturns(where, kSetWords);
  if (TraceNs() != 0) {  // MPayne3-nx (2026-12-15): kernel_wait_trace_ms
    const uint64_t now = NowNs();
    if (TraceEvent* e = TraceSlot(now)) {
      e->t0 = now;
      e->t1 = 0;
      e->cpu0 = ThreadCpuTicks();
      e->handles[0] = handle;
      e->label = CensusLabel();
      std::memcpy(e->where, where, sizeof(e->where));
      e->ready.store(1, std::memory_order_release);
    }
  }
  r->label.store(CensusLabel(), std::memory_order_relaxed);
  for (int i = 0; i < kSetWords; ++i)
    r->where[i].store(where[i], std::memory_order_relaxed);
}

// One finished wait for the trace (kernel_wait_trace_ms); polls are left out.
void TraceWait(const uint32_t where[kWaitWords], const uint32_t* handles, uint32_t objects, uint32_t type,
               bool timed_out, uint32_t ended_by, uint64_t t0, uint64_t t1, uint64_t cpu0) {
  if (TraceEvent* e = TraceSlot(t1)) {
    e->t0 = t0;
    e->t1 = t1;
    e->cpu0 = cpu0;
    e->cpu1 = ThreadCpuTicks();
    std::memcpy(e->handles, handles, sizeof(e->handles));
    e->ended_by = ended_by;
    e->label = CensusLabel();
    e->objects = uint16_t(objects);
    e->type = uint16_t(type);
    e->timed_out = timed_out;
    std::memcpy(e->where, where, sizeof(e->where));
    e->ready.store(1, std::memory_order_release);
  }
  TraceMaybePrint(t1);
}

// The census's period in nanoseconds (0: off), read once (the first wait comes after the settings are read).
int64_t CensusPeriodNs() {
  static const int64_t period = [] {
    const int32_t s = REXCVAR_GET(kernel_wait_census_s);
    if (s <= 0) return int64_t(0);
    g_census_on.store(true, std::memory_order_relaxed);
    REXLOG_INFO("[wait census] on: every {} s, each guest thread's waits by the code addresses above them", s);
    return int64_t(s) * 1000000000;
  }();
  return period;
}

void CensusRecord(const uint32_t where[kWaitWords], uint32_t handle, uint32_t type, uint32_t objects, bool poll,
                  bool timed_out, uint32_t ended_by, uint64_t t0, uint64_t t1) {
  if (!t_census) {
    t_census = std::make_unique<CensusTable>();
    std::memset(t_census.get(), 0, sizeof(CensusTable));
    t_census->start_ns = t0;
  }
  CensusTable& t = *t_census;
  uint32_t h = 0;
  for (int i = 0; i < kWaitWords; ++i)
    h = (h ^ where[i]) * 0x9E3779B1u;
  h ^= h >> 15;
  CensusEntry* e = nullptr;
  for (int p = 0; p < kCensusEntries; ++p) {
    CensusEntry& c = t.e[(h + uint32_t(p)) & (kCensusEntries - 1)];
    if (!c.used) {
      std::memset(&c, 0, sizeof(c));
      c.used = true;
      std::memcpy(c.key, where, sizeof(c.key));
      c.set_label = -2;
      e = &c;
      break;
    }
    if (std::memcmp(c.key, where, sizeof(c.key)) == 0) {
      e = &c;
      break;
    }
  }
  if (e == nullptr) {
    ++t.dropped;
  } else {
    e->type = type;
    e->handle = handle;
    e->objects = objects;
    if (poll)
      ++e->polls;
    else
      ++e->waits;
    if (timed_out) ++e->timeouts;
    const uint64_t dt = t1 - t0;
    e->ns += dt;
    if (dt > e->max_ns) e->max_ns = dt;
    if (ended_by != 0) {
      if (CensusSignal* r = CensusSignalOf(ended_by, false)) {
        e->set_label = r->label.load(std::memory_order_relaxed);
        for (int i = 0; i < kSetWords; ++i)
          e->set_where[i] = r->where[i].load(std::memory_order_relaxed);
        ++e->set_seen;
      }
    }
  }
  if (int64_t(t1 - t.start_ns) >= CensusPeriodNs()) {
    CensusPrint(t, t1);
    std::memset(t.e, 0, sizeof(t.e));
    t.dropped = 0;
    t.start_ns = t1;
  }
}

}  // namespace rex::system::waitreg

namespace {
// One wait's census record (MPayne3-nx, kernel_wait_census_s): from its start to the return, MaybeYield included.
class CensusScope {
 public:
  CensusScope(rex::system::XObject* first, uint32_t objects, bool poll) {
    if (rex::system::waitreg::CensusPeriodNs() == 0) return;
    on_ = true;
    poll_ = poll;
    objects_ = objects;
    if (first != nullptr) {
      auto& handles = first->handles();
      handle_ = handles.empty() ? 0u : uint32_t(handles[0]);
      type_ = uint32_t(first->type());
    }
    rex::system::waitreg::ScanHostReturns(where_, rex::system::waitreg::kWaitWords);
    if (rex::system::waitreg::TraceNs() != 0 && !poll) {  // MPayne3-nx (2026-12-15): kernel_wait_trace_ms
      trace_ = true;
      handles_[0] = handle_;
      cpu0_ = rex::system::waitreg::ThreadCpuTicks();
    }
    t0_ = rex::system::waitreg::NowNs();
  }
  // Every object of a WaitMultiple (the trace's: a wait for all ends with the last of them).
  void Objects(rex::system::XObject** objects, uint32_t count) {
    if (!trace_) return;
    for (uint32_t i = 0; i < count && i < uint32_t(rex::system::waitreg::kTraceHandles); ++i) {
      auto& handles = objects[i]->handles();
      handles_[i] = handles.empty() ? 0u : uint32_t(handles[0]);
    }
  }
  void EndedBy(rex::system::XObject* object) {
    if (on_ && object != nullptr) {
      auto& handles = object->handles();
      ended_by_ = handles.empty() ? 0u : uint32_t(handles[0]);
    }
  }
  void TimedOut() { timed_out_ = true; }
  ~CensusScope() {
    if (!on_) return;
    const uint64_t t1 = rex::system::waitreg::NowNs();
    if (trace_)
      rex::system::waitreg::TraceWait(where_, handles_, objects_, type_, timed_out_, ended_by_, t0_, t1, cpu0_);
    rex::system::waitreg::CensusRecord(where_, handle_, type_, objects_, poll_, timed_out_, ended_by_, t0_, t1);
  }

 private:
  bool on_ = false, poll_ = false, timed_out_ = false;
  uint32_t where_[rex::system::waitreg::kWaitWords] = {};
  uint32_t handle_ = 0, type_ = 0, objects_ = 1, ended_by_ = 0;
  uint64_t t0_ = 0;
  bool trace_ = false;
  uint32_t handles_[rex::system::waitreg::kTraceHandles] = {};
  uint64_t cpu0_ = 0;
};
}  // namespace

REXCVAR_DECLARE(bool, kernel_handle_lookup_striped);  // port 401: system/util/object_table.cpp

namespace rex::system {

void ApplyGuestCoreLayoutAtWait();  // dishonored-nx (sa2-nx's; port 103): xthread.cpp, RexSetGuestThreadCoreLayout

XObject::XObject(Type type) : kernel_state_(nullptr), pointer_ref_count_(1), type_(type) {
  handles_.reserve(10);
}

XObject::XObject(KernelState* kernel_state, Type type)
    : kernel_state_(kernel_state),
      type_(type),
      pointer_ref_count_(1),
      guest_object_ptr_(0),
      allocated_guest_object_(false) {
  handles_.reserve(10);

  // TODO: Assert kernel_state != nullptr in this constructor.
  if (kernel_state) {
    kernel_state->object_table()->AddHandle(this, nullptr);
  }
}

XObject::~XObject() {
  // TODO: these are being asserted true... find out why
  // assert_true(handles_.empty());
  // assert_zero(pointer_ref_count_);

  if (allocated_guest_object_) {
    uint32_t ptr = guest_object_ptr_ - sizeof(X_OBJECT_HEADER);
    auto header = memory()->TranslateVirtual<X_OBJECT_HEADER*>(ptr);

    // Free the object creation info
    if (header->object_type_ptr) {
      memory()->SystemHeapFree(header->object_type_ptr);
    }

    memory()->SystemHeapFree(ptr);
  }
}

rex::Runtime* XObject::emulator() const {
  return kernel_state_->emulator_;
}
KernelState* XObject::kernel_state() const {
  return kernel_state_;
}
rex::memory::Memory* XObject::memory() const {
  return kernel_state_->memory();
}

XObject::Type XObject::type() const {
  return type_;
}

void XObject::RetainHandle() {
  kernel_state_->object_table()->RetainHandle(handles_[0]);
}

bool XObject::ReleaseHandle() {
  // FIXME: Return true when handle is actually released.
  return kernel_state_->object_table()->ReleaseHandle(handles_[0]) == X_STATUS_SUCCESS;
}

X_STATUS XObject::Delete() {
  if (kernel_state_ == nullptr) {
    // Fake return value for api-scanner
    return X_STATUS_SUCCESS;
  } else {
    if (!name_.empty()) {
      kernel_state_->object_table()->RemoveNameMapping(name_);
    }
    return kernel_state_->object_table()->RemoveHandle(handles_[0]);
  }
}

bool XObject::SaveObject(stream::ByteStream* stream) {
  stream->Write<uint32_t>(allocated_guest_object_);
  stream->Write<uint32_t>(guest_object_ptr_);

  stream->Write(uint32_t(handles_.size()));
  stream->Write(&handles_[0], handles_.size() * sizeof(X_HANDLE));

  return true;
}

bool XObject::RestoreObject(stream::ByteStream* stream) {
  allocated_guest_object_ = stream->Read<uint32_t>() > 0;
  guest_object_ptr_ = stream->Read<uint32_t>();

  handles_.resize(stream->Read<uint32_t>());
  stream->Read(&handles_[0], handles_.size() * sizeof(X_HANDLE));

  // Restore our pointer to our handles in the object table.
  for (size_t i = 0; i < handles_.size(); i++) {
    kernel_state_->object_table()->RestoreHandle(handles_[i], this);
  }

  return true;
}

object_ref<XObject> XObject::Restore(KernelState* kernel_state, Type type,
                                     stream::ByteStream* stream) {
  switch (type) {
    case Type::Enumerator:
      break;
    case Type::Event:
      return XEvent::Restore(kernel_state, stream);
    case Type::File:
      return XFile::Restore(kernel_state, stream);
    case Type::IOCompletion:
      break;
    case Type::Module:
      return XModule::Restore(kernel_state, stream);
    case Type::Mutant:
      return XMutant::Restore(kernel_state, stream);
    case Type::NotifyListener:
      return XNotifyListener::Restore(kernel_state, stream);
    case Type::Semaphore:
      return XSemaphore::Restore(kernel_state, stream);
    case Type::Session:
      break;
    case Type::Socket:
      break;
    case Type::SymbolicLink:
      return XSymbolicLink::Restore(kernel_state, stream);
    case Type::Thread:
      return XThread::Restore(kernel_state, stream);
    case Type::Timer:
      break;
    case Type::Undefined:
      break;
  }

  assert_always("No restore handler exists for this object!");
  return nullptr;
}

void XObject::SetAttributes(uint32_t obj_attributes_ptr) {
  if (!obj_attributes_ptr) {
    return;
  }

  auto name = util::TranslateAnsiStringAddress(
      memory(),
      memory::load_and_swap<uint32_t>(memory()->TranslateVirtual(obj_attributes_ptr + 4)));
  if (!name.empty()) {
    name_ = std::string(name);
    kernel_state_->object_table()->AddNameMapping(name_, handles_[0]);
  }
}

uint32_t XObject::TimeoutTicksToMs(int64_t timeout_ticks) {
  if (timeout_ticks > 0) {
    // Absolute time, based on January 1, 1601.
    if (REXCVAR_GET(banjo_wait_absolute_timeouts)) {
      // Port 166 (from fnxf_xiii): the time left until then by the guest system clock (0 when it has passed).
      const int64_t now = static_cast<int64_t>(rex::chrono::Clock::QueryGuestSystemTime());
      if (timeout_ticks <= now)
        return 0;
      const uint64_t ms = static_cast<uint64_t>(timeout_ticks - now) / 10000;
      return ms >= 0xFFFFFFFEull ? 0xFFFFFFFEu : static_cast<uint32_t>(ms);
    }
    // TODO(benvanik): convert time to relative time.
    assert_always();
    return 0;
  } else if (timeout_ticks < 0) {
    // Relative time.
    return (uint32_t)(-timeout_ticks / 10000);  // Ticks -> MS
  } else {
    return 0;
  }
}

X_STATUS XObject::Wait(uint32_t wait_reason, uint32_t processor_mode, uint32_t alertable,
                       uint64_t* opt_timeout) {
  ApplyGuestCoreLayoutAtWait();  // dishonored-nx (sa2-nx's; port 103)
  REX_SYS_CENSUS(rex::syscount::kCensusWait, 1);
  if (type_ == Type::Mutant) REX_SYS_CENSUS(rex::syscount::kCensusMutantWait, 1);  // port 405
  auto wait_handle = GetWaitHandle();
  if (!wait_handle) {
    // Object doesn't support waiting.
    return X_STATUS_SUCCESS;
  }

  auto timeout_ms = opt_timeout ? std::chrono::milliseconds(chrono::Clock::ScaleGuestDurationMillis(
                                      TimeoutTicksToMs(*opt_timeout)))
                                : std::chrono::milliseconds::max();

  XThread::CheckTitleTermination();
  CensusScope census(this, 1, timeout_ms.count() == 0);  // MPayne3-nx (2026-12-10): kernel_wait_census_s
  // blur-nx (2026-11-14, rex/system/wait_registry.h): the stall dumps' record of a blocked wait (polls are not marked).
  waitreg::Begin(handles_.empty() ? 0u : uint32_t(handles_[0]), uint32_t(type_), 1, waitreg::kWaitOne,
                 opt_timeout ? int64_t(timeout_ms.count()) : -1);
  // Port 592 (Theft4-NX U45): the object's guest address (an event inside a guest critical section: the dump names the
  // section's owner) and this thread's KTHREAD, while the watchdog notes the waits (timeout 0: Begin noted nothing).
  if (waitreg::ObjectNotesOn() && timeout_ms.count() != 0) [[unlikely]] {
    XThread* self = XThread::IsInThread() ? XThread::GetCurrentThread() : nullptr;
    waitreg::NoteObjectSlow(guest_object_ptr_,
                            guest_object_ptr_ ? memory()->TranslateVirtual<const uint8_t*>(guest_object_ptr_) : nullptr,
                            self ? self->guest_object() : 0u);
  }
  auto result = [&] {
    const GuestWaitRelease release(timeout_ms.count() != 0);  // port 472
    return rex::thread::Wait(wait_handle, alertable ? true : false, timeout_ms);
  }();
  waitreg::End();
  XThread::CheckTitleTermination();
  // blur-nx (2026-11-13, #57 / #34's census, PC): polls, and their timeouts.
  const bool poll = timeout_ms.count() == 0;
  if (poll) REX_SYS_CENSUS(rex::syscount::kCensusWaitPoll, 1);
  switch (result) {
    case rex::thread::WaitResult::kSuccess:
      REX_SYS_CENSUS(rex::syscount::kCensusWaitSignalled, 1);
      census.EndedBy(this);
      WaitCallback();
      return X_STATUS_SUCCESS;
    case rex::thread::WaitResult::kUserCallback:
      // Or X_STATUS_ALERTED?
      return X_STATUS_USER_APC;
    case rex::thread::WaitResult::kTimeout:
      if (poll) REX_SYS_CENSUS(rex::syscount::kCensusWaitPollTimeout, 1);
      census.TimedOut();
      rex::thread::MaybeYield();
      return X_STATUS_TIMEOUT;
    default:
    case rex::thread::WaitResult::kAbandoned:
    case rex::thread::WaitResult::kFailed:
      return X_STATUS_ABANDONED_WAIT_0;
  }
}

X_STATUS XObject::SignalAndWait(XObject* signal_object, XObject* wait_object, uint32_t wait_reason,
                                uint32_t processor_mode, uint32_t alertable,
                                uint64_t* opt_timeout) {
  ApplyGuestCoreLayoutAtWait();  // dishonored-nx (sa2-nx's; port 103)
  if (wait_object->type() == Type::Event) {  // port 405: thread_event_pulse_exact's arm acts on these
    REX_SYS_CENSUS(rex::syscount::kCensusSignalWaitEvent, 1);
    REX_SYS_SWITCH_COUNT(rex::syscount::kSwitchSignalWaitEvent, 1);
  }
  auto timeout_ms = opt_timeout ? std::chrono::milliseconds(chrono::Clock::ScaleGuestDurationMillis(
                                      TimeoutTicksToMs(*opt_timeout)))
                                : std::chrono::milliseconds::max();

  // blur-nx (2026-11-14, rex/system/wait_registry.h): the stall dumps' record of a blocked wait (polls are not marked).
  waitreg::NoteSignalOf(signal_object,
                        signal_object->type() == Type::Event ? uint32_t(waitreg::kSet) : uint32_t(waitreg::kRelease));
  CensusScope census(wait_object, 1, timeout_ms.count() == 0);  // MPayne3-nx (2026-12-10): kernel_wait_census_s
  waitreg::Begin(wait_object->handles_.empty() ? 0u : uint32_t(wait_object->handles_[0]), uint32_t(wait_object->type_), 1,
                 waitreg::kSignalAndWait, opt_timeout ? int64_t(timeout_ms.count()) : -1);
  auto result = [&] {
    const GuestWaitRelease release(timeout_ms.count() != 0);  // port 472
    return rex::thread::SignalAndWait(signal_object->GetWaitHandle(), wait_object->GetWaitHandle(),
                                      alertable ? true : false, timeout_ms);
  }();
  waitreg::End();
  switch (result) {
    case rex::thread::WaitResult::kSuccess:
      census.EndedBy(wait_object);
      wait_object->WaitCallback();
      return X_STATUS_SUCCESS;
    case rex::thread::WaitResult::kUserCallback:
      // Or X_STATUS_ALERTED?
      return X_STATUS_USER_APC;
    case rex::thread::WaitResult::kTimeout:
      census.TimedOut();
      rex::thread::MaybeYield();
      return X_STATUS_TIMEOUT;
    default:
    case rex::thread::WaitResult::kAbandoned:
    case rex::thread::WaitResult::kFailed:
      return X_STATUS_ABANDONED_WAIT_0;
  }
}

X_STATUS XObject::WaitMultiple(uint32_t count, XObject** objects, uint32_t wait_type,
                               uint32_t wait_reason, uint32_t processor_mode, uint32_t alertable,
                               uint64_t* opt_timeout) {
  ApplyGuestCoreLayoutAtWait();  // dishonored-nx (sa2-nx's; port 103)
  // port 59 (2026-11-10, from LostOdysseyRecomp 299ac550): no heap allocation per call: up to 64 objects
  // (the 360's MAXIMUM_WAIT_OBJECTS) on the stack, more on the heap as before (newlib's malloc has one lock
  // for every thread).
  rex::thread::WaitHandle* inline_handles[64];
  std::vector<rex::thread::WaitHandle*> heap_handles;
  rex::thread::WaitHandle** wait_handles = inline_handles;
  if (count > 64) {
    heap_handles.resize(count);
    wait_handles = heap_handles.data();
  }
  for (size_t i = 0; i < count; ++i) {
    wait_handles[i] = objects[i]->GetWaitHandle();
    assert_not_null(wait_handles[i]);
  }

  auto timeout_ms = opt_timeout ? std::chrono::milliseconds(chrono::Clock::ScaleGuestDurationMillis(
                                      TimeoutTicksToMs(*opt_timeout)))
                                : std::chrono::milliseconds::max();

  XThread::CheckTitleTermination();
  // MPayne3-nx (2026-12-10): kernel_wait_census_s
  CensusScope census(count == 0 ? nullptr : objects[0], count, timeout_ms.count() == 0);
  census.Objects(objects, count);
  // blur-nx (2026-11-14, rex/system/wait_registry.h): the stall dumps' record of a blocked wait (polls are not marked).
  waitreg::Begin(count == 0 || objects[0]->handles_.empty() ? 0u : uint32_t(objects[0]->handles_[0]),
                 count == 0 ? 0u : uint32_t(objects[0]->type_), count, wait_type ? waitreg::kWaitAny : waitreg::kWaitAll,
                 opt_timeout ? int64_t(timeout_ms.count()) : -1);
  if (wait_type) {
    auto result = [&] {
      const GuestWaitRelease release(timeout_ms.count() != 0);  // port 472
      return rex::thread::WaitAny(wait_handles, count, alertable ? true : false, timeout_ms);
    }();
    waitreg::End();
    XThread::CheckTitleTermination();
    switch (result.first) {
      case rex::thread::WaitResult::kSuccess:
        census.EndedBy(objects[result.second]);
        objects[result.second]->WaitCallback();

        return X_STATUS(result.second);
      case rex::thread::WaitResult::kUserCallback:
        // Or X_STATUS_ALERTED?
        return X_STATUS_USER_APC;
      case rex::thread::WaitResult::kTimeout:
        census.TimedOut();
        rex::thread::MaybeYield();
        return X_STATUS_TIMEOUT;
      default:
      case rex::thread::WaitResult::kAbandoned:
        return X_STATUS(X_STATUS_ABANDONED_WAIT_0 + result.second);
      case rex::thread::WaitResult::kFailed:
        return X_STATUS_UNSUCCESSFUL;
    }
  } else {
    auto result = [&] {
      const GuestWaitRelease release(timeout_ms.count() != 0);  // port 472
      return rex::thread::WaitAll(wait_handles, count, alertable ? true : false, timeout_ms);
    }();
    waitreg::End();
    XThread::CheckTitleTermination();
    switch (result) {
      case rex::thread::WaitResult::kSuccess:
        if (count != 0) census.EndedBy(objects[count - 1]);  // MPayne3-nx: the census notes the last object's setter
        for (uint32_t i = 0; i < count; i++) {
          objects[i]->WaitCallback();
        }

        return X_STATUS_SUCCESS;
      case rex::thread::WaitResult::kUserCallback:
        // Or X_STATUS_ALERTED?
        return X_STATUS_USER_APC;
      case rex::thread::WaitResult::kTimeout:
        census.TimedOut();
        rex::thread::MaybeYield();
        return X_STATUS_TIMEOUT;
      default:
      case rex::thread::WaitResult::kAbandoned:
      case rex::thread::WaitResult::kFailed:
        return X_STATUS_ABANDONED_WAIT_0;
    }
  }
}

uint8_t* XObject::CreateNative(uint32_t size) {
  auto global_lock = rex::thread::global_critical_region::AcquireDirect();

  uint32_t total_size = size + sizeof(X_OBJECT_HEADER);

  auto mem = memory()->SystemHeapAlloc(total_size);
  if (!mem) {
    // Out of memory!
    return nullptr;
  }

  allocated_guest_object_ = true;
  memory()->Zero(mem, total_size);
  SetNativePointer(mem + sizeof(X_OBJECT_HEADER), true);

  auto header = memory()->TranslateVirtual<X_OBJECT_HEADER*>(mem);

  auto object_type = memory()->SystemHeapAlloc(sizeof(X_OBJECT_TYPE));
  if (object_type) {
    // Set it up in the header.
    // Some kernel method is accessing this struct and dereferencing a member
    // @ offset 0x14
    header->object_type_ptr = object_type;
  }

  return memory()->TranslateVirtual(guest_object_ptr_);
}

void XObject::SetNativePointer(uint32_t native_ptr, bool uninitialized) {
  auto global_lock = rex::thread::global_critical_region::AcquireDirect();

  // If hit: We've already setup the native ptr with CreateNative!
  assert_zero(guest_object_ptr_);

  auto header = kernel_state_->memory()->TranslateVirtual<X_DISPATCH_HEADER*>(native_ptr);

  // Memory uninitialized, so don't bother with the check.
  if (!uninitialized) {
    assert_true(!(header->wait_list_blink & 0x1));
  }

  // Stash pointer in struct.
  // FIXME: This assumes the object has a dispatch header (some don't!)
  StashHandle(header, handle());

  guest_object_ptr_ = native_ptr;
}

namespace {

// Port 534: the stash rule's kind of an XObject (null: none).
StashKind StashKindOfObject(const XObject* object) {
  if (!object)
    return StashKind::kUnchecked;
  switch (object->type()) {
    case XObject::Type::Event:
      return StashKind::kEvent;
    case XObject::Type::Mutant:
      return StashKind::kMutant;
    case XObject::Type::Semaphore:
      return StashKind::kSemaphore;
    default:
      return StashKind::kUnchecked;
  }
}

bool StaleStashCheckOn() {
  static const bool on = REXCVAR_GET(kernel_stale_stash_check);
  return on;
}

}  // namespace

object_ref<XObject> XObject::GetNativeObject(KernelState* kernel_state, void* native_ptr,
                                             int32_t as_type) {
  assert_not_null(native_ptr);
  REX_SYS_CENSUS(rex::syscount::kCensusNativeObject, 1);

  // Unfortunately the XDK seems to inline some KeInitialize calls, meaning
  // we never see it and just randomly start getting passed events/timers/etc.
  // Luckily it seems like all other calls (Set/Reset/Wait/etc) are used and
  // we don't have to worry about PPC code poking the struct. Because of that,
  // we init on first use, store our handle in the struct, and dereference it
  // each time.
  // We identify this by setting wait_list_flink to a magic value. When set,
  // wait_list_blink will hold a handle to our object.

  auto header = reinterpret_cast<X_DISPATCH_HEADER*>(native_ptr);
  // Port 401 (sleeping-dogs-nx; with kernel_handle_lookup_striped, off): a header that already carries the stashed
  // handle's signature (StashHandle publishes it with a release store after the handle) is answered without the global
  // critical region.
  static std::atomic<int8_t> lock_free_latch{0};  // port 459: latched without a guard
  const bool lock_free = ::rex::LatchedFlag(lock_free_latch, [&] { return bool(REXCVAR_GET(kernel_handle_lookup_striped)); });
  constexpr uint32_t kSigBe = rex::byte_swap(static_cast<uint32_t>(kXObjSignature));
  if (lock_free && (reinterpret_cast<uintptr_t>(header) & 3u) == 0u) {
#if defined(__GNUC__) || defined(__clang__)
    const uint32_t flink_be =
        __atomic_load_n(reinterpret_cast<const uint32_t*>(&header->wait_list_flink),
                        __ATOMIC_ACQUIRE);
#else
    const uint32_t flink_be =
        std::atomic_ref<const uint32_t>(*reinterpret_cast<const uint32_t*>(&header->wait_list_flink))
            .load(std::memory_order_acquire);
#endif
    if (flink_be == kSigBe) {
      uint32_t handle = header->wait_list_blink;
      auto object = kernel_state->object_table()->LookupObject<XObject>(handle);
      // Port 534: a stash of the wrong kind, or naming nothing, goes to the locked path below, which replaces it.
      const int32_t kind_type = as_type == -1 ? int32_t(header->type) : as_type;
      if (StashAnswers(StaleStashCheckOn(), StashKindOfHeader(kind_type), bool(object),
                       StashKindOfObject(object.get())))
        return object;
    }
  }

  auto global_lock = AcquireGlobalSpin(rex::thread::global_critical_region::mutex());

  if (as_type == -1) {
    as_type = header->type;
  }

  if (header->wait_list_flink == kXObjSignature) {
    // Already initialized.
    uint32_t handle = header->wait_list_blink;
    auto object = kernel_state->object_table()->LookupObject<XObject>(handle);
    // Port 534 (wwe2k14-nx, kernel_stale_stash_check): an event, mutant or semaphore header's stash is answered only
    // when it names a live object of that kind. Memory that once held a kernel object keeps its stash when the game
    // places a new one there without initialising it through the kernel, and the typed callers cast without checking
    // (WWE 2K14: a critical section's release signalled another object, a deadlock; then an XEvent::Set ran a file
    // handle's Read). Otherwise a new object replaces the stash below.
    if (StashAnswers(StaleStashCheckOn(), StashKindOfHeader(as_type), bool(object), StashKindOfObject(object.get())))
      return object;
    static std::atomic<uint32_t> replaced{0};
    if (replaced.fetch_add(1, std::memory_order_relaxed) < 16)
      REXKRNL_WARN("[kobj] stale stashed handle {:08X} (object type {}) on a type {} header: a new object replaces it "
                   "(kernel_stale_stash_check)",
                   handle, object ? uint32_t(object->type()) : 0u, as_type);
  }
  {
    // First use (or a stale stash), create new.
    // https://www.nirsoft.net/kernel_struct/vista/KOBJECTS.html
    XObject* object = nullptr;
    switch (as_type) {
      case 0:  // EventNotificationObject
      case 1:  // EventSynchronizationObject
      {
        auto ev = new XEvent(kernel_state);
        ev->InitializeNative(native_ptr, header);
        object = ev;
      } break;
      case 2:  // MutantObject
      {
        auto mutant = new XMutant(kernel_state);
        mutant->InitializeNative(native_ptr, header);
        object = mutant;
      } break;
      case 5:  // SemaphoreObject
      {
        auto sem = new XSemaphore(kernel_state);
        auto success = sem->InitializeNative(native_ptr, header);
        // Can't report failure to the guest at late initialization:
        assert_true(success);
        object = sem;
      } break;
      case 3:   // ProcessObject
      case 4:   // QueueObject
      case 6:   // ThreadObject
      case 7:   // GateObject
      case 8:   // TimerNotificationObject
      case 9:   // TimerSynchronizationObject
      case 18:  // ApcObject
      case 19:  // DpcObject
      case 20:  // DeviceQueueObject
      case 21:  // EventPairObject
      case 22:  // InterruptObject
      case 23:  // ProfileObject
      case 24:  // ThreadedDpcObject
      default:
        assert_always();
        return NULL;
    }

    // Stash pointer in struct.
    // FIXME: This assumes the object contains a dispatch header (some don't!)
    StashHandle(header, object->handle());

    return object_ref<XObject>(object);
  }
}

}  // namespace rex::system

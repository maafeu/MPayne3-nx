#pragma once

#include <string>

#include <atomic>
#include <cstddef>
#include <cstdint>

// blur-nx (2026-11-14): what the Switch stall watchdog (app/src/profiler/stall_watch_switch.cpp) prints about guest
// waits, for the boot black screen whose frames keep coming while the loader threads wait on events that never
// wake them (a lost wakeup or a missing set: the dumps tell which).
//
// Every blocking guest wait (XObject::Wait / WaitMultiple / SignalAndWait with a timeout other than 0) marks its
// thread's slot with the object's handle, type and the time it began; the slot is cleared when the wait returns.
// Every set, pulse and reset of an event and every release of a semaphore or mutant is noted against its handle
// (the last time and a count). So a dump can say, for each blocked thread, what it waits on, for how long, and whether
// that object was set after the wait began (the thread missed it, or another waiter took it) or not since (nobody set
// it). NtReadFile's calls are counted too: the watchdog's "quiet" trigger dumps when no file has been read for a while.
//
// Off (one relaxed load per call) until the watchdog turns it on (g_on, g_reads_on). Diagnostics only: what a dump reads may be a moment
// stale or, for a reused handle, another object's; nothing here changes what the game does.
namespace rex::system::waitreg {

extern std::atomic<bool> g_on;        // the waits and the signals
extern std::atomic<bool> g_reads_on;  // the file reads (the quiet trigger needs only these)
// MPayne3-nx (2026-12-10): the wait census (kernel_wait_census_s, xobject.cpp): each guest thread's waits summed by
// their guest callers, with who last set or released what they waited on. Its own switch, so the stall watchdog's
// g_on cannot turn it off; on, every set and release is noted for it (CensusNoteSignal) whatever g_on says.
extern std::atomic<bool> g_census_on;
void CensusNoteSignal(uint32_t handle, uint32_t kind);  // xobject.cpp
// The code addresses found on the calling thread's host stack above this call (at most max, nearest first), as
// offsets from the executable's start (the unstripped ELF's addresses). This build's generated code keeps no guest
// link register (a guest stack's saved LRs are 0), but its host calls leave their return addresses on the host
// stack: the census keys on those. A word that only looks like one (a stale slot) shows up too. Switch only (0
// elsewhere).
size_t ScanHostReturns(uint32_t* out, size_t max);
// The calling thread's CPU time (the Switch's ticks of 19.2 MHz; 0 elsewhere): the wait trace's (kernel_wait_trace_ms).
uint64_t ThreadCpuTicks();
// mua2-nx (2026-12-08): turns both on from the app (its blank-frame dump, app/src/profiler/profiler.cpp). A function,
// since the PC executable does not link the SDK's data symbols from the app side.
void TurnOn(bool waits, bool reads);
// Port 592 (Theft4-NX U45, ffaa3ac): with g_on, each blocking XObject::Wait also notes the waited object's guest
// address and the waiting thread's KTHREAD (NoteObject), so a dump can show a critical section's owner by name. Set by
// the app (banjo_stall_watch_critsec_owner).
extern std::atomic<bool> g_objects_on;

enum WaitKind : uint32_t { kWaitOne = 1, kWaitAny = 2, kWaitAll = 3, kSignalAndWait = 4 };
enum SignalKind : uint32_t { kSet = 1, kPulse = 2, kReset = 3, kRelease = 4 };

void BeginSlow(uint32_t handle, uint32_t object_type, uint32_t count, uint32_t kind, int64_t timeout_ms);
void EndSlow();
void NoteSignalSlow(uint32_t handle, uint32_t kind);
void NoteFileReadSlow(uint64_t bytes);
void NoteObjectSlow(uint32_t object_guest, const void* object_host, uint32_t own_kthread);

// timeout_ms < 0: none (an untimed wait). Waits with a timeout of 0 (polls) are not marked.
inline void Begin(uint32_t handle, uint32_t object_type, uint32_t count, uint32_t kind, int64_t timeout_ms) {
  if (g_on.load(std::memory_order_relaxed) && timeout_ms != 0)
    BeginSlow(handle, object_type, count, kind, timeout_ms);
}
inline void End() {
  if (g_on.load(std::memory_order_relaxed)) EndSlow();
}
inline void NoteSignal(uint32_t handle, uint32_t kind) {
  if ((g_on.load(std::memory_order_relaxed) || g_census_on.load(std::memory_order_relaxed)) && handle != 0)
    NoteSignalSlow(handle, kind);
}
// An object's set or release, by its first handle (none: not noted).
template <typename Object>
inline void NoteSignalOf(Object* object, uint32_t kind) {
  if (g_on.load(std::memory_order_relaxed) || g_census_on.load(std::memory_order_relaxed)) {
    auto& handles = object->handles();
    if (!handles.empty()) NoteSignalSlow(uint32_t(handles[0]), kind);
  }
}
// Port 592: right after Begin (the same thread, the same wait): the object's guest address and host pointer (0 / null:
// unknown) and the waiting thread's own KTHREAD (0: unknown).
inline bool ObjectNotesOn() {
  return g_on.load(std::memory_order_relaxed) && g_objects_on.load(std::memory_order_relaxed);
}
inline void NoteFileRead(uint64_t bytes) {
  if (g_reads_on.load(std::memory_order_relaxed)) NoteFileReadSlow(bytes);
}

// A monotonic clock in nanoseconds (the times below are on it).
uint64_t NowNs();

// Port 167 (from fnxf_xiii, its notes of 2026-10-22 and 10-25): the waiting guest thread's LR (the return address of
// the wait's caller) and the four return addresses above it on its guest stack's back chain, bounded by its KTHREAD
// stack (xobject.cpp). The wait's caller is often a wrapper (WaitForSingleObject): the callers above it say who waits.
void WaitGuestCallers(uint32_t out[5]);

struct WaitView {
  uint32_t host_thread;  // the host thread's handle (Switch: libnx's; elsewhere the OS thread id, mua2-nx 2026-12-08)
  uint32_t handle;       // the (first) object's handle
  uint32_t object_type;  // XObject::Type
  uint32_t count;        // objects waited on
  uint32_t kind;         // WaitKind
  int64_t timeout_ms;    // < 0: none
  uint64_t since_ns;
  uint32_t guest[5];     // port 167: the guest LR and four callers above it (0: unknown)
  uint32_t object_guest; // port 592 (NoteObject): the object's guest address (0: unknown)
  const void* object_host;
};
// The waits blocked right now (at most max), in slot order.
size_t CopyWaits(WaitView* out, size_t max);

// Port 592 (Theft4-NX U45): the host thread (WaitView::host_thread's kind) whose guest thread has this KTHREAD, among the
// threads that have blocked since the watchdog started (a thread that never blocked is not known); 0: none.
uint32_t HostThreadOfKthread(uint32_t kthread);
// A guest RTL_CRITICAL_SECTION read around its event (the dispatcher header at its start; LockCount at +16,
// RecursionCount at +20, OwningThread at +24, big-endian), now: a moment stale is fine for a dump.
struct CritSecView {
  bool read = false;  // false: not read (no address, or its words would cross into the next page)
  bool fits = false;  // the words look like a critical section someone holds (lock count >= 0, recursion >= 1, owner)
  int32_t lock_count = 0, recursion = 0;
  uint32_t owner = 0;  // the owner's KTHREAD
};
CritSecView ReadCriticalSection(uint32_t object_guest, const void* object_host);

struct SignalView {
  bool seen = false;
  uint64_t last_set_ns = 0;    // a set, pulse or release
  uint64_t last_reset_ns = 0;
  uint32_t sets = 0;
  uint32_t resets = 0;
  uint32_t last_setter = 0;    // mua2-nx (2026-12-08): the host thread of the last set (Switch: libnx's handle;
                               // elsewhere the OS thread id, the log's [tNNN])
  uint32_t last_set_lr = 0;      // Port 678 (prototype-nx, 2026-11-28): the last set / release's guest LR (0: unknown)
  uint32_t last_set_thread = 0;  // and host thread
};
SignalView FindSignal(uint32_t handle);

uint64_t FileReads();
uint64_t FileReadBytes();

// Port 678 (prototype-nx, 2026-11-28, the intermittent freeze with the host "main" thread blocked in RtlEnterCriticalSection):
// every guest critical section a thread blocks on, with the section's owner at dump time (xboxkrnl_rtl.cpp). One
// line a blocked section, for the stall watchdog's dump; empty when none.
std::string DescribeCritSecWaits();

}  // namespace rex::system::waitreg

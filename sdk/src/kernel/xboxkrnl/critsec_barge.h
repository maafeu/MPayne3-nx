// MPayne3-nx (2026-12-16): guest critical sections that are free when their owner leaves. Included by xboxkrnl_rtl.cpp
// only, in the place of a blank line (no function below moves: GCC's trained profile knows them by their line).
//
// RtlLeaveCriticalSection as the kernel does it hands the section to a sleeping waiter: until that thread runs again
// nobody else can take it. On the console, with four busy cores, that is the time a woken thread waits for a core, and
// every thread that comes by meanwhile goes to sleep behind it. Max Payne 3's animation pool (a reference count under
// a section held for a few instructions, sub_82CC1BF0 and others) did this in the nightclub: each of the three animation
// workers slept 15 % of its time there and the main thread 6 %.
//
// Here the lock word is free the moment the owner leaves; whoever runs takes it, and a woken waiter tries again (the
// three-state futex mutex). Who holds the section when changes, as it does between any two runs; that only one thread
// does, and that it may enter again, does not.
//
// lock_count: -1 free, 0 held, 1 held and somebody may sleep. Recursion is recursion_count alone (the owner's own).
// A wake is kept by the section's auto-reset event until somebody waits, so none is lost.
#pragma once

REXCVAR_DEFINE_BOOL(kernel_critsec_barge, false, "Kernel",
                    "Guest critical sections are free as soon as their owner leaves: a running thread may take one before "
                    "the thread that slept for it (timing only). With kernel_critsec_direct_futex the sleepers wait on the "
                    "lock word itself (Switch). false: the section is handed to the first sleeper")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace barge {

constexpr int32_t kFree = -1, kHeld = 0, kSleepers = 1;

[[gnu::noinline, gnu::cold]] inline void Sleep(X_RTL_CRITICAL_SECTION* cs, bool futex) {
  while (rex::thread::atomic_exchange(kSleepers, &cs->lock_count) != kFree) {
    REX_SYS_COUNT(rex::syscount::kCritSecWait, 1);
#if defined(__SWITCH__)
    if (futex) {
      RexSwitchWaitIfEqual(reinterpret_cast<volatile uint32_t*>(&cs->lock_count), uint32_t(kSleepers), -1);
      continue;
    }
#endif
    (void)futex;
    xeKeWaitForSingleObject(reinterpret_cast<void*>(cs), 8, 0, 0, nullptr);
  }
}

[[gnu::noinline, gnu::cold]] inline void Wake(X_RTL_CRITICAL_SECTION* cs, bool futex) {
#if defined(__SWITCH__)
  if (futex) {
    RexSwitchWakeAddress(reinterpret_cast<volatile uint32_t*>(&cs->lock_count), 1);
    return;
  }
#endif
  (void)futex;
  xeKeSetEvent(reinterpret_cast<X_KEVENT*>(cs), 1, 0);
}

[[gnu::always_inline]] inline bool TryEnter(X_RTL_CRITICAL_SECTION* cs, uint32_t thread) {
  if (cs->owning_thread == thread) {
    cs->recursion_count++;
    return true;
  }
  if (!rex::thread::atomic_cas(kFree, kHeld, &cs->lock_count)) return false;
  cs->owning_thread = thread;
  cs->recursion_count = 1;
  return true;
}

// tries: how often a held section is looked at before the thread sleeps (the guest's own count, else kernel_critsec_spin).
[[gnu::noinline]] inline void EnterHeld(X_RTL_CRITICAL_SECTION* cs, uint32_t thread, uint32_t tries, bool futex) {
  if (const uint32_t own = cs->header.absolute * 256u) tries = own;
  for (; tries; --tries) {
    if (*reinterpret_cast<volatile int32_t*>(&cs->lock_count) == kFree &&
        rex::thread::atomic_cas(kFree, kHeld, &cs->lock_count)) {
      cs->owning_thread = thread;
      cs->recursion_count = 1;
      return;
    }
#if defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#endif
  }
  Sleep(cs, futex);
  cs->owning_thread = thread;
  cs->recursion_count = 1;
}

[[gnu::always_inline]] inline void Enter(X_RTL_CRITICAL_SECTION* cs, uint32_t thread, uint32_t tries, bool futex) {
  if (!TryEnter(cs, thread)) [[unlikely]]
    EnterHeld(cs, thread, tries, futex);
}

[[gnu::always_inline]] inline void Leave(X_RTL_CRITICAL_SECTION* cs, bool futex) {
  if (--cs->recursion_count != 0) return;
  cs->owning_thread = 0;
  if (rex::thread::atomic_exchange(kFree, &cs->lock_count) == kSleepers) [[unlikely]]
    Wake(cs, futex);
}

}  // namespace barge

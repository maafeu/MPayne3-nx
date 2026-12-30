// MPayne3-nx (2026-12-29): the game's own facts at the top of rex_crash.log (the Switch): the level and checkpoint, the time
// played, docked or handheld. A tester's report of release 0.2.1 had none of them. Called by RexSwitchCrashLog
// (sdk/src/core/exception_handler_switch.cpp) in the crashed program: no lock, no allocation, memory read only when it can be.
#include <rex/platform.h>

#if REX_PLATFORM_SWITCH
#include <switch.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" uint8_t* RexGmBase(void);
extern "C" bool RexCrashReadable(const void* address, size_t bytes);

namespace {
constexpr uint32_t kLevelWord = 0x830DD7C0;       // 1 to 20, the story's levels (app/src/mpayne3_game_switches.cpp)
constexpr uint32_t kCheckpointWord = 0x8322D930;
const uint64_t g_start_tick = armGetSystemTick();

int32_t GuestWord(uint32_t address) {
  const uint8_t* base = RexGmBase();
  if (!base || !RexCrashReadable(base + address, 4)) return -1;
  uint32_t word;
  std::memcpy(&word, base + address, 4);
  return int32_t(__builtin_bswap32(word));
}
}  // namespace

extern "C" size_t RexAppCrashContext(char* out, size_t max) {
  const uint64_t s = armTicksToNs(armGetSystemTick() - g_start_tick) / 1000000000ull;
  const int n = std::snprintf(out, max, "Max Payne 3: level %d, checkpoint %d, %llu min %llu s after the start, %s",
                              int(GuestWord(kLevelWord)), int(GuestWord(kCheckpointWord)), (unsigned long long)(s / 60),
                              (unsigned long long)(s % 60),
                              appletGetOperationMode() == AppletOperationMode_Console ? "docked" : "handheld");
  return n > 0 ? size_t(n) : 0;
}
#endif

// MPayne3-nx (2026-12-19, diagnostic): the game's fatal message at a restart call.
//
// The game's fatal-error function (sub_82C62E50, and sub_82C62E20) takes a printf format in r3 and its arguments in
// r4 and on, but only restarts the game: the message goes nowhere. tools/mp3_mark_restart_sites.py --note puts a call
// of this function in front of each restart call (on the same line, see that tool). It logs the call's mark, the
// format and the first four arguments, each argument that points at text as that text too. Log only, and only on the
// way to a restart.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/wait_registry.h>

namespace {

// A guest address the game's image or heaps can hold text at (not the physical views with their host offset).
bool TextAt(const uint8_t* base, uint32_t address, std::string& out) {
  if (address < 0x40000000u || address >= 0xA0000000u) return false;
  const char* p = reinterpret_cast<const char*>(base + address);
  out.clear();
  for (int i = 0; i < 160; ++i) {
    const unsigned char c = static_cast<unsigned char>(p[i]);
    if (c == 0) return i > 0;
    if (c < 0x20 || c > 0x7E) return false;
    out.push_back(static_cast<char>(c));
  }
  out += "...";
  return true;
}

}  // namespace

void mp3_restart_note(PPCContext& ctx, uint8_t* base, unsigned mark) {
  std::string format, a4, a5, a6, a7;
  const bool has_format = TextAt(base, ctx.r3.u32, format);
  TextAt(base, ctx.r4.u32, a4);
  TextAt(base, ctx.r5.u32, a5);
  TextAt(base, ctx.r6.u32, a6);
  TextAt(base, ctx.r7.u32, a7);
  REXLOG_ERROR("[mpayne3_restart] mark {:08X}: \"{}\"; r4 {:08X} \"{}\", r5 {:08X} \"{}\", r6 {:08X} \"{}\", r7 {:08X} \"{}\"",
               mark, has_format ? format : std::string("(no text at r3)"), ctx.r4.u32, a4, ctx.r5.u32, a5,
               ctx.r6.u32, a6, ctx.r7.u32, a7);
  REXLOG_ERROR("[mpayne3_restart] regs: r3 {:08X} r28 {:08X} r29 {:08X} r30 {:08X} r31 {:08X} r1 {:08X} r13 {:08X}",
               ctx.r3.u32, ctx.r28.u32, ctx.r29.u32, ctx.r30.u32, ctx.r31.u32, ctx.r1.u32, ctx.r13.u32);
  // The words at the registers that hold guest addresses below the physical views (the object, its table).
  for (const uint32_t a : {ctx.r3.u32, ctx.r28.u32, ctx.r29.u32, ctx.r30.u32, ctx.r31.u32}) {
    if (a < 0x40000000u || a >= 0xA0000000u) continue;
    const uint8_t* p = base + a;
    std::string hex;
    for (int i = 0; i < 64; ++i) {
      char b[4];
      std::snprintf(b, sizeof(b), "%02X%s", p[i], (i & 3) == 3 ? " " : "");
      hex += b;
    }
    REXLOG_ERROR("[mpayne3_restart] at {:08X}: {}", a, hex);
  }
  // The generated functions on the host stack above this call (the guest stack's saved LRs are 0 in this build):
  // offsets into the ELF, which tools/wait_census_log.py's symbol lookup names.
  uint32_t where[32] = {};
  const size_t n = rex::system::waitreg::ScanHostReturns(where, 32);
  std::string list;
  for (size_t i = 0; i < n; ++i) {
    char b[12];
    std::snprintf(b, sizeof(b), "%s%X", i ? " " : "", where[i]);
    list += b;
  }
  REXLOG_ERROR("[mpayne3_restart] host returns ({}): {}", n, list);
}

// The call sites declare the function at block scope inside the generated functions, which are extern "C"
// definitions: the same function under its unmangled name too, whichever linkage the compiler gives that declaration.
extern "C" void mp3_restart_note_c(PPCContext&, uint8_t*, unsigned) __asm__("mp3_restart_note")
    __attribute__((alias("_Z16mp3_restart_noteR10PPCContextPhj")));

// MPayne3-nx (2026-12-03): Max Payne 3's two discs (docs/MPayne3-notes.md, "Decisions").
//
// Each disc is extracted to a folder of its own (disc 1: the game root; disc 2: `disc2` beside it, or
// mpayne3_disc2_root): the two discs hold different archives under the same names (audio_amb.rpf, audio_cut.rpf,
// audio_ims.rpf, the chapter folders), so they cannot share one folder. The game asks for the other disc through
// XamSwapDisc (one call site, the wrapper 0x82FC6848: r3 the disc number, r4 the completion event, r5 the texts),
// and waits on the event. This handler (rex::kernel::xam::SetSwapDiscHandler, the SDK's hook for multi-disc titles)
// points game: and d: at the asked disc's folder and sets the event: the swap is done at once, as on a console with
// both discs' files at hand.
#include "mpayne3_disc_swap.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>

#include <rex/cvar.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/kernel/xam/module.h>
#include <rex/kernel/xboxkrnl/threading.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xevent.h>  // X_KEVENT

#if REX_PLATFORM_SWITCH
#include <sys/statvfs.h>  // libnx's sdmc device answers statvfs (fsFsGetFreeSpace)
#endif

REXCVAR_DEFINE_STRING(mpayne3_disc2_root, "", "MPayne3",
                      "MPayne3-nx: disc 2's extracted folder. Empty: the folder `disc2` beside the game root (PC: "
                      "game\\disc2 beside game\\disc1; Switch: sdmc:/switch/MPayne3/disc2 beside game_root)");
// 2026-12-14 (the user: "copy disc 2"): the console's card is reached over FTP only, through a tool that makes no
// folders, and its server does not make them on an upload. With this key the start makes the folders listed in
// disc2_folders.txt (beside the game root; one path under disc 2 a line) and logs the card's free space, so disc 2's
// files can then be uploaded into them. Off by default; nothing else changes.
REXCVAR_DEFINE_BOOL(mpayne3_disc2_make_folders, false, "MPayne3",
                    "MPayne3-nx: at the start, make disc 2's folders listed in disc2_folders.txt beside the game root "
                    "(one relative path a line, made under disc 2's folder), for an upload of disc 2 over FTP")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::disc {
namespace {

constexpr char kDisc1Mount[] = "\\Device\\Harddisk0\\Partition1";  // the runtime's game root (Runtime::SetupVfs)
constexpr char kDisc2Mount[] = "\\Device\\MPayne3Disc2";

std::mutex g_mutex;
std::filesystem::path g_disc2;
bool g_disc2_mounted = false;
uint32_t g_current = 1;

bool MountDisc2Locked(rex::filesystem::VirtualFileSystem* fs) {
  if (g_disc2_mounted)
    return true;
  std::error_code ec;
  if (g_disc2.empty() || !std::filesystem::is_regular_file(g_disc2 / "default.xex", ec)) {
    REXLOG_ERROR("[disc] disc 2's folder {} has no default.xex: extract disc 2 there (README.txt)", g_disc2.string());
    return false;
  }
  auto device = std::make_unique<rex::filesystem::HostPathDevice>(kDisc2Mount, g_disc2, /*read_only=*/true);
  if (!device->Initialize() || !fs->RegisterDevice(std::move(device))) {
    REXLOG_ERROR("[disc] disc 2's folder {} could not be mounted", g_disc2.string());
    return false;
  }
  g_disc2_mounted = true;
  return true;
}

void PointLinks(rex::filesystem::VirtualFileSystem* fs, const char* mount) {
  for (const char* link : {"game:", "d:"}) {
    fs->UnregisterSymbolicLink(link);  // the map's insert keeps an old target: drop it first
    fs->RegisterSymbolicLink(link, mount);
  }
}

// DWORD XamSwapDisc(DWORD disc_number, PKEVENT completion, PXAMSWAPDISC_TEXTS texts)
void SwapDisc(PPCContext& ctx, uint8_t* /*base*/) {
  const uint32_t disc = ctx.r3.u32;
  const uint32_t event_va = ctx.r4.u32;
  auto* fs = REX_KERNEL_FS();
  bool done = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (disc == 1) {
      PointLinks(fs, kDisc1Mount);
      g_current = 1;
      done = true;
    } else if (disc == 2 && MountDisc2Locked(fs)) {
      PointLinks(fs, kDisc2Mount);
      g_current = 2;
      done = true;
    }
  }
  if (done) {
    REXLOG_INFO("[disc] XamSwapDisc({}): game: and d: now {}", disc,
                disc == 2 ? g_disc2.string() : std::string("disc 1 (the game root)"));
    if (event_va) {
      auto* event = REX_KERNEL_MEMORY()->TranslateVirtual<rex::system::X_KEVENT*>(event_va);
      rex::kernel::xboxkrnl::xeKeSetEvent(event, 1, 0);
    }
    ctx.r3.u64 = 0;  // ERROR_SUCCESS
    return;
  }
  // No such disc here: the event is left unset, as a console without the disc would (the game keeps asking).
  REXLOG_ERROR("[disc] XamSwapDisc({}): no folder for that disc; the game waits", disc);
  ctx.r3.u64 = 0;
}

// The free bytes of the drive holding `dir`, or -1.
int64_t FreeBytes(const std::filesystem::path& dir) {
#if REX_PLATFORM_SWITCH
  struct statvfs st {};
  if (statvfs(dir.string().c_str(), &st) != 0)
    return -1;
  const uint64_t unit = st.f_frsize ? st.f_frsize : st.f_bsize;
  return static_cast<int64_t>(static_cast<uint64_t>(st.f_bavail) * unit);
#else
  std::error_code ec;
  const auto info = std::filesystem::space(dir, ec);
  return ec ? -1 : static_cast<int64_t>(info.available);
#endif
}

// A line of disc2_folders.txt: a relative path of plain names (letters, digits, `_ - . $`), `/` between them, no
// `..`, nothing absolute.
bool PlainRelative(const std::string& line) {
  if (line.empty() || line.size() > 200 || line.front() == '/' || line.find("..") != std::string::npos)
    return false;
  for (char c : line) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                    c == '-' || c == '.' || c == '$' || c == '/';
    if (!ok)
      return false;
  }
  return true;
}

void MakeDisc2Folders(const std::filesystem::path& list) {
  std::ifstream in(list);
  if (!in) {
    REXLOG_ERROR("[disc] mpayne3_disc2_make_folders: no {}", list.string());
    return;
  }
  int made = 0, there = 0, refused = 0, failed = 0;
  std::string line;
  for (int n = 0; n < 1000 && std::getline(in, line); ++n) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
      line.pop_back();
    if (line.empty())
      continue;
    if (!PlainRelative(line)) {
      ++refused;
      REXLOG_ERROR("[disc] mpayne3_disc2_make_folders: refused the line '{}'", line);
      continue;
    }
    std::error_code ec;
    const std::filesystem::path dir = g_disc2 / line;
    if (std::filesystem::is_directory(dir, ec)) {
      ++there;
      continue;
    }
    if (std::filesystem::create_directories(dir, ec) || std::filesystem::is_directory(dir, ec)) {
      ++made;
    } else {
      ++failed;
      REXLOG_ERROR("[disc] mpayne3_disc2_make_folders: {} not made ({})", dir.string(), ec.message());
    }
  }
  REXLOG_INFO("[disc] mpayne3_disc2_make_folders: {} folders made, {} there already, {} refused, {} failed under {}",
              made, there, refused, failed, g_disc2.string());
}

}  // namespace

void Install(const std::filesystem::path& game_root) {
  const std::string& given = REXCVAR_GET(mpayne3_disc2_root);
  g_disc2 = given.empty() ? game_root.parent_path() / "disc2" : std::filesystem::path(given);
  rex::kernel::xam::SetSwapDiscHandler(&SwapDisc);
  std::error_code ec;
  REXLOG_INFO("[disc] disc 1: {}; disc 2: {} ({}); the card's free space {} MB", game_root.string(), g_disc2.string(),
              std::filesystem::is_regular_file(g_disc2 / "default.xex", ec) ? "found" : "not there yet",
              FreeBytes(game_root.parent_path()) >> 20);
  if (REXCVAR_GET(mpayne3_disc2_make_folders)) {
    std::filesystem::create_directories(g_disc2, ec);
    MakeDisc2Folders(game_root.parent_path() / "disc2_folders.txt");
  }
}

}  // namespace mpayne3::disc

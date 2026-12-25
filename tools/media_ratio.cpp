// MPayne3-nx (2026-12-03): what LZ4 and ZXC packing would save on a game's files, and what decoding costs on this PC
// (the porting prompt's step 8). Read only: it writes no packed file, only a report of sizes and times.
// Each file is cut into blocks as the base's packers do (tools/lz4b_pack.py: LZ4, 256 KiB; tools/zxcb_pack.cpp: ZXC
// level 7, 512 KiB), each block compressed (kept as it is when that is not smaller) and decoded again once and timed.
// Totals by file extension; decode speed (MB/s of output, one core) over the blocks that were compressed only. --every N measures one file in N (sorted by path) for a quick estimate.
//   clang++ -O2 -DZXC_STATIC_DEFINE -DZXC_ONLY_DEFAULT -DZXC_FUNCTION_SUFFIX=_default -Isdk/thirdparty/lz4 \
//     -Isdk/thirdparty/zxc/include -Isdk/thirdparty/zxc/src/lib -Isdk/thirdparty/zxc/src/lib/vendors \
//     -x c sdk/thirdparty/lz4/lz4.c sdk/thirdparty/zxc/src/lib/zxc_{common,pivco_tables,dict,dispatch,pstream,seekable,compress,decompress,huffman}.c \
//     -x c++ -std=c++20 tools/media_ratio.cpp -o out/media_ratio.exe
//   out/media_ratio.exe GAME_FOLDER [--every N] [--level 7]
#include <lz4.h>
#include <zxc.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

struct Totals {
  uint64_t files = 0, bytes = 0, lz4 = 0, zxc = 0, lz4_dec_bytes = 0, zxc_dec_bytes = 0;  // bytes the timed decodes made
  double lz4_dec_s = 0, zxc_dec_s = 0;  // summed over threads: CPU seconds to decode it all once
};

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "media_ratio GAME_FOLDER [--every N] [--level 7]\n");
    return 2;
  }
  int every = 1, level = 7;
  for (int i = 2; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--every")) every = std::max(1, std::atoi(argv[i + 1]));
    if (!std::strcmp(argv[i], "--level")) level = std::atoi(argv[i + 1]);
  }
  std::vector<fs::path> paths;
  for (auto& e : fs::recursive_directory_iterator(argv[1]))
    if (e.is_regular_file()) paths.push_back(e.path());
  std::sort(paths.begin(), paths.end());
  constexpr size_t kLz4Block = 256 << 10, kZxcBlock = 512 << 10;
  const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
  std::map<std::string, Totals> by_ext;
  const auto t0 = Clock::now();
  size_t n = 0;
  for (size_t i = 0; i < paths.size(); i += every) {
    const fs::path& p = paths[i];
    std::string ext = p.extension().string();
    if (ext.empty()) ext = "(none)";
    FILE* f = std::fopen(p.string().c_str(), "rb");
    if (!f) continue;
    std::vector<uint8_t> data(size_t(fs::file_size(p)));
    if (!data.empty() && std::fread(data.data(), 1, data.size(), f) != data.size()) {
      std::fclose(f);
      continue;
    }
    std::fclose(f);
    std::atomic<uint64_t> lz4_total{0}, zxc_total{0};
    std::atomic<int64_t> lz4_ns{0}, zxc_ns{0};
    std::atomic<uint64_t> lz4_db{0}, zxc_db{0};
    // LZ4 blocks
    {
      const size_t count = (data.size() + kLz4Block - 1) / kLz4Block;
      std::atomic<size_t> next{0};
      std::vector<std::thread> pool;
      for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
          std::vector<char> dst(static_cast<size_t>(LZ4_compressBound(int(kLz4Block)))), back(kLz4Block);
          for (size_t k; (k = next.fetch_add(1)) < count;) {
            const char* src = reinterpret_cast<const char*>(data.data()) + k * kLz4Block;
            const int len = int(std::min(kLz4Block, data.size() - k * kLz4Block));
            const int got = LZ4_compress_default(src, dst.data(), len, int(dst.size()));
            if (got <= 0 || got >= len) {
              lz4_total += uint64_t(len);
              continue;
            }
            lz4_total += uint64_t(got);
            const auto d0 = Clock::now();
            LZ4_decompress_safe(dst.data(), back.data(), got, len);
            lz4_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - d0).count();
            lz4_db += uint64_t(len);
          }
        });
      for (auto& t : pool) t.join();
    }
    // ZXC blocks
    {
      const size_t count = (data.size() + kZxcBlock - 1) / kZxcBlock;
      std::atomic<size_t> next{0};
      std::vector<std::thread> pool;
      for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
          zxc_cctx* c = zxc_create_cctx();
          zxc_dctx* d = zxc_create_dctx();
          zxc_cctx_set_param(c, ZXC_C_LEVEL, level);
          zxc_cctx_set_param(c, ZXC_C_BLOCK_SIZE, int64_t(kZxcBlock));
          std::vector<uint8_t> dst(zxc_compress_block_bound(kZxcBlock)), back(zxc_decompress_block_bound(kZxcBlock));
          for (size_t k; (k = next.fetch_add(1)) < count;) {
            const uint8_t* src = data.data() + k * kZxcBlock;
            const size_t len = std::min(kZxcBlock, data.size() - k * kZxcBlock);
            const int64_t got = zxc_compress_block(c, src, len, dst.data(), dst.size());
            if (got <= 0 || size_t(got) >= len) {
              zxc_total += len;
              continue;
            }
            zxc_total += uint64_t(got);
            const auto d0 = Clock::now();
            zxc_decompress_block(d, dst.data(), size_t(got), back.data(), back.size());
            zxc_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - d0).count();
            zxc_db += uint64_t(len);
          }
          zxc_free_dctx(d);
          zxc_free_cctx(c);
        });
      for (auto& t : pool) t.join();
    }
    Totals& tot = by_ext[ext];
    tot.files++;
    tot.bytes += data.size();
    tot.lz4 += lz4_total;
    tot.zxc += zxc_total;
    tot.lz4_dec_s += double(lz4_ns) * 1e-9;
    tot.zxc_dec_s += double(zxc_ns) * 1e-9;
    tot.lz4_dec_bytes += lz4_db;
    tot.zxc_dec_bytes += zxc_db;
    if (++n % 25 == 0)
      std::fprintf(stderr, "%zu files, %.0f s\n", n, std::chrono::duration<double>(Clock::now() - t0).count());
  }
  Totals all;
  std::printf("%-10s %6s %12s %12s %7s %12s %7s %10s %10s\n", "ext", "files", "MB", "LZ4 MB", "LZ4 %", "ZXC MB",
              "ZXC %", "LZ4 MB/s", "ZXC MB/s");
  for (auto& [ext, t] : by_ext) {
    std::printf("%-10s %6llu %12.1f %12.1f %6.1f%% %12.1f %6.1f%% %10.0f %10.0f\n", ext.c_str(),
                (unsigned long long)t.files, t.bytes / 1e6, t.lz4 / 1e6, 100.0 * t.lz4 / std::max<uint64_t>(1, t.bytes),
                t.zxc / 1e6, 100.0 * t.zxc / std::max<uint64_t>(1, t.bytes),
                t.lz4_dec_s > 0 ? t.lz4_dec_bytes / 1e6 / t.lz4_dec_s : 0.0,
                t.zxc_dec_s > 0 ? t.zxc_dec_bytes / 1e6 / t.zxc_dec_s : 0.0);
    all.files += t.files;
    all.bytes += t.bytes;
    all.lz4 += t.lz4;
    all.zxc += t.zxc;
  }
  std::printf("%-10s %6llu %12.1f %12.1f %6.1f%% %12.1f %6.1f%%   (%zu of %zu files, every %d; ZXC level %d; %.0f s)\n",
              "all", (unsigned long long)all.files, all.bytes / 1e6, all.lz4 / 1e6,
              100.0 * all.lz4 / std::max<uint64_t>(1, all.bytes), all.zxc / 1e6,
              100.0 * all.zxc / std::max<uint64_t>(1, all.bytes), n, paths.size(), every, level,
              std::chrono::duration<double>(Clock::now() - t0).count());
  return 0;
}

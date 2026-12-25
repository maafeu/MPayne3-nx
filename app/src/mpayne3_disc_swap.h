// MPayne3-nx (2026-12-03): Max Payne 3's disc 2 (src/mpayne3_disc_swap.cpp).
#pragma once

#include <filesystem>

namespace mpayne3::disc {
// Sets the SDK's XamSwapDisc handler (before the guest starts): disc 2 is the folder mpayne3_disc2_root names, or
// `disc2` beside the game root.
void Install(const std::filesystem::path& game_root);
}  // namespace mpayne3::disc

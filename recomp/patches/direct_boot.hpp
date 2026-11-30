// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "dream/runtime/gdrom/disc.h"
#include "dream/translator/config/game_config.h"
#include <filesystem>
#include <string>
#include <vector>
namespace ray2dream {
struct Original { dream::translator::GameConfig config; std::vector<char> boot; std::string region; };
Original read_original(dream::gdrom::Disc& disc);
std::filesystem::path find_chd(const std::filesystem::path& directory);
std::filesystem::path executable_dir();
struct Paths { std::filesystem::path config, data, state; };
Paths storage_paths(const std::filesystem::path& directory);
}

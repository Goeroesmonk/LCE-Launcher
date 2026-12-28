// SPDX-License-Identifier: GPL-3.0-only
// From LCE Emerald Launcher 2.0.0 (https://github.com/LCE-Hub/LCE-Emerald-Launcher), by the Emerald team.
// Changed for MultiLCE: hell_scale is a parameter.
#pragma once
#include "Java/Nbt.hpp"
#include <cstdint>
#include <optional>
#include <vector>
namespace emerald::converter::java {
struct SpawnPoint {
  std::int32_t x = 0;
  std::int32_t y = 64;
  std::int32_t z = 0;
};

SpawnPoint read_spawn(const NbtCompound &root);
std::vector<std::uint8_t> convert_java_to_lce(const NbtCompound &java_root,
                                              std::int32_t spawn_chunk_x,
                                              std::int32_t spawn_chunk_z,
                                              std::int32_t xz_size,
                                              std::int32_t hell_scale,
                                              bool flat_world,
                                              std::optional<std::int32_t> override_spawn_y);

} // namespace emerald::converter::java

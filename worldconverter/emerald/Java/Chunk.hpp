// SPDX-License-Identifier: GPL-3.0-only
// From LCE Emerald Launcher 2.0.0 (https://github.com/LCE-Hub/LCE-Emerald-Launcher), by the Emerald team.
// Changed for MultiLCE: item_counts.
#pragma once
#include "Java/Nbt.hpp"
#include "../../Items.h"
#include <cstdint>
#include <optional>
#include <vector>
namespace emerald::converter::java {
std::vector<std::uint8_t> convert_chunk(const NbtCompound &root,
                                        std::int32_t target_chunk_x,
                                        std::int32_t target_chunk_z,
                                        bool preserve_dynamic,
                                        std::optional<std::int32_t> &global_section_shift,
                                        ItemCounts *item_counts = nullptr);

} // namespace emerald::converter::java

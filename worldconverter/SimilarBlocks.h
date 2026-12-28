// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <optional>
#include <string>

#include "emerald/Java/BlockMapping.hpp"

/**
 * The closest block in LCE for blocks since Java 1.13 that Emerald's list doesn't have, or has something less similar for.
 * Only uses blocks that every LCE build has. Nothing if Emerald's list should be used.
 */
std::optional<emerald::converter::java::LegacyBlockState> similarBlock(const std::string& name,
                                                                       const emerald::converter::java::NbtCompound* properties);

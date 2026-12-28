// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "ItemNumbers.h"
#include "emerald/Java/Nbt.hpp"

/** What happened to the things in chests. Counted from several threads. */
struct ItemCounts {
    std::atomic<std::size_t> kept = 0;      // stacks
    std::atomic<std::size_t> removed = 0;   // stacks that LCE has nothing for, or that no longer fit
    std::atomic<std::size_t> outside = 0;   // stacks above or below the LCE world
    std::atomic<std::size_t> unopened = 0;  // chests that Java only fills when they are opened
};

/** The item in LCE for an item since Java 1.13. Blocks become a similar block; id is 0 if there is nothing for it. */
ItemNumber newItem(const std::string& name);

/** The text of a name, page or line of a sign: plain text, JSON or (since Java 1.21.5) tags. */
std::string plainText(const emerald::converter::java::NbtValue& text);

/**
 * Converts the chests, furnaces, dispensers, droppers, hoppers and brewing stands of a Java chunk.
 *
 * blocks and data are those of the new chunk, 128 high. They decide what each container becomes. Barrels and shulker boxes become
 * chests; some of those are changed to trapped chests, because two of the same kind next to each other would become one large chest.
 */
emerald::converter::java::NbtValue::List convertContainers(const emerald::converter::java::NbtValue::List& source,
                                                           bool newNames,
                                                           std::vector<std::uint8_t>& blocks,
                                                           ItemCounts* counts);

// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

/** The save inside an Xbox 360 package (.bin) or a PS3 save folder, unpacked but still in the console's own format. */
struct ConsoleSave {
    std::vector<std::uint8_t> data;
    std::string title;      // UTF-8, as shown on the console
    std::string thumbnail;  // PNG, may be empty
    bool ps3 = false;

    /**
     * Saves up to this version (TU19 on the Xbox 360, 1.12 on the PS3) use the same format as the Windows builds, apart from
     * the byte order and the compression. Newer ones do not.
     */
    static constexpr int NewestDirectVersion = 9;
    int version() const;

    static std::optional<ConsoleSave> open(const std::filesystem::path& source, bool ps3);
};

/**
 * Rewrites a save for Windows without going through another edition, so everything in it is kept: chests, inventories, mobs, maps.
 * Returns the number of chunks that were damaged and are empty now, or nothing with the reason in `error`.
 */
std::optional<std::size_t> writeWindowsSave(const ConsoleSave& save,
                                            const std::filesystem::path& file,
                                            const std::function<void(double)>& progress,
                                            std::string& error);

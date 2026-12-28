// SPDX-License-Identifier: GPL-3.0-only
// From LCE Emerald Launcher 2.0.0 (https://github.com/LCE-Hub/LCE-Emerald-Launcher), by the Emerald team.
// Changed for MultiLCE: the world size and the center can be chosen.
#pragma once
#include "Converter.hpp"
#include <cstdint>
namespace emerald::converter {
/** Chunks along each side of an LCE world, with the overworld to Nether scale that the game uses for that size. */
struct WorldSize {
  std::int32_t chunks = 54;
  std::int32_t hell_scale = 3;
};

class JavaConverter : public WorldConverter {
public:
  /** Console worlds are centered on 0,0 and have to stay there; Java worlds are cut out around their spawn. */
  explicit JavaConverter(WorldSize size = {}, bool center_on_spawn = true)
      : size_(size), center_on_spawn_(center_on_spawn) {}
  using WorldConverter::convert;
  ConvertResult convert(const std::filesystem::path &source,
                        const std::filesystem::path &destination) const override;
  ConvertResult convert(const std::filesystem::path &source,
                        const std::filesystem::path &destination,
                        ConversionProgress *progress) const override;
  const char *name() const override;

private:
  WorldSize size_;
  bool center_on_spawn_;
};

} // namespace emerald::converter

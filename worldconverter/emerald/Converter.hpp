// SPDX-License-Identifier: GPL-3.0-only
// From LCE Emerald Launcher 2.0.0 (https://github.com/LCE-Hub/LCE-Emerald-Launcher), by the Emerald team.
// Changed for MultiLCE: failed_chunks and the counts of items.
#pragma once
#include <cstddef>
#include <filesystem>
#include <string>
namespace emerald::converter {
struct ConvertResult {
  bool ok = false;
  std::string error;
  std::size_t failed_chunks = 0;
  std::size_t kept_items = 0, removed_items = 0, outside_items = 0, unopened_chests = 0;
};

class ConversionProgress {
public:
  virtual ~ConversionProgress() = default;
  virtual void report(double fraction) = 0;
};

class WorldConverter {
public:
  virtual ~WorldConverter() = default;
  virtual ConvertResult convert(const std::filesystem::path &source,
                                const std::filesystem::path &destination) const = 0;
  virtual ConvertResult convert(const std::filesystem::path &source,
                                const std::filesystem::path &destination,
                                ConversionProgress *progress) const {
    (void)progress;
    return convert(source, destination);
  }
  virtual const char *name() const = 0;
};

} // namespace emerald::converter

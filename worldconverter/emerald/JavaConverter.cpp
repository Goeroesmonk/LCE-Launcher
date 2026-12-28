// SPDX-License-Identifier: GPL-3.0-only
// From LCE Emerald Launcher 2.0.0 (https://github.com/LCE-Hub/LCE-Emerald-Launcher), by the Emerald team.
// Changed for MultiLCE: the world size and the center can be chosen, chunks that fail are counted, heights stay the same,
// and several threads are used.
#include "JavaConverter.hpp"
#include "Java/Chunk.hpp"
#include "Java/LevelDat.hpp"
#include "Java/Nbt.hpp"
#include "Java/Region.hpp"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <optional>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
namespace emerald::converter {
namespace {
std::optional<std::int32_t> estimate_safe_spawn_y(java::JavaWorldReader &reader, std::int32_t spawn_x, std::int32_t source_spawn_y, std::int32_t spawn_z, std::int32_t spawn_chunk_x, std::int32_t spawn_chunk_z) {
  std::int32_t region_x = java::floor_div(spawn_chunk_x, 32);
  std::int32_t region_z = java::floor_div(spawn_chunk_z, 32);
  auto files = reader.get_region_files("");
  std::filesystem::path region_path;
  bool found = false;
  for (const auto &[rx, rz, path] : files) {
    if (rx == region_x && rz == region_z) {
      region_path = path;
      found = true;
      break;
    }
  }
  if (!found) return std::nullopt;
  std::int32_t local_chunk_x = ((spawn_chunk_x % 32) + 32) % 32;
  std::int32_t local_chunk_z = ((spawn_chunk_z % 32) + 32) % 32;
  java::NbtCompound root;
  std::string err;
  auto status = reader.read_chunk_nbt(region_path, local_chunk_x, local_chunk_z, root, err);
  if (status != java::JavaWorldReader::ChunkReadStatus::Ok) return std::nullopt;
  const java::NbtCompound *level = root.compound("Level");
  if (!level) level = &root;
  std::int32_t lx = ((spawn_x % 16) + 16) % 16;
  std::int32_t lz = ((spawn_z % 16) + 16) % 16;
  std::size_t idx2d = static_cast<std::size_t>(lx + lz * 16);
  if (const auto *hm = level->byte_array("HeightMap")) {
    if (hm->size() >= 256) {
      std::uint8_t height = (*hm)[idx2d];
      if (height > 0) return std::clamp(static_cast<std::int32_t>(height) + 1, 1, 127);
    }
  }
  if (const auto *hm = level->int_array("HeightMap")) {
    if (hm->size() >= 256) {
      std::int32_t height = (*hm)[idx2d];
      if (height > 0) return std::clamp(height + 1, 1, 127);
    }
  }
  if (const auto *blocks = level->byte_array("Blocks")) {
    if (blocks->size() >= 32768) {
      for (std::int32_t y = 127; y >= 1; --y) {
        std::size_t flat_index = static_cast<std::size_t>(y * 256 + lz * 16 + lx);
        if ((*blocks)[flat_index] != 0) {
          return std::clamp(y + 1, 1, 127);
        }
      }
    }
  }

  std::int32_t max_y = -1;
  const java::NbtValue::List *sections = level->list("Sections");
  if (!sections) sections = level->list("sections");
  if (sections) {
    for (const auto &tag : *sections) {
      const auto *section = tag.compound();
      if (!section) continue;
      std::int32_t section_y = 0;
      if (auto v = section->byte("Y")) section_y = static_cast<std::int8_t>(*v);
      else if (auto v = section->i32("Y")) section_y = *v;
      else if (auto v = section->i16("Y")) section_y = *v;
      else continue;
      if (section_y < 0 || section_y > 7) continue;
      const auto *section_blocks = section->byte_array("Blocks");
      if (!section_blocks || section_blocks->size() < 4096) continue;
      for (std::int32_t y = 15; y >= 0; --y) {
        std::size_t index = static_cast<std::size_t>(lx + lz * 16 + y * 256);
        if ((*section_blocks)[index] != 0) {
          std::int32_t global_y = section_y * 16 + y;
          if (global_y > max_y) max_y = global_y;
          break;
        }
      }
    }
    if (max_y >= 0) return std::clamp(max_y + 1, 1, 127);
  }

  return std::clamp(source_spawn_y, 1, 127);
}

std::size_t convert_dimension(java::JavaWorldReader &reader, java::SaveDataContainer &container, const std::string &dimension, std::int32_t half_size, std::int32_t offset_chunk_x, std::int32_t offset_chunk_z, std::vector<std::string> &errors, ConversionProgress *progress, std::size_t &processed, std::size_t total, ItemCounts &items) {
  auto region_files = reader.get_region_files(dimension);
  std::unordered_map<std::int64_t, std::filesystem::path> region_lookup;
  region_lookup.reserve(region_files.size());
  auto key = [](std::int32_t x, std::int32_t z) -> std::int64_t {
    return (static_cast<std::int64_t>(x) << 32) ^ static_cast<std::uint32_t>(z);
  };
  for (const auto &[rx, rz, path] : region_files) {
    region_lookup[key(rx, rz)] = path;
  }

  std::string lce_prefix;
  if (dimension == "DIM-1") lce_prefix = "DIM-1";
  else if (dimension == "DIM1") lce_prefix = "DIM1/";
  struct Job {
    std::int32_t x, z;          // in the new world
    std::int32_t from_x, from_z;  // in the old one
    std::vector<std::uint8_t> compressed;
    std::size_t size = 0;
    std::string error;
  };
  // One old region file at a time, to limit how much of the old world is in memory.
  std::map<std::pair<std::int32_t, std::int32_t>, std::vector<Job>> jobs;
  for (std::int32_t lcx = -half_size; lcx < half_size; ++lcx) {
    for (std::int32_t lcz = -half_size; lcz < half_size; ++lcz) {
      const std::int32_t jx = lcx + offset_chunk_x, jz = lcz + offset_chunk_z;
      const auto region = std::make_pair(java::floor_div(jx, 32), java::floor_div(jz, 32));
      if (region_lookup.contains(key(region.first, region.second)))
        jobs[region].push_back({.x = lcx, .z = lcz, .from_x = jx, .from_z = jz});
      else
        ++processed;
    }
  }

  std::map<std::pair<std::int32_t, std::int32_t>, java::LceRegionFile> lce_regions;
  std::size_t converted = 0;
  for (auto &[region, chunks] : jobs) {
    const auto path = region_lookup[key(region.first, region.second)];
    std::atomic<std::size_t> next = 0;
    std::atomic<std::size_t> done = processed;
    const auto work = [&] {
      for (std::size_t i = next++; i < chunks.size(); i = next++) {
        Job &job = chunks[i];
        try {
          java::NbtCompound root;
          const auto status = reader.read_chunk_nbt(path, ((job.from_x % 32) + 32) % 32, ((job.from_z % 32) + 32) % 32, root, job.error);
          if (status == java::JavaWorldReader::ChunkReadStatus::Ok) {
            // Keep the height of everything: sea level is the same in both editions.
            std::optional<std::int32_t> section_shift = 0;
            const auto payload = java::convert_chunk(root, job.x, job.z, false, section_shift, &items);
            job.size = payload.size();
            job.compressed = java::LceRegionFile::compress(payload);
          }
        } catch (const std::exception &e) {
          job.error = e.what();
          job.compressed.clear();
        }
        ++done;
        if (progress && total > 0) {
          progress->report(static_cast<double>(done) / static_cast<double>(total));
        }
      }
    };
    {
      std::vector<std::jthread> threads;
      const std::size_t count = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 16);
      for (std::size_t i = 0; i < count; ++i) threads.emplace_back(work);
    }
    processed = done;
    for (Job &job : chunks) {
      if (!job.error.empty()) {
        errors.push_back(dimension + " (" + std::to_string(job.x) + "," + std::to_string(job.z) + "): " + job.error);
        continue;
      }
      if (job.compressed.empty()) continue;
      const auto reg_key = std::make_pair(java::floor_div(job.x, 32), java::floor_div(job.z, 32));
      auto it = lce_regions.find(reg_key);
      if (it == lce_regions.end()) {
        const std::string name = lce_prefix + "r." + std::to_string(reg_key.first) + "." + std::to_string(reg_key.second) + ".mcr";
        it = lce_regions.emplace(reg_key, java::LceRegionFile(name)).first;
      }
      if (it->second.write_chunk(((job.x % 32) + 32) % 32, ((job.z % 32) + 32) % 32, job.compressed, job.size))
        ++converted;
      else
        errors.push_back("Chunk too large");
    }
    chunks = {};
    reader.clear_cache();
  }

  for (auto &[_, region] : lce_regions) {
    region.write_to_container(container);
  }
  return converted;
}
} // namespace

ConvertResult JavaConverter::convert(
    const std::filesystem::path &source,
    const std::filesystem::path &destination) const {
  return convert(source, destination, nullptr);
}

ConvertResult JavaConverter::convert(
    const std::filesystem::path &source,
    const std::filesystem::path &destination,
    ConversionProgress *progress) const {
  if (source.empty()) {
    return {.ok = false, .error = "No source path provided"};
  }
  if (destination.empty()) {
    return {.ok = false, .error = "No destination path provided"};
  }
  if (progress) {
    progress->report(0.0);
  }

  java::JavaWorldReader reader(source);
  std::string error;
  auto java_root = reader.read_level_dat(error);
  if (!java_root.has_value()) {
    return {.ok = false, .error = error.empty() ? "Failed to read level.dat" : error};
  }

  java::SpawnPoint spawn = java::read_spawn(*java_root);
  std::int32_t spawn_chunk_x = spawn.x >> 4;
  std::int32_t spawn_chunk_z = spawn.z >> 4;
  const std::int32_t offset_chunk_x = center_on_spawn_ ? spawn_chunk_x : 0;
  const std::int32_t offset_chunk_z = center_on_spawn_ ? spawn_chunk_z : 0;
  std::int32_t xz_size = size_.chunks;
  std::int32_t half_size = xz_size / 2;
  std::int32_t hell_scale = size_.hell_scale;
  std::int32_t hell_half_size = (xz_size / hell_scale) / 2;
  std::int32_t end_half_size = 9;
  java::SaveDataContainer container(7, 9);
  const char *default_region_order[] = {
      "DIM-1r.-1.-1.mcr", "DIM-1r.0.-1.mcr", "DIM-1r.0.0.mcr", "DIM-1r.-1.0.mcr",
      "DIM1/r.-1.-1.mcr", "DIM1/r.0.-1.mcr", "DIM1/r.0.0.mcr", "DIM1/r.-1.0.mcr",
      "r.-1.-1.mcr", "r.0.-1.mcr", "r.0.0.mcr", "r.-1.0.mcr"};
  for (const char *name : default_region_order) {
    container.create_file(name);
  }

  auto estimated_spawn_y = estimate_safe_spawn_y(reader, spawn.x, spawn.y, spawn.z, spawn_chunk_x, spawn_chunk_z);
  std::vector<std::string> errors;
  const auto square = [](std::int32_t value) {
    const std::size_t size = static_cast<std::size_t>(value) * 2;
    return size * size;
  };
  const std::size_t total=square(half_size) + square(hell_half_size) + square(end_half_size);
  std::size_t processed = 0;
  ItemCounts items;
  std::size_t converted = convert_dimension(reader, container, "", half_size, offset_chunk_x, offset_chunk_z, errors, progress, processed, total, items);
  convert_dimension(reader, container, "DIM-1", hell_half_size, java::floor_div(offset_chunk_x, 8), java::floor_div(offset_chunk_z, 8), errors, progress, processed, total, items);
  convert_dimension(reader, container, "DIM1", end_half_size, 0, 0, errors, progress, processed, total, items);
  if (converted == 0) {
    return {.ok = false, .error = errors.empty() ? "No chunks were found around the center of this world" : errors.front()};
  }
  auto level_dat_bytes = java::convert_java_to_lce(*java_root, offset_chunk_x, offset_chunk_z, xz_size, hell_scale, false, estimated_spawn_y);
  std::size_t ld_idx = container.create_file("level.dat");
  container.write_to_file(ld_idx, level_dat_bytes);
  std::error_code ec;
  std::filesystem::create_directories(destination.parent_path(), ec);
  std::string save_error;
  if (!container.save(destination, save_error)) {
    return {.ok = false, .error = save_error.empty() ? "Failed to save output" : save_error};
  }
  if (progress) {
    progress->report(1.0);
  }

  return {.ok = true, .error = {}, .failed_chunks = errors.size(),
          .kept_items = items.kept, .removed_items = items.removed, .outside_items = items.outside, .unopened_chests = items.unopened};
}

const char *JavaConverter::name() const { return "Java"; }
} // namespace emerald::converter

// SPDX-License-Identifier: GPL-3.0-only
// Converts a Java, Xbox 360 or PS3 world to a save of the Windows builds of Legacy Console Edition (saveData.ms).
// It is a program of its own so that a damaged world can't take the launcher down with it.
//
//   multilce_worldconverter <java|xbox360|ps3> <54|64|192|320> <source> <new folder for the world>
//
// Writes "PROGRESS <0-100>" lines to stdout, and "FAILED_CHUNKS <n>" or "ERROR <text>" at the end.
// "VIA_JAVA" means that a console world was too new to keep everything in it.
// "ITEMS <kept> <removed> <too high or low> <chests that were never opened>" says what happened to the things in chests.
//
//   multilce_worldconverter list < names.txt
//
// Shows what Java blocks and items (one name on each line) become: "<name> block <id>:<data> item <id>:<damage>".
#include <je2be/lce/options.hpp>
#include <je2be/lce/progress.hpp>
#include <je2be/ps3/converter.hpp>
#include <je2be/status.hpp>
#include <je2be/xbox360/converter.hpp>
#include <mcfile/file.hpp>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ConsoleSave.h"
#include "Items.h"
#include "emerald/Java/BlockMapping.hpp"
#include "emerald/Java/Nbt.hpp"
#include "emerald/Java/Region.hpp"
#include "emerald/JavaConverter.hpp"

namespace fs = std::filesystem;
using namespace emerald::converter;

namespace {
/** Prints a share of the whole job. Called from several threads. */
class Progress final : public ConversionProgress, public je2be::lce::Progress {
   public:
    void setRange(double from, double to)
    {
        m_from = from;
        m_to = to;
    }
    void report(double fraction) override
    {
        const std::scoped_lock lock(m_mutex);
        const int percent = static_cast<int>(100 * (m_from + (m_to - m_from) * std::clamp(fraction, 0.0, 1.0)));
        if (percent <= m_last)
            return;
        m_last = percent;
        std::printf("PROGRESS %d\n", percent);
        std::fflush(stdout);
    }
    bool report(je2be::Rational<std::uint64_t> const& value) override
    {
        report(value.toD());
        return true;
    }

   private:
    std::mutex m_mutex;
    double m_from = 0, m_to = 1;
    int m_last = -1;
};

struct TempDir {
    fs::path path;
    ~TempDir()
    {
        std::error_code ec;
        if (!path.empty())
            fs::remove_all(path, ec);
    }
};

int fail(const std::string& text)
{
    std::printf("ERROR %s\n", text.c_str());
    return 1;
}

/** The name that newer builds show in the list of worlds. */
void writeName(const fs::path& destination, std::string name)
{
    std::replace_if(name.begin(), name.end(), [](unsigned char c) { return c < ' '; }, ' ');
    if (!name.empty())
        std::ofstream(destination / "worldname.txt", std::ios::binary | std::ios::trunc) << name;
}

std::string javaWorldName(const fs::path& world)
{
    std::string error;
    const auto level = java::JavaWorldReader(world).read_level_dat(error);
    const auto* data = level ? level->compound("Data") : nullptr;
    return data ? data->string("LevelName").value_or(std::string()) : std::string();
}

int run(const std::string& type, int chunks, const fs::path& source, const fs::path& destination)
{
    WorldSize size;
    for (const auto known : { WorldSize{ 54, 3 }, WorldSize{ 64, 3 }, WorldSize{ 192, 6 }, WorldSize{ 320, 8 } }) {
        if (known.chunks == chunks)
            size = known;
    }
    if (size.chunks != chunks)
        return fail("Unknown world size");

    Progress progress;
    TempDir temp;
    fs::path javaWorld = source;
    std::string name;
    const bool console = type != "java";
    if (console) {
        const auto save = ConsoleSave::open(source, type == "ps3");
        const int version = save ? save->version() : -1;
        if (version < 0)
            return fail("This is not a Minecraft save, or it is damaged");
        name = save->title;
        if (version <= ConsoleSave::NewestDirectVersion) {
            std::string error;
            const auto damaged = writeWindowsSave(*save, destination / "saveData.ms", [&](double f) { progress.report(f); }, error);
            if (!damaged)
                return fail(error);
            if (!save->thumbnail.empty()) {
                fs::create_directories(destination / "thumbnails");
                std::ofstream(destination / "thumbnails" / "thumbData.png", std::ios::binary) << save->thumbnail;
            }
            writeName(destination, name);
            std::printf("FAILED_CHUNKS %zu\n", *damaged);
            return 0;
        }
        std::puts("VIA_JAVA");
        // The format of newer saves is different, so they become a Java world first.
        auto dir = mcfile::File::CreateTempDir(fs::temp_directory_path());
        if (!dir)
            return fail("Could not make a temporary folder");
        temp.path = *dir;
        javaWorld = temp.path / "java";
        fs::create_directories(javaWorld);
        je2be::lce::Options options;
        options.fTempDirectory = temp.path;
        options.fSkipEmptyRegions = true;
        options.fSkipPostProcess = true;
        const unsigned threads = std::max(1U, std::thread::hardware_concurrency());
        progress.setRange(0, 0.8);
        const auto status = type == "xbox360" ? je2be::xbox360::Converter::Run(source, javaWorld, threads, options, &progress)
                                              : je2be::ps3::Converter::Run(source, javaWorld, threads, options, &progress);
        if (!status.ok()) {
            const auto error = status.error();
            return fail(error && !error->fWhat.empty() ? error->fWhat : "This save could not be read");
        }
        progress.setRange(0.8, 1);
    }
    const auto result = JavaConverter(size, !console).convert(javaWorld, destination / "saveData.ms", &progress);
    if (!result.ok)
        return fail(result.error);
    std::error_code ec;
    if (fs::is_regular_file(javaWorld / "icon.png", ec)) {
        fs::create_directories(destination / "thumbnails", ec);
        fs::copy_file(javaWorld / "icon.png", destination / "thumbnails" / "thumbData.png", ec);
    }
    writeName(destination, console ? name : javaWorldName(javaWorld));
    std::printf("ITEMS %zu %zu %zu %zu\n", result.kept_items, result.removed_items, result.outside_items, result.unopened_chests);
    std::printf("FAILED_CHUNKS %zu\n", result.failed_chunks);
    return 0;
}

int list()
{
    for (std::string name; std::getline(std::cin, name);) {
        while (!name.empty() && name.back() == '\r')
            name.pop_back();
        java::NbtCompound state;
        state.insert("Name", java::NbtValue(name));
        const auto block = java::map_modern_block_state(state);
        const auto item = newItem(name);
        std::printf("%s block %d:%d item %d:%d\n", name.c_str(), block.id, block.data, item.id, item.damage);
    }
    return 0;
}

int start(const std::vector<fs::path>& args)
{
    if (args.size() == 2 && args[1] == "list")
        return list();
    if (args.size() != 5)
        return fail("Usage: <java|xbox360|ps3> <54|64|192|320> <source> <destination folder>");
    const auto type = args[1].string();
    if (type != "java" && type != "xbox360" && type != "ps3")
        return fail("Unknown type of world");
    try {
        return run(type, std::atoi(args[2].string().c_str()), args[3], args[4]);
    } catch (const std::exception& e) {
        return fail(e.what());
    } catch (...) {
        return fail("This world could not be read");
    }
}
}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    return start({ argv, argv + argc });
}

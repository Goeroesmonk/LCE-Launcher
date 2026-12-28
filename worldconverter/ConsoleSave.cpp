// SPDX-License-Identifier: GPL-3.0-only
// The steps of the conversion follow LCE Save Converter (GPL-3.0) by dtentiion: https://github.com/dtentiion/LCE-Save-Converter
#include "ConsoleSave.h"

#include <zlib.h>

#include <minecraft-file.hpp>

#include "xbox360/_save-bin.hpp"
#include "xbox360/_stfs.hpp"
#include "xbox360/_stfs-ext.hpp"

#include <je2be/status.hpp>

#include "lce/_lzx-decoder.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

#include "emerald/Java/Nbt.hpp"

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

namespace {
constexpr std::size_t SectorSize = 4096;
constexpr std::size_t SlotCount = 1024;
constexpr std::size_t HeaderSize = 12;
constexpr std::size_t EntrySize = 144;
constexpr std::size_t EntryNameSize = 128;
constexpr std::uint32_t RleFlag = 0x80000000;
// The player file that the Windows builds use for the player who opened the world.
constexpr char HostPlayerFile[] = "players/16141134514358595374.dat";

std::uint32_t be32(const Bytes& d, std::size_t at)
{
    return std::uint32_t(d[at]) << 24 | std::uint32_t(d[at + 1]) << 16 | std::uint32_t(d[at + 2]) << 8 | d[at + 3];
}

std::int16_t be16(const Bytes& d, std::size_t at)
{
    return static_cast<std::int16_t>(d[at] << 8 | d[at + 1]);
}

void put32(Bytes& d, std::size_t at, std::uint32_t v)
{
    for (int i = 0; i < 4; i++)
        d[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
}

void append(Bytes& d, std::uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; i++)
        d.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

Bytes readFile(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

Bytes deflated(const Bytes& in)
{
    uLongf size = compressBound(static_cast<uLong>(in.size()));
    Bytes out(size);
    if (compress2(out.data(), &size, in.data(), static_cast<uLong>(in.size()), 6) != Z_OK)
        return {};
    out.resize(size);
    return out;
}

/** Raw deflate, without the zlib header. */
bool inflateRaw(const std::uint8_t* in, std::size_t size, Bytes& out)
{
    z_stream z{};
    if (inflateInit2(&z, -15) != Z_OK)
        return false;
    z.next_in = const_cast<Bytef*>(in);
    z.avail_in = static_cast<uInt>(size);
    out.clear();
    int result = Z_OK;
    while (result == Z_OK) {
        const auto old = out.size();
        out.resize(old + 65536);
        z.next_out = out.data() + old;
        z.avail_out = 65536;
        result = inflate(&z, Z_NO_FLUSH);
        out.resize(out.size() - z.avail_out);
    }
    inflateEnd(&z);
    return result == Z_STREAM_END;
}

struct Entry {
    std::string name;
    std::size_t start = 0, size = 0;
    std::uint64_t modified = 0;
};

/** Reads the list of files in the save. False if it is not a save. */
bool readEntries(const Bytes& d, std::vector<Entry>& out)
{
    if (d.size() < HeaderSize)
        return false;
    const std::size_t table = be32(d, 0), count = be32(d, 4);
    if (table < HeaderSize || table > d.size() || count == 0 || count > (d.size() - table) / EntrySize)
        return false;
    for (std::size_t i = 0; i < count; i++) {
        const auto at = table + i * EntrySize;
        Entry e;
        for (std::size_t c = 0; c < EntryNameSize; c += 2) {
            const auto unit = be16(d, at + c);
            if (unit == 0)
                break;
            if (unit < 0 || unit > 127)  // the game only uses plain names
                return false;
            e.name += static_cast<char>(unit);
        }
        e.size = be32(d, at + EntryNameSize);
        e.start = be32(d, at + EntryNameSize + 4);
        e.modified = std::uint64_t(be32(d, at + EntryNameSize + 8)) << 32 | be32(d, at + EntryNameSize + 12);
        if (e.size > d.size() || e.start > d.size() - e.size)
            return false;
        out.push_back(e);
    }
    return true;
}

/** An all-air chunk. The game crashes on a chunk that is missing near the player, so damaged ones are replaced by it. */
Bytes emptyChunk(int x, int z)
{
    using namespace emerald::converter::java;
    NbtCompound level("Level");
    level.insert("Blocks", NbtValue(Bytes(32768, 0)));
    level.insert("Data", NbtValue(Bytes(16384, 0)));
    level.insert("SkyLight", NbtValue(Bytes(16384, 0xff)));
    level.insert("BlockLight", NbtValue(Bytes(16384, 0)));
    level.insert("HeightMap", NbtValue(Bytes(256, 0)));
    level.insert("xPos", NbtValue(std::int32_t(x)));
    level.insert("zPos", NbtValue(std::int32_t(z)));
    level.insert("LastUpdate", NbtValue(std::int64_t(0)));
    level.insert("TerrainPopulated", NbtValue(std::int8_t(1)));
    NbtCompound root("");
    root.insert("Level", NbtValue(std::move(level)));
    return write_nbt(root);
}

/** Region x and z from a name such as "DIM-1r.-1.0.mcr". */
std::pair<int, int> regionPosition(const std::string& name)
{
    int x = 0, z = 0;
    const auto at = name.find("r.");
    if (at != std::string::npos)
        std::sscanf(name.c_str() + at, "r.%d.%d.mcr", &x, &z);
    return { x, z };
}

/** Repacks the chunks of a region file with zlib and turns the byte order around. */
Bytes convertRegion(const std::uint8_t* data, std::size_t size, const std::string& name, bool ps3, std::size_t& damaged)
{
    const Bytes in(data, data + size);
    Bytes out(2 * SectorSize, 0);
    if (in.size() < 2 * SectorSize)
        return out;
    for (std::size_t slot = 0; slot < SlotCount; slot++) {
        const auto location = be32(in, slot * 4);
        const std::size_t at = (location >> 8) * SectorSize;
        if (location == 0 || at < 2 * SectorSize)
            continue;
        Bytes chunk;
        std::uint32_t flags = 0, unpackedSize = 0;
        bool ok = false;
        if (at + 8 < in.size()) {
            const auto packed = be32(in, at);
            const std::size_t packedSize = packed & ~RleFlag;
            flags = packed & RleFlag;
            unpackedSize = be32(in, at + 4);
            if (packedSize > 4 && packedSize <= in.size() - at - 8) {
                const auto* body = in.data() + at + 8;
                if (ps3) {
                    // 4 bytes with the unpacked size, then the data
                    ok = inflateRaw(body + 4, packedSize - 4, chunk);
                } else {
                    try {
                        chunk.assign(body, body + packedSize);
                        ok = je2be::lce::detail::LzxDecoder::Decode(chunk) > 0;
                    } catch (const std::exception&) {
                        ok = false;
                    }
                }
            }
        }
        if (!ok || chunk.empty()) {
            const auto [rx, rz] = regionPosition(name);
            chunk = emptyChunk(rx * 32 + int(slot % 32), rz * 32 + int(slot / 32));
            flags = 0;
            unpackedSize = static_cast<std::uint32_t>(chunk.size());
            damaged++;
        }
        const auto packed = deflated(chunk);
        const auto sector = out.size() / SectorSize;
        const auto sectors = (packed.size() + 8 + SectorSize - 1) / SectorSize;
        if (packed.empty() || sectors > 255) {
            damaged++;
            continue;
        }
        put32(out, slot * 4, static_cast<std::uint32_t>(sector << 8 | sectors));
        put32(out, SectorSize + slot * 4, be32(in, SectorSize + slot * 4));
        const auto start = out.size();
        out.resize(start + sectors * SectorSize, 0);
        put32(out, start, static_cast<std::uint32_t>(packed.size()) | flags);
        put32(out, start + 4, unpackedSize);
        std::copy(packed.begin(), packed.end(), out.begin() + static_cast<std::ptrdiff_t>(start) + 8);
    }
    return out;
}

/** Consoles call every world "world" in level.dat and keep the real name outside the save. */
Bytes withLevelName(Bytes nbt, const std::string& name)
{
    static const std::string tag("\x08\x00\x09LevelName", 12);
    const auto it = std::search(nbt.begin(), nbt.end(), tag.begin(), tag.end());
    if (name.empty() || name.size() > 255 || nbt.end() - it < 14)
        return nbt;
    const auto at = static_cast<std::size_t>(it - nbt.begin()) + 12;
    const std::size_t oldSize = nbt[at] << 8 | nbt[at + 1];
    if (at + 2 + oldSize > nbt.size())
        return nbt;
    Bytes out(nbt.begin(), nbt.begin() + static_cast<std::ptrdiff_t>(at));
    out.push_back(0);
    out.push_back(static_cast<std::uint8_t>(name.size()));
    out.insert(out.end(), name.begin(), name.end());
    out.insert(out.end(), nbt.begin() + static_cast<std::ptrdiff_t>(at + 2 + oldSize), nbt.end());
    return out;
}

bool isPlayer(const std::string& name)
{
    return name.ends_with(".dat") && (name.starts_with("players/") || name.starts_with("P_"));
}

/** The name of the world in the PARAM.SFO of a PS3 save. */
std::string sfoTitle(const fs::path& file)
{
    const auto d = readFile(file);
    auto le = [&d](std::size_t at, int bytes) {
        std::uint32_t v = 0;
        for (int i = 0; i < bytes && at + i < d.size(); i++)
            v |= std::uint32_t(d[at + i]) << (8 * i);
        return std::size_t(v);
    };
    auto text = [&d](std::size_t at, std::size_t max) {
        std::string s;
        for (std::size_t i = at; i < d.size() && i - at < max && d[i] != 0; i++)
            s += static_cast<char>(d[i]);
        return s;
    };
    if (d.size() < 20 || std::memcmp(d.data(), "\0PSF", 4) != 0)
        return {};
    const auto keys = le(8, 4), values = le(12, 4), count = le(16, 4);
    for (std::size_t i = 0; i < count && 20 + (i + 1) * 16 <= d.size(); i++) {
        const auto at = 20 + i * 16;
        if (text(keys + le(at, 2), 64) == "SUB_TITLE")
            return text(values + le(at + 12, 4), le(at + 4, 4));
    }
    return {};
}
}  // namespace

int ConsoleSave::version() const
{
    std::vector<Entry> entries;
    return readEntries(data, entries) ? be16(data, 10) : -1;
}

std::optional<ConsoleSave> ConsoleSave::open(const fs::path& source, bool ps3)
{
    ConsoleSave save;
    save.ps3 = ps3;
    if (ps3) {
        save.data = readFile(source / "GAMEDATA");
        save.title = sfoTitle(source / "PARAM.SFO");
        for (const auto* name : { "THUMB", "ICON0.PNG" }) {
            const auto image = readFile(source / name);
            if (save.thumbnail.empty() && image.size() > 8 && std::memcmp(image.data(), "\x89PNG", 4) == 0)
                save.thumbnail.assign(image.begin(), image.end());
        }
        return save.data.empty() ? std::nullopt : std::optional(save);
    }
    auto info = je2be::xbox360::SaveBin::ExtractSavagame(source, save.data);
    if (!info || !je2be::xbox360::SaveBin::DecompressSavegame(save.data))
        return std::nullopt;
    save.thumbnail = info->fThumbnailImage.value_or(std::string());
    try {
        je2be::xbox360::detail::StfsPackage package(new je2be::xbox360::detail::FileIO2(source));
        if (auto* meta = package.GetMetaData()) {
            const auto title = fs::path(meta->displayName).u8string();
            save.title.assign(title.begin(), title.end());
        }
    } catch (...) {  // also throws strings
        // the name is not worth failing for
    }
    return save;
}

std::optional<std::size_t> writeWindowsSave(const ConsoleSave& save,
                                            const fs::path& file,
                                            const std::function<void(double)>& progress,
                                            std::string& error)
{
    std::vector<Entry> entries;
    if (!readEntries(save.data, entries)) {
        error = "This is not a Minecraft save, or it is damaged";
        return std::nullopt;
    }
    const int version = save.version();
    const bool onePlayer = std::count_if(entries.begin(), entries.end(), [](const Entry& e) { return isPlayer(e.name); }) == 1;

    std::size_t damaged = 0;
    Bytes out(HeaderSize, 0);
    std::vector<Entry> written;
    for (std::size_t i = 0; i < entries.size(); i++) {
        auto e = entries[i];
        // Its layout changed in version 6, and the game crashes on the old one. Maps fill in again when they are used.
        if (version < 6 && e.name == "data/mapDataMappings.dat")
            continue;
        const auto* start = save.data.data() + e.start;
        Bytes content;
        if (e.name.ends_with(".mcr") && e.size > 0)
            content = convertRegion(start, e.size, e.name, save.ps3, damaged);
        else
            content.assign(start, start + e.size);
        if (e.name == "level.dat")
            content = withLevelName(std::move(content), save.title);
        if (onePlayer && isPlayer(e.name))
            e.name = HostPlayerFile;
        e.start = out.size();
        e.size = content.size();
        out.insert(out.end(), content.begin(), content.end());
        written.push_back(e);
        progress(0.9 * double(i + 1) / double(entries.size()));
    }
    put32(out, 0, static_cast<std::uint32_t>(out.size()));
    put32(out, 4, static_cast<std::uint32_t>(written.size()));
    const int newVersion = save.ps3 ? ConsoleSave::NewestDirectVersion : version;
    out[8] = save.data[9];
    out[9] = save.data[8];
    out[10] = static_cast<std::uint8_t>(newVersion);
    for (const auto& e : written) {
        for (std::size_t c = 0; c < EntryNameSize / 2; c++)
            append(out, c < e.name.size() ? static_cast<std::uint8_t>(e.name[c]) : 0, 2);
        append(out, e.size, 4);
        append(out, e.start, 4);
        append(out, e.modified, 8);
    }

    const auto packed = deflated(out);
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    Bytes header;
    append(header, 0, 4);
    append(header, out.size(), 4);
    stream.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    stream.write(reinterpret_cast<const char*>(packed.data()), static_cast<std::streamsize>(packed.size()));
    stream.close();
    if (packed.empty() || !stream) {
        error = "The converted world could not be written";
        return std::nullopt;
    }
    progress(1);
    return damaged;
}

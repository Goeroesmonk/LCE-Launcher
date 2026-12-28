// SPDX-License-Identifier: GPL-3.0-only
#include "Items.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <optional>
#include <unordered_set>

#include "emerald/Java/BlockMapping.hpp"

using namespace emerald::converter::java;

namespace {
constexpr int WaterFlag = 0x2000, SplashFlag = 0x4000;  // of the damage value of potions
constexpr std::size_t MaxName = 64, MaxPages = 50, MaxPage = 255;

std::string plainName(std::string name)
{
    if (name.starts_with("minecraft:"))
        name.erase(0, 10);
    return name;
}

std::optional<std::int64_t> number(const NbtCompound& in, const char* name)
{
    if (const auto v = in.i32(name))
        return *v;
    if (const auto v = in.i16(name))
        return *v;
    if (const auto v = in.byte(name))
        return *v;
    if (const auto v = in.i64(name))
        return *v;
    return std::nullopt;
}

NbtValue shortTag(std::int64_t value)
{
    return NbtValue(static_cast<std::int16_t>(value));
}

// ---------------------------------------------------------------------------
// Texts
// ---------------------------------------------------------------------------
void addText(const nlohmann::json& in, std::string& out)
{
    if (in.is_string()) {
        out += in.get<std::string>();
    } else if (in.is_array()) {
        for (const auto& part : in)
            addText(part, out);
    } else if (in.is_object()) {
        if (const auto text = in.find("text"); text != in.end() && text->is_string())
            out += text->get<std::string>();
        if (const auto extra = in.find("extra"); extra != in.end())
            addText(*extra, out);
    }
}

/** Names and pages are plain text, JSON or (since 1.21.5) tags. */
std::string readText(const NbtValue* in, bool json)
{
    if (!in)
        return {};
    if (const auto* text = in->get<std::string>()) {
        if (json && !text->empty() && (text->front() == '{' || text->front() == '[' || text->front() == '"')) {
            const auto parsed = nlohmann::json::parse(*text, nullptr, false);
            if (!parsed.is_discarded()) {
                std::string out;
                addText(parsed, out);
                return out;
            }
        }
        return *text;
    }
    std::string out;
    if (const auto* list = in->get<NbtValue::List>()) {
        for (const auto& part : *list)
            out += readText(&part, json);
    } else if (const auto* compound = in->compound()) {
        if (const auto* raw = compound->get("raw"))  // of books
            return readText(raw, json);
        if (const auto* wrapped = compound->get(""))  // a text in a list that also has styled ones
            return readText(wrapped, json);
        out = readText(compound->get("text"), false) + readText(compound->get("extra"), json);
    }
    return out;
}

/** Cuts a text without leaving half a character at the end. */
std::string shorten(std::string text, std::size_t max)
{
    if (text.size() > max) {
        while (max > 0 && (static_cast<unsigned char>(text[max]) & 0xC0) == 0x80)
            max--;
        text.resize(max);
    }
    return text;
}

// ---------------------------------------------------------------------------
// Enchantments, potions and spawn eggs
// ---------------------------------------------------------------------------
int enchantment(const std::string& name)
{
    // Only those that every LCE build has
    static const std::unordered_map<std::string_view, int> ids = {
        { "protection", 0 }, { "fire_protection", 1 }, { "feather_falling", 2 }, { "blast_protection", 3 }, { "projectile_protection", 4 },
        { "respiration", 5 }, { "aqua_affinity", 6 }, { "thorns", 7 }, { "sharpness", 16 }, { "smite", 17 }, { "bane_of_arthropods", 18 },
        { "knockback", 19 }, { "fire_aspect", 20 }, { "looting", 21 }, { "efficiency", 32 }, { "silk_touch", 33 }, { "unbreaking", 34 },
        { "fortune", 35 }, { "power", 48 }, { "punch", 49 }, { "flame", 50 }, { "infinity", 51 },
    };
    const auto it = ids.find(name);
    return it == ids.end() ? -1 : it->second;
}

bool knownEnchantment(std::int64_t id)
{
    return (id >= 0 && id <= 7) || (id >= 16 && id <= 21) || (id >= 32 && id <= 35) || (id >= 48 && id <= 51);
}

NbtValue::List enchantments(const NbtValue* in)
{
    NbtValue::List out;
    const auto add = [&out](std::int64_t id, std::int64_t level) {
        if (!knownEnchantment(id) || level < 1)
            return;
        NbtCompound tag;
        tag.insert("id", shortTag(id));
        tag.insert("lvl", shortTag(std::min<std::int64_t>(level, 10)));
        out.push_back(NbtValue(std::move(tag)));
    };
    if (!in)
        return out;
    if (const auto* list = in->get<NbtValue::List>()) {
        for (const auto& entry : *list) {
            const auto* tag = entry.compound();
            if (!tag)
                continue;
            const auto name = tag->string("id");
            add(name ? enchantment(plainName(*name)) : number(*tag, "id").value_or(-1), number(*tag, "lvl").value_or(1));
        }
    } else if (const auto* map = in->compound()) {
        const auto* levels = map->compound("levels");  // until 1.21.4
        for (const auto& [name, value] : (levels ? levels : map)->tags) {
            NbtCompound level;
            level.insert("lvl", value);
            add(enchantment(plainName(name)), number(level, "lvl").value_or(0));
        }
    }
    return out;
}

std::optional<int> potion(std::string name, bool splash)
{
    name = plainName(name);
    const int flags = splash ? SplashFlag : 0;
    if (name.empty() || name == "water")
        return flags;
    if (name == "awkward")
        return flags | 16;
    if (name == "thick")
        return flags | 32;
    if (name == "mundane")
        return flags | WaterFlag;
    int extra = 0;
    if (name.starts_with("strong_")) {
        extra = 32;
        name.erase(0, 7);
    } else if (name.starts_with("long_")) {
        extra = 64;
        name.erase(0, 5);
    }
    static const std::unordered_map<std::string_view, int> effects = {
        { "regeneration", 1 }, { "swiftness", 2 }, { "fire_resistance", 3 }, { "poison", 4 },    { "healing", 5 },         { "night_vision", 6 },
        { "weakness", 8 },     { "strength", 9 },  { "slowness", 10 },       { "harming", 12 }, { "water_breathing", 13 }, { "invisibility", 14 },
    };
    const auto it = effects.find(name);
    if (it == effects.end())
        return std::nullopt;
    return flags | WaterFlag | extra | it->second;
}

int spawnEgg(std::string name)
{
    static const std::unordered_map<std::string_view, int> mobs = {
        { "creeper", 50 }, { "skeleton", 51 }, { "spider", 52 }, { "zombie", 54 }, { "slime", 55 }, { "ghast", 56 },
        { "zombified_piglin", 57 }, { "zombie_pigman", 57 }, { "pigzombie", 57 }, { "enderman", 58 }, { "cave_spider", 59 },
        { "cavespider", 59 }, { "silverfish", 60 }, { "blaze", 61 }, { "magma_cube", 62 }, { "lavaslime", 62 }, { "bat", 65 }, { "witch", 66 },
        { "pig", 90 }, { "sheep", 91 }, { "cow", 92 }, { "chicken", 93 }, { "squid", 94 }, { "wolf", 95 }, { "mooshroom", 96 },
        { "mushroomcow", 96 }, { "ocelot", 98 }, { "ozelot", 98 }, { "horse", 100 }, { "entityhorse", 100 }, { "villager", 120 },
    };
    name = plainName(name);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto it = mobs.find(name);
    return it == mobs.end() ? 0 : it->second;
}

// ---------------------------------------------------------------------------
// Numbers
// ---------------------------------------------------------------------------
/** The item for a block that every LCE build has. Which way it faces and so on is left out. */
ItemNumber itemOfBlock(LegacyBlockState block)
{
    const std::int16_t id = block.id, data = block.data;
    switch (id) {
        case 0: case 8: case 9: case 10: case 11: case 34: case 36: case 51: case 59: case 90: case 104: case 105: case 115: case 119:
        case 127: case 132: case 141: case 142: case 144:
            return {};
        case 26: return { 355, 0 };
        case 55: return { 331, 0 };
        case 62: return { 61, 0 };
        case 63: case 68: return { 323, 0 };
        case 64: return { 324, 0 };
        case 71: return { 330, 0 };
        case 74: return { 73, 0 };
        case 75: return { 76, 0 };
        case 83: return { 338, 0 };
        case 92: return { 354, 0 };
        case 93: case 94: return { 356, 0 };
        case 117: return { 379, 0 };
        case 118: return { 380, 0 };
        case 124: return { 123, 0 };
        case 140: return { 390, 0 };
        case 149: case 150: return { 404, 0 };
        case 43: case 44: return { 44, static_cast<std::int16_t>(data & 7) };
        case 125: case 126: return { 126, static_cast<std::int16_t>(data & 3) };
        case 5: case 6: case 17: case 18: return { id, static_cast<std::int16_t>(data & 3) };
        case 24: case 31: case 35: case 95: case 97: case 98: case 139: case 159: case 160: case 171: return { id, data };
        case 155: return { id, static_cast<std::int16_t>(std::min<int>(data, 2)) };
        default: return { id, 0 };
    }
}

/** Block numbers up to 173 that not every build has, or only with fewer kinds. */
bool everyBuildHas(ItemNumber item)
{
    if (item.id >= 256)
        return true;
    if (item.id > 160 && !(item.id >= 170 && item.id <= 173))
        return false;
    switch (item.id) {
        case 1: case 3: case 12: case 19: case 38: return item.damage == 0;
        case 5: case 6: case 17: case 18: case 126: return item.damage < 4;
        default: return true;
    }
}

ItemNumber oldItem(std::int16_t id, std::int16_t damage)
{
    if (id >= 427 && id <= 431)  // doors of other kinds of wood
        return { 324, 0 };
    if (id >= 444 && id <= 448)  // the same for boats
        return { 333, 0 };
    if (id >= 256 || everyBuildHas({ id, damage }))
        return { id, damage };
    switch (id) {
        case 1: case 3: case 12: case 19: case 38: return { id, 0 };
        case 5: case 6: case 126: return { id, static_cast<std::int16_t>(damage == 5 ? 1 : 3) };
        case 161: return { 18, static_cast<std::int16_t>(damage & 1 ? 1 : 3) };
        case 162: return { 17, static_cast<std::int16_t>(damage & 1 ? 1 : 3) };
        case 163: return { 136, 0 };
        case 164: return { 134, 0 };
        default: break;
    }
    std::vector<std::uint8_t> blocks{ static_cast<std::uint8_t>(id) }, data{ static_cast<std::uint8_t>(damage) };
    remap_blocks(blocks, data);
    return itemOfBlock({ blocks[0], data[0] });
}

/** The same tool or armor in a material that LCE has, and how much longer or shorter that lasts. */
struct OlderItem {
    std::string name;
    int uses = 1, usesInJava = 1;
};

OlderItem olderItem(const std::string& name)
{
    static const std::unordered_map<std::string_view, int> armor = { { "helmet", 11 }, { "chestplate", 16 }, { "leggings", 15 }, { "boots", 13 } };
    static const std::unordered_set<std::string_view> tools = { "sword", "pickaxe", "axe", "shovel", "hoe" };
    if (name == "leather_horse_armor" || name == "copper_horse_armor")
        return { "leather" };
    if (name == "netherite_horse_armor")
        return { "diamond_horse_armor" };
    const bool copper = name.starts_with("copper_");
    if (!copper && !name.starts_with("netherite_"))
        return { name };
    const auto part = name.substr(name.find('_') + 1);
    if (tools.contains(part))
        return copper ? OlderItem{ "stone_" + part, 131, 190 } : OlderItem{ "diamond_" + part, 1561, 2031 };
    if (const auto it = armor.find(part); it != armor.end())
        return copper ? OlderItem{ "golden_" + part, it->second * 7, it->second * 11 }
                      : OlderItem{ "diamond_" + part, it->second * 33, it->second * 37 };
    return { name };
}

// ---------------------------------------------------------------------------
// Items
// ---------------------------------------------------------------------------
class ItemReader {
   public:
    ItemReader(bool newNames, std::size_t slots, ItemCounts* counts) : m_newNames(newNames), m_slots(slots), m_counts(counts) {}

    void read(const NbtValue::List& items)
    {
        for (const auto& entry : items) {
            if (const auto* item = entry.compound()) {
                unpack(*item);
                add(*item, number(*item, "Slot").value_or(-1) & 0xff);
            }
        }
        // What was in bundles and shulker boxes goes in the slots that are left. Bundles can have bundles in them.
        for (std::size_t i = 0; i < m_packed.size(); i++) {
            unpack(*m_packed[i]);
            add(*m_packed[i], freeSlot());
        }
    }

    NbtValue::List items() const
    {
        NbtValue::List out;
        for (const auto& [slot, item] : m_items)
            out.push_back(NbtValue(item));
        return out;
    }

   private:
    std::int64_t freeSlot() const
    {
        for (std::size_t slot = 0; slot < m_slots; slot++) {
            if (std::none_of(m_items.begin(), m_items.end(), [slot](const auto& item) { return item.first == static_cast<std::int64_t>(slot); }))
                return static_cast<std::int64_t>(slot);
        }
        return -1;
    }

    /** Remembers the items inside this one. */
    void unpack(const NbtCompound& item)
    {
        const auto* tag = item.compound("tag");
        const auto* components = item.compound("components");
        const NbtValue::List* inside = nullptr;
        if (const auto* blockTag = tag ? tag->compound("BlockEntityTag") : nullptr)
            inside = blockTag->list("Items");
        if (!inside && tag)
            inside = tag->list("Items");
        if (!inside && components)
            inside = components->list("minecraft:bundle_contents");
        if (!inside && components)
            inside = components->list("minecraft:container");
        for (const auto& entry : inside ? *inside : NbtValue::List()) {
            const auto* inner = entry.compound();
            if (inner && inner->compound("item"))  // of shulker boxes, next to the slot
                inner = inner->compound("item");
            if (inner)
                m_packed.push_back(inner);
        }
    }

    void add(const NbtCompound& in, std::int64_t slot)
    {
        auto out = slot >= 0 && slot < static_cast<std::int64_t>(m_slots) ? convert(in) : std::nullopt;
        if (!out) {
            const auto name = in.string("id").value_or("");
            if (m_counts && name != "minecraft:air")
                m_counts->removed++;
            return;
        }
        out->insert("Slot", NbtValue(static_cast<std::int8_t>(slot)));
        m_items.emplace_back(slot, std::move(*out));
        if (m_counts)
            m_counts->kept++;
    }

    std::optional<NbtCompound> convert(const NbtCompound& in) const
    {
        const auto* tag = in.compound("tag");
        const auto* components = in.compound("components");
        const auto component = [components](const char* name) { return components ? components->get(name) : nullptr; };
        const auto name = plainName(in.string("id").value_or(std::string()));
        const auto numericId = in.i16("id");
        if (name.empty() && !numericId)
            return std::nullopt;

        ItemNumber item;
        std::int64_t damage = number(in, "Damage").value_or(0);
        const bool splash = name == "splash_potion";
        const bool isPotion = splash || (name == "potion" && (m_newNames || (tag && tag->contains("Potion"))));
        if (isPotion) {
            std::string effect = tag ? tag->string("Potion").value_or(std::string()) : std::string();
            if (const auto* contents = component("minecraft:potion_contents")) {
                if (const auto* text = contents->get<std::string>())
                    effect = *text;
                else if (const auto* compound = contents->compound())
                    effect = compound->string("potion").value_or(std::string());
            }
            const auto kind = potion(effect, splash);
            if (!kind)
                return std::nullopt;
            item = { 373, static_cast<std::int16_t>(*kind) };
        } else if (m_newNames && name.ends_with("_spawn_egg")) {
            item = { 383, static_cast<std::int16_t>(spawnEgg(name.substr(0, name.size() - 10))) };
            if (item.damage == 0)
                return std::nullopt;
        } else if (m_newNames && (name == "filled_map" || name.ends_with("_map"))) {
            item = { 358, 0 };
        } else if (m_newNames) {
            item = newItem(name);
            if (item.damage == 0) {  // the ones with a number there have no wear
                damage = tag ? number(*tag, "Damage").value_or(0) : 0;
                if (components)
                    damage = number(*components, "minecraft:damage").value_or(damage);
                const auto older = olderItem(name);
                damage = std::clamp<std::int64_t>(damage, 0, 0x7fff) * older.uses / older.usesInJava;
                item.damage = static_cast<std::int16_t>(std::clamp<std::int64_t>(damage, 0, 0x7fff));
            }
        } else {
            std::int16_t id = numericId.value_or(0);
            if (!name.empty()) {
                const auto it = OldItems.find(name);
                id = it == OldItems.end() ? 0 : it->second;
            }
            if (id == 438 || id == 440 || id == 441)  // potions and arrows whose effect is not in the damage value
                return std::nullopt;
            item = oldItem(id, static_cast<std::int16_t>(damage));
            if (id == 383 && item.damage == 0) {
                const auto* entity = tag ? tag->compound("EntityTag") : nullptr;
                item.damage = static_cast<std::int16_t>(spawnEgg(entity ? entity->string("id").value_or("") : ""));
                if (item.damage == 0)
                    return std::nullopt;
            }
        }
        if (item.id == 358)  // The drawing of a map is not converted, so it would show another one.
            item = { 395, 0 };
        if (item.id <= 0)
            return std::nullopt;

        NbtCompound out;
        out.insert("id", shortTag(item.id));
        const auto count = number(in, "Count").value_or(number(in, "count").value_or(1));
        if (count <= 0)
            return std::nullopt;
        out.insert("Count", NbtValue(static_cast<std::int8_t>(std::min<std::int64_t>(count, 64))));
        out.insert("Damage", shortTag(item.damage));

        NbtCompound newTag;
        // The same item can have both an own name and a color.
        NbtCompound display;
        const auto* oldDisplay = tag ? tag->compound("display") : nullptr;
        auto shownName = readText(component("minecraft:custom_name"), true);
        if (shownName.empty() && oldDisplay)
            shownName = readText(oldDisplay->get("Name"), m_newNames);
        if (!shownName.empty())
            display.insert("Name", NbtValue(shorten(shownName, MaxName)));
        if (item.id >= 298 && item.id <= 301) {
            auto color = oldDisplay ? number(*oldDisplay, "color") : std::nullopt;
            if (components) {
                const auto* dyed = components->compound("minecraft:dyed_color");
                color = dyed ? number(*dyed, "rgb") : number(*components, "minecraft:dyed_color");
            }
            if (color)
                display.insert("color", NbtValue(static_cast<std::int32_t>(*color & 0xffffff)));
        }
        if (!display.tags.empty())
            newTag.insert("display", NbtValue(std::move(display)));

        const auto enchanted = [&](const char* componentName, const char* newName, const char* oldName) {
            auto list = enchantments(component(componentName));
            for (const char* key : { newName, oldName }) {
                if (list.empty() && tag)
                    list = enchantments(tag->get(key));
            }
            if (!list.empty())
                newTag.insert(oldName, NbtValue(std::move(list)));
        };
        if (item.id == 403) {
            enchanted("minecraft:stored_enchantments", "StoredEnchantments", "StoredEnchantments");
            if (!newTag.contains("StoredEnchantments"))
                return std::nullopt;
        } else {
            enchanted("minecraft:enchantments", "Enchantments", "ench");
        }
        if (item.id == 386 || item.id == 387)
            addBook(newTag, tag, components, item.id == 387);
        if (!newTag.tags.empty())
            out.insert("tag", NbtValue(std::move(newTag)));
        return out;
    }

    void addBook(NbtCompound& out, const NbtCompound* tag, const NbtCompound* components, bool written) const
    {
        const auto* book = tag;
        if (components)
            book = components->compound(written ? "minecraft:written_book_content" : "minecraft:writable_book_content");
        if (!book)
            return;
        NbtValue::List pages;
        const auto* source = book->list("pages");
        for (const auto& page : source ? *source : NbtValue::List()) {
            if (pages.size() >= MaxPages)
                break;
            NbtCompound text;
            text.insert("text", NbtValue(shorten(readText(&page, written), MaxPage)));
            pages.push_back(NbtValue(std::move(text)));
        }
        if (!pages.empty())
            out.insert("pages", NbtValue(std::move(pages)));
        if (written) {
            out.insert("title", NbtValue(shorten(readText(book->get("title"), false), MaxName)));
            out.insert("author", NbtValue(shorten(readText(book->get("author"), false), MaxName)));
        }
    }

    bool m_newNames;
    std::size_t m_slots;
    ItemCounts* m_counts;
    std::vector<std::pair<std::int64_t, NbtCompound>> m_items;
    std::vector<const NbtCompound*> m_packed;
};

struct Container {
    const char* id;
    std::size_t slots;
};

std::optional<Container> containerOf(std::uint8_t block)
{
    switch (block) {
        case 54: case 146: return Container{ "Chest", 27 };
        case 23: return Container{ "Trap", 9 };
        case 158: return Container{ "Dropper", 9 };
        case 154: return Container{ "Hopper", 5 };
        case 61: case 62: return Container{ "Furnace", 3 };
        case 117: return Container{ "Cauldron", 4 };  // what the game calls brewing stands
        default: return std::nullopt;
    }
}
}  // namespace

std::string plainText(const NbtValue& text)
{
    return readText(&text, true);
}

ItemNumber newItem(const std::string& name)
{
    // Boats are the same item in another kind of wood.
    if ((name.ends_with("_boat") || name.ends_with("_raft")) && !name.ends_with("_chest_boat") && !name.ends_with("_chest_raft"))
        return { 333, 0 };
    if (name.ends_with("_bed"))
        return { 355, 0 };
    if (name.ends_with("_banner")) {
        const auto it = NewItems.find(name);
        return it == NewItems.end() ? ItemNumber() : it->second;
    }
    const auto it = NewItems.find(olderItem(name).name);
    if (it != NewItems.end() && !(it->second.id >= 427 && it->second.id <= 431) && everyBuildHas(it->second))
        return it->second;
    // Signs and doors are not placed as a block with the same name in the list, but do have a similar one.
    if (!BlockNames.contains(name) && !name.ends_with("_sign") && !name.ends_with("_door"))
        return {};
    NbtCompound state;
    state.insert("Name", NbtValue(name));
    return itemOfBlock(map_modern_block_state(state));
}

NbtValue::List convertContainers(const NbtValue::List& source, bool newNames, std::vector<std::uint8_t>& blocks, ItemCounts* counts)
{
    NbtValue::List out;
    for (const auto& entry : source) {
        const auto* in = entry.compound();
        if (!in)
            continue;
        const auto x = number(*in, "x"), y = number(*in, "y"), z = number(*in, "z");
        const auto* items = in->list("Items");
        if (!x || !y || !z || *y < 0 || *y > 127) {
            if (counts && items)
                counts->outside += items->size();
            continue;
        }
        auto& block = blocks[((*x & 15) * 16 + (*z & 15)) * 128 + *y];
        const auto container = containerOf(block);
        if (!container) {
            if (counts && items)
                counts->removed += items->size();
            continue;
        }
        const auto id = plainName(in->string("id").value_or(std::string()));
        if (block == 54 && (id == "barrel" || id == "shulker_box" || id.ends_with("_shulker_box")) && ((*x + *z) & 1))
            block = 146;
        if (counts && in->contains("LootTable"))
            counts->unopened++;

        ItemReader reader(newNames, container->slots, counts);
        if (items)
            reader.read(*items);
        NbtCompound tag;
        tag.insert("id", NbtValue(container->id));
        tag.insert("x", NbtValue(static_cast<std::int32_t>(*x)));
        tag.insert("y", NbtValue(static_cast<std::int32_t>(*y)));
        tag.insert("z", NbtValue(static_cast<std::int32_t>(*z)));
        tag.insert("Items", NbtValue(reader.items()));
        if (block == 61 || block == 62) {
            tag.insert("BurnTime", shortTag(0));
            tag.insert("CookTime", shortTag(0));
        } else if (block == 117) {
            tag.insert("BrewTime", NbtValue(std::int32_t(0)));
        } else if (block == 154) {
            tag.insert("TransferCooldown", NbtValue(std::int32_t(0)));
        }
        out.push_back(NbtValue(std::move(tag)));
    }
    return out;
}

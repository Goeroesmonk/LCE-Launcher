// SPDX-License-Identifier: GPL-3.0-only
#include "SimilarBlocks.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>
#include <unordered_map>

using emerald::converter::java::LegacyBlockState;
using emerald::converter::java::NbtCompound;

namespace {
using Name = std::string_view;

std::string property(const NbtCompound* properties, const char* name)
{
    return properties ? properties->string(name).value_or(std::string()) : std::string();
}

LegacyBlockState block(int id, int data = 0)
{
    return { static_cast<std::uint8_t>(id), static_cast<std::uint8_t>(data) };
}

/** Of dispensers, furnaces and chests. */
int facing(const NbtCompound* properties, bool horizontal)
{
    const auto value = property(properties, "facing");
    if (!horizontal && value == "down")
        return 0;
    if (!horizontal && value == "up")
        return 1;
    return value == "north" ? 2 : value == "west" ? 4 : value == "east" ? 5 : 3;
}

int axis(const NbtCompound* properties)
{
    const auto value = property(properties, "axis");
    return value == "x" ? 4 : value == "z" ? 8 : 0;
}

LegacyBlockState stairs(int id, const NbtCompound* properties)
{
    const auto value = property(properties, "facing");
    const int data = value == "west" ? 1 : value == "south" ? 2 : value == "north" ? 3 : 0;
    return block(id, data | (property(properties, "half") == "top" ? 4 : 0));
}

LegacyBlockState slab(int id, int doubleId, int kind, const NbtCompound* properties)
{
    const auto type = property(properties, "type");
    return type == "double" ? block(doubleId, kind) : block(id, kind | (type == "top" ? 8 : 0));
}

/** LCE has oak (0), spruce (1), birch (2) and jungle (3) in every build. The others become the one with the closest color. */
struct Wood {
    Name name;
    int kind;
};
constexpr std::array Woods{ Wood{ "dark_oak", 1 }, Wood{ "pale_oak", 2 }, Wood{ "oak", 0 },     Wood{ "spruce", 1 },
                            Wood{ "birch", 2 },    Wood{ "jungle", 3 },   Wood{ "acacia", 3 },  Wood{ "mangrove", 3 },
                            Wood{ "cherry", 2 },   Wood{ "bamboo", 2 },   Wood{ "crimson", 3 }, Wood{ "warped", 1 } };

std::optional<LegacyBlockState> wooden(Name name, const NbtCompound* properties)
{
    for (const auto& wood : Woods) {
        if (!name.starts_with(wood.name) || name.size() <= wood.name.size() || name[wood.name.size()] != '_')
            continue;
        const auto part = name.substr(wood.name.size() + 1);
        if (part == "planks" || part == "mosaic")
            return block(5, wood.kind);
        if (part == "log" || part == "stem" || part == "block")
            return block(17, wood.kind | axis(properties));
        if (part == "wood" || part == "hyphae")
            return block(17, wood.kind | 12);
        if (part == "leaves")  // the 4 keeps them from disappearing
            return block(18, wood.kind | (property(properties, "persistent") == "true" ? 4 : 0));
        if (part == "sapling")
            return block(6, wood.kind);
        if (part == "propagule")
            return block(6, wood.kind);
        if (part == "slab" || part == "mosaic_slab")
            return slab(126, 125, wood.kind, properties);
        if (part == "stairs" || part == "mosaic_stairs")
            return stairs(wood.kind == 0 ? 53 : 133 + wood.kind, properties);
        if (part == "shelf")
            return block(0);
        return std::nullopt;
    }
    return std::nullopt;
}

int stairsOf(Name material)
{
    static const std::unordered_map<Name, int> materials = {
        { "cobblestone", 67 }, { "mossy_cobblestone", 67 }, { "stone", 67 }, { "cobbled_deepslate", 67 }, { "blackstone", 67 },
        { "andesite", 67 }, { "tuff", 67 }, { "brick", 108 }, { "granite", 108 }, { "polished_granite", 108 }, { "mud_brick", 108 },
        { "resin_brick", 108 }, { "nether_brick", 114 }, { "red_nether_brick", 114 }, { "sandstone", 128 },
        { "smooth_sandstone", 128 }, { "red_sandstone", 128 }, { "smooth_red_sandstone", 128 }, { "end_stone_brick", 128 },
        { "quartz", 156 }, { "smooth_quartz", 156 }, { "purpur", 156 },
        { "cut_copper", 156 },  // there are no iron stairs, these have the closest color
    };
    const auto it = materials.find(material);
    return it == materials.end() ? 109 : it->second;  // stone bricks
}

int color(Name& name)
{
    constexpr std::array<Name, 16> colors{ "white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
                                           "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black" };
    for (int i = 0; i < 16; i++) {
        if (name.starts_with(colors[i]) && name.size() > colors[i].size() && name[colors[i].size()] == '_') {
            name.remove_prefix(colors[i].size() + 1);
            return i;
        }
    }
    return -1;
}

const std::unordered_map<Name, LegacyBlockState>& plain()
{
    static const std::unordered_map<Name, LegacyBlockState> blocks = {
        // Copper is iron, but bulbs still give light
        { "copper_block", block(42) }, { "cut_copper", block(42) }, { "chiseled_copper", block(42) },
        { "copper_grate", block(42) }, { "raw_copper_block", block(42) }, { "copper_bulb", block(89) },
        { "copper_ore", block(1) }, { "deepslate_copper_ore", block(1) }, { "raw_iron_block", block(15) }, { "raw_gold_block", block(14) },
        // Nether
        { "netherite_block", block(173) }, { "ancient_debris", block(112) }, { "crying_obsidian", block(49) }, { "respawn_anchor", block(49) },
        { "nether_gold_ore", block(153) }, { "soul_soil", block(88) }, { "basalt", block(1) }, { "polished_basalt", block(1) },
        { "crimson_nylium", block(87) }, { "warped_nylium", block(87) }, { "warped_wart_block", block(35, 9) }, { "shroomlight", block(89) },
        { "crimson_fungus", block(40) }, { "warped_fungus", block(39) }, { "crimson_roots", block(31, 1) }, { "warped_roots", block(31, 1) },
        { "nether_sprouts", block(31, 1) }, { "cracked_nether_bricks", block(112) }, { "chiseled_nether_bricks", block(112) },
        { "gilded_blackstone", block(4) }, { "polished_blackstone", block(1) }, { "polished_blackstone_bricks", block(98) },
        { "cracked_polished_blackstone_bricks", block(98, 2) }, { "chiseled_polished_blackstone", block(98, 3) },
        // Stone and earth
        { "calcite", block(155) }, { "polished_tuff", block(1) }, { "tuff_bricks", block(98) }, { "chiseled_tuff", block(98, 3) },
        { "chiseled_tuff_bricks", block(98, 3) }, { "reinforced_deepslate", block(98, 3) }, { "mud", block(3) }, { "packed_mud", block(159, 12) },
        { "mud_bricks", block(45) }, { "muddy_mangrove_roots", block(3) }, { "mangrove_roots", block(17, 3) },
        { "suspicious_sand", block(12) }, { "suspicious_gravel", block(13) }, { "resin_block", block(159, 1) }, { "resin_bricks", block(45) },
        { "chiseled_resin_bricks", block(45) }, { "smooth_quartz", block(155) }, { "chiseled_quartz_block", block(155, 1) },
        { "terracotta", block(172) }, { "tinted_glass", block(95, 15) }, { "pale_moss_block", block(48) },
        { "sulfur", block(159, 4) }, { "polished_sulfur", block(159, 4) }, { "sulfur_bricks", block(45) }, { "chiseled_sulfur", block(159, 4) },
        { "cinnabar", block(159, 14) }, { "polished_cinnabar", block(159, 14) }, { "cinnabar_bricks", block(45) }, { "chiseled_cinnabar", block(159, 14) },
        // Snow and ice
        { "frosted_ice", block(79) }, { "powder_snow", block(80) },
        // Sculk
        { "sculk", block(35, 15) }, { "sculk_catalyst", block(35, 15) }, { "sculk_sensor", block(35, 15) },
        { "calibrated_sculk_sensor", block(35, 15) }, { "sculk_shrieker", block(35, 15) },
        // Sea
        { "conduit", block(89) }, { "dried_kelp_block", block(159, 13) }, { "tube_coral_block", block(35, 11) },
        { "brain_coral_block", block(35, 6) }, { "bubble_coral_block", block(35, 10) }, { "fire_coral_block", block(35, 14) },
        { "horn_coral_block", block(35, 4) }, { "dead_tube_coral_block", block(1) }, { "dead_brain_coral_block", block(1) },
        { "dead_bubble_coral_block", block(1) }, { "dead_fire_coral_block", block(1) }, { "dead_horn_coral_block", block(1) },
        // Bees, slime and light
        { "honey_block", block(35, 1) }, { "honeycomb_block", block(35, 1) }, { "bee_nest", block(170) }, { "beehive", block(170) },
        { "slime_block", block(35, 5) }, { "target", block(170) }, { "ochre_froglight", block(89) }, { "verdant_froglight", block(89) },
        { "pearlescent_froglight", block(89) }, { "end_rod", block(50) }, { "soul_torch", block(50) }, { "copper_torch", block(50) },
        { "soul_lantern", block(50) }, { "copper_lantern", block(50) }, { "soul_campfire", block(50) }, { "candle", block(50) },
        { "soul_fire", block(51) },
        // Tables and machines
        { "cartography_table", block(58) }, { "fletching_table", block(58) }, { "smithing_table", block(58) }, { "crafter", block(58) },
        { "composter", block(118) }, { "grindstone", block(145) }, { "chipped_anvil", block(145) }, { "damaged_anvil", block(145) },
        { "lectern", block(47) }, { "chiseled_bookshelf", block(47) }, { "observer", block(4) }, { "scaffolding", block(85) },
        { "lightning_rod", block(101) }, { "copper_bars", block(101) }, { "copper_chain", block(101) }, { "iron_chain", block(101) },
        { "heavy_core", block(101) }, { "vault", block(98) }, { "trial_spawner", block(98) }, { "decorated_pot", block(45) },
        { "creaking_heart", block(17, 2) }, { "jigsaw", block(1) }, { "test_block", block(1) }, { "test_instance_block", block(1) },
        { "chain_command_block", block(1) }, { "repeating_command_block", block(1) }, { "lava_cauldron", block(118) },
        { "powder_snow_cauldron", block(118) }, { "candle_cake", block(92) }, { "end_portal", block(119) },
        // Plants
        { "moss_carpet", block(171, 13) }, { "pale_moss_carpet", block(171, 8) }, { "bush", block(31, 1) }, { "firefly_bush", block(31, 1) },
        { "tall_dry_grass", block(31, 1) }, { "sweet_berry_bush", block(31, 1) }, { "bamboo_sapling", block(83) },
        { "azalea_leaves", block(18) }, { "flowering_azalea_leaves", block(18) }, { "lily_of_the_valley", block(38) },
        { "wither_rose", block(38) }, { "torchflower", block(38) }, { "pitcher_plant", block(38) }, { "open_eyeblossom", block(38) },
        { "closed_eyeblossom", block(38) }, { "cactus_flower", block(38) }, { "allium", block(38) }, { "red_tulip", block(38) },
        { "orange_tulip", block(38) }, { "white_tulip", block(38) }, { "golden_dandelion", block(37) },
        { "dead_tube_coral", block(32) }, { "dead_brain_coral", block(32) }, { "dead_bubble_coral", block(32) },
        { "dead_fire_coral", block(32) }, { "dead_horn_coral", block(32) },
    };
    return blocks;
}

bool containsCopper(Name name)
{
    return name.find("copper") != Name::npos || name.ends_with("lightning_rod");
}

std::optional<LegacyBlockState> find(Name name, const NbtCompound* properties)
{
    // The same blocks with something done to them
    if (name.starts_with("waxed_"))
        name.remove_prefix(6);
    for (const Name age : { "exposed_", "weathered_", "oxidized_" }) {
        if (name.starts_with(age) && containsCopper(name))
            name.remove_prefix(age.size());
    }
    if (name == "copper")  // "exposed_copper" is the block
        name = "copper_block";
    if (name == "copper_door") {
        NbtCompound state;
        state.insert("Name", emerald::converter::java::NbtValue(std::string("iron_door")));
        if (properties)
            state.insert("Properties", emerald::converter::java::NbtValue(*properties));
        return emerald::converter::java::map_modern_block_state(state);
    }
    for (const Name prefix : { "infested_", "petrified_", "stripped_" }) {
        if (name.starts_with(prefix)) {
            name.remove_prefix(prefix.size());
            if (auto found = find(name, properties))
                return found;
            return emerald::converter::java::map_modern_block_state([&] {
                NbtCompound state;
                state.insert("Name", emerald::converter::java::NbtValue(std::string(name)));
                return state;
            }());
        }
    }

    if (name == "kelp" || name == "kelp_plant" || name == "seagrass" || name == "tall_seagrass")
        return block(9);  // they are always in water
    if (name == "chest" || name == "copper_chest" || name == "ender_chest" || name == "trapped_chest")
        return block(name == "ender_chest" ? 130 : name == "trapped_chest" ? 146 : 54, facing(properties, true));
    if (name == "barrel" || name.ends_with("shulker_box"))
        return block(54, facing(properties, true));
    if (name == "furnace" || name == "blast_furnace" || name == "smoker")
        return block(property(properties, "lit") == "true" ? 62 : 61, facing(properties, true));
    if (name == "hopper") {
        const int data = property(properties, "facing") == "down" ? 0 : facing(properties, true);
        return block(154, properties ? data : 0);
    }
    if (name == "snow")
        return block(78, std::clamp(std::atoi(property(properties, "layers").c_str()) - 1, 0, 7));
    if (name == "end_portal_frame") {
        const auto value = property(properties, "facing");
        const int data = value == "west" ? 1 : value == "north" ? 2 : value == "east" ? 3 : 0;
        return block(120, data | (property(properties, "eye") == "true" ? 4 : 0));
    }
    if (name == "beetroots")
        return block(141, std::clamp(std::atoi(property(properties, "age").c_str()) * 2, 0, 7));
    if (name == "mossy_cobblestone_wall")
        return block(139, 1);
    if (name == "soul_wall_torch" || name == "copper_wall_torch") {
        const auto value = property(properties, "facing");
        return block(50, value == "west" ? 2 : value == "south" ? 3 : value == "north" ? 4 : 1);
    }
    if (name.starts_with("potted_"))
        return block(140);
    if (auto found = wooden(name, properties))
        return found;
    if (name.ends_with("_stairs"))
        return stairs(stairsOf(name.substr(0, name.size() - 7)), properties);
    if (name == "cut_copper_slab")  // quartz, like the stairs. Two of them are a whole block.
        return property(properties, "type") == "double" ? block(42) : slab(44, 43, 7, properties);
    if (name == "mud_brick_slab" || name == "resin_brick_slab" || name == "cinnabar_brick_slab")
        return slab(44, 43, 4, properties);
    if (name == "blackstone_slab" || name == "tuff_slab")
        return slab(44, 43, 3, properties);
    if (name == "end_stone_brick_slab" || name == "sulfur_slab" || name == "polished_sulfur_slab")
        return slab(44, 43, 1, properties);
    if (name.ends_with("_brick_slab") && !name.starts_with("nether") && !name.starts_with("red_nether") && !name.starts_with("prismarine"))
        return slab(44, 43, 5, properties);

    auto rest = name;
    if (const int data = color(rest); data >= 0) {
        if (rest == "concrete")
            return block(159, data);
        if (rest == "concrete_powder")
            return block(35, data);
        if (rest == "candle")
            return block(50);
        if (rest == "candle_cake")
            return block(92);
    }
    const auto it = plain().find(name);
    return it == plain().end() ? std::nullopt : std::optional(it->second);
}
}  // namespace

std::optional<LegacyBlockState> similarBlock(const std::string& name, const NbtCompound* properties)
{
    return find(name, properties);
}

#ifndef LOOT_H
#define LOOT_H

// Loot of structure chests (namespace loot), Minecraft 1.21 and newer.
//
// The loot tables, enchantments, tags and structure templates come from the
// game's own files of the version: the vanilla data the app finds or
// downloads (vanilladata.h). Nothing of it is part of the repository. The few
// item properties the game keeps in code (stack size, enchantability, maximum
// damage) are a table in lootitems.cpp.
//
// A container gets its items when a player first opens it: the game seeds a
// java.util.Random-like generator (LegacyRandomSource) with the container's
// LootTableSeed, rolls the loot table (LootTable.getRandomItems) and spreads
// the items over random slots (LootTable.fill). World generation draws the
// LootTableSeed from the chunk's decoration RNG while it places the
// structure, see lootstructures.cpp.

#include <QImage>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

struct Generator;   // seedatlas-engine/generator.h

namespace loot
{

struct Enchant
{
    int id = -1;            // GameData::enchantmentId()
    int level = 0;
};

struct Item
{
    int item = -1;          // GameData::itemId()
    int count = 0;
    int damage = 0;         // damage value (set_damage), 0 if undamaged
    bool stored = false;    // the enchantments are stored ones (enchanted book)
    std::vector<Enchant> enchants;
    QString detail;         // potion, instrument, effect, map: as text

    bool empty() const { return item < 0 || count <= 0; }
    // same kind of item: id, damage, enchantments and detail are equal
    bool sameKind(const Item& o) const;
};

enum { CONTAINER_SLOTS = 27 };

class GameData;

// One generated container of a structure.
struct Chest
{
    QString table;          // loot table id
    QString container = QStringLiteral("minecraft:chest");  // block or entity id
    int slotCount = CONTAINER_SLOTS;
    int x = 0, y = 0, z = 0;
    bool yExact = true;     // y follows from the seed (else it depends on the terrain)
    int64_t lootSeed = 0;
    bool exact = true;      // the loot seed follows from the world seed alone
    QString note;           // why it is not exact
    // Where the loot seed comes from: the 64-bit output number @draw of the
    // decoration random of chunk (drawX, drawZ), -1 if that number depends on
    // the values drawn before (searches, lootsearch.cpp).
    int drawX = 0, drawZ = 0, draw = -1;
    std::vector<Item> contents;    // slotCount entries (filled by fillChests)
    QStringList issues;     // loot table parts that were not evaluated exactly
};

// Structures with containers. The values are stored in settings: append only.
enum StructureKind
{
    STRUCT_END_CITY,
    STRUCT_STRONGHOLD,
    STRUCT_DESERT_PYRAMID,
    STRUCT_JUNGLE_TEMPLE,
    STRUCT_IGLOO,
    STRUCT_SHIPWRECK,
    STRUCT_OCEAN_RUIN,
    STRUCT_BURIED_TREASURE,
    STRUCT_RUINED_PORTAL,
    STRUCT_RUINED_PORTAL_NETHER,
    STRUCT_OUTPOST,
    STRUCT_FORTRESS,
    STRUCT_BASTION,
    STRUCT_VILLAGE,
    STRUCT_MINESHAFT,
    STRUCT_MANSION,
    STRUCT_TRIAL_CHAMBERS,
    STRUCT_ANCIENT_CITY,
    STRUCT_ABANDONED_CAMP,      // 26.3+
    STRUCT_KIND_COUNT
};

// The engine's StructureType of a kind (finders.h), -1 for strongholds.
int structureTypeOfKind(int kind);
// The kind of an engine StructureType, -1 if it has no containers.
int kindOfStructureType(int structureType);
// Whether the analysis knows the containers of a kind yet.
bool kindSupported(int kind);
// English name of a kind ("End city")
QString kindName(int kind);

// Loot of one structure.

struct StructureLoot
{
    int kind = STRUCT_END_CITY;
    int x = 0, y = 0, z = 0;    // structure position (start chunk + 8 / stronghold position)
    int index = -1;             // stronghold: index in the ring order, else -1
    bool ship = false;          // End city with a ship
    std::vector<Chest> chests;
    QString error;              // the structure could not be analysed

    // Item totals over all chests: items of the same kind summed, sorted by
    // item id; enchanted and damaged items stay separate.
    std::vector<Item> totals() const;
    bool allExact() const;
};

class GameData
{
public:
    ~GameData();

    // Reads what the loot analysis needs from the game files of the
    // version @mc: a folder, a zip or a jar (also Mojang's server jar, a
    // bundle with the game jar inside). Returns null and a sentence in
    // @error if it cannot be used.
    static std::shared_ptr<const GameData> load(int mc, const QString& path, QString *error);

    // Versions the analysis supports (1.21.1 to newestVersion()), and the
    // range as messages name it ("1.21.1 to 26.4").
    static bool versionSupported(int mc);
    static int newestVersion();
    static QString versionRange();

    int mc() const;
    // item textures and names (only the client jar has them)
    bool hasAssets() const;

    int itemCount() const;
    QString itemId(int item) const;
    int itemIndex(const QString& id) const;     // -1 if unknown
    QString itemName(int item) const;           // English name, or derived from the id
    int maxStackSize(int item) const;
    int maxDamage(int item) const;              // 0 if the item has no durability
    // The item's texture (16x16, first animation frame), null if there is
    // none. Thread safe; textures are read on first use and cached.
    QImage itemIcon(int item) const;

    int enchantmentCount() const;
    QString enchantmentId(int id) const;
    QString enchantmentName(int id) const;      // English name without level
    int enchantmentMaxLevel(int id) const;

    // all items that some chest loot table of the version can produce
    std::vector<int> lootItems() const;
    // the items a loot table can produce (also through nested tables)
    std::vector<int> tableItems(int table) const;

    int tableIndex(const QString& id) const;    // -1 if the version has no such table
    QString tableId(int table) const;
    int tableCount() const;

    // The items of a loot table for a LootTableSeed, exactly as
    // LootTable.getRandomItems() generates them (stacks above the maximum
    // size split). @issues receives the table parts that could not be
    // evaluated exactly (nullable).
    void generate(int table, int64_t seed, std::vector<Item> *items, QStringList *issues) const;
    // The same items in the CONTAINER_SLOTS slots of a chest or barrel, as
    // LootTable.fill() spreads them.
    // @slotCount: the container's size (27 chests and barrels, 9 dispensers, 1
    // decorated pots).
    void fill(int table, int64_t seed, std::vector<Item> *contents, QStringList *issues,
        int slotCount = CONTAINER_SLOTS) const;

    // WorldgenRandom.setFeatureSeed() parameters of a structure: its index
    // among the structures of its generation step and the step's ordinal.
    bool structureFeature(const QString& id, int *index, int *step) const;

    class Private;
    const Private *priv() const { return d.get(); }

private:
    GameData();
    std::unique_ptr<Private> d;
};

// The loot tables the containers of a structure kind can have (those of
// the version).
QStringList kindTables(const GameData& gd, int kind);

// Roman numeral of an enchantment level (1 to 10, else the number)
QString levelText(int level);

// Fills the slots of the chests (GameData::fill()).
void fillChests(const GameData& gd, std::vector<Chest> *chests);

// The chests of the End city that starts in chunk (chunkX, chunkZ), with
// their loot seeds. @surfaceY is the height of the start (only for the
// chest coordinates). Returns false and sets @error on failure.
bool endCityChests(const GameData& gd, uint64_t seed, int chunkX, int chunkZ, int surfaceY,
    std::vector<Chest> *chests, bool *ship, QString *error);

// The containers of one structure of a world (seed, version of @gd, world
// generation flags of the engine: LARGE_BIOMES, AMPLIFIED). @blockX, @blockZ
// is where the engine places it: getStructurePos() for most kinds, the
// stronghold position (StrongholdIter::pos) for strongholds. The contents
// are filled. Returns false and sets out->error if the structure cannot be
// analysed (the kind is not supported, the structure does not generate).
// @terrain: the height of the world surface (WORLD_SURFACE_WG, the first free
// y) of a column, for the structures that follow the terrain (villages,
// pillager outposts); @terrainExact: whether those heights are the game's.
// Without exact heights the layout of a village is an estimate.
using TerrainFn = std::function<int(int x, int z)>;
// Whether the terrain fill leaves a solid block at (x, y, z) (no carvers):
// mineshafts draw their random numbers depending on it.
using SolidFn = std::function<bool(int x, int y, int z)>;
// @g (nullable): a generator already set up for the version and @genFlags
// and seeded for the structure's dimension (saves that work in searches).
// @fill: false leaves the contents empty (searches evaluate the tables).
bool structureLoot(const GameData& gd, uint64_t seed, uint32_t genFlags, int kind,
    int blockX, int blockZ, StructureLoot *out, const TerrainFn& terrain = TerrainFn(),
    bool terrainExact = false, ::Generator *g = nullptr, bool fill = true, const SolidFn& solid = SolidFn());
// The game's structure id a kind always has, empty for kinds whose variant
// depends on the biome (shipwreck, ocean ruin, ruined portal, village, camp).
QString fixedStructureId(int kind);

// The containers of the start of the game's structure @id
// ("minecraft:igloo", "minecraft:ocean_ruin_warm", ...) in chunk (chunkX,
// chunkZ), not filled. No checks whether the structure generates there.
// @startY: the start height where the analysis needs it (End city), else
// ignored. Returns false and sets @error on failure.
bool startChests(const GameData& gd, uint64_t seed, const QString& id, int chunkX, int chunkZ,
    int startY, std::vector<Chest> *chests, QString *error);

// The number of slots of a container block or entity (27 for unknown ids).
int containerSlots(const QString& id);

// The chests of the stronghold that starts in chunk (chunkX, chunkZ).
// Their loot seeds assume that no wall block of a stronghold piece in the
// chest's chunk is air (caves); chests where that matters are not exact.
bool strongholdChests(const GameData& gd, uint64_t seed, int chunkX, int chunkZ,
    std::vector<Chest> *chests, QString *error);

} // namespace loot

#endif // LOOT_H

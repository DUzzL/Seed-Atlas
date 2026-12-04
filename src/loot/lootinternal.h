#ifndef LOOTINTERNAL_H
#define LOOTINTERNAL_H

// Internal to src/loot: the loot tables, enchantments and templates of one
// version in a form the evaluator walks quickly.

#include "loot.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QMutex>

#include <memory>
#include <vector>

namespace dp { class ZipReader; }

namespace loot
{

// A number provider (NumberProvider / ContextIntProvider / ContextFloatProvider).
struct Num
{
    enum Kind { CONST, UNIFORM, BINOMIAL, BAD };
    Kind kind = CONST;
    float value = 0;
    std::shared_ptr<Num> a, b;  // UNIFORM: min, max; BINOMIAL: n, p
    QString bad;                // BAD: type name
};

struct Cond
{
    enum Kind { TRUE_, CHANCE, INVERTED, ALL_OF, ANY_OF, BAD };
    Kind kind = TRUE_;
    Num chance;
    std::vector<Cond> terms;
    QString bad;                // BAD: type name
};

struct Func;
typedef std::vector<Func> Funcs;

struct Func
{
    enum Kind {
        SET_COUNT, LIMIT_COUNT, ENCHANT_WITH_LEVELS, ENCHANT_RANDOMLY, SET_ENCHANTMENTS,
        SET_DAMAGE, SET_STEW_EFFECT, SET_OMINOUS, SET_INSTRUMENT, SET_POTION, EXPLORATION_MAP,
        FILTERED, DISCARD, SEQUENCE, NOOP, BAD
    };
    Kind kind = NOOP;
    std::vector<Cond> conds;
    Num num;                    // count, levels, damage, amplifier
    bool add = false;
    bool hasMin = false, hasMax = false;
    Num limMin, limMax;
    std::vector<int> options;   // enchantments, in the order of the holder set
    bool allOptions = false;    // no options: the whole registry
    bool onlyCompatible = true;
    std::vector<std::pair<int, Num>> setEnchants;
    std::vector<Num> stewDurations;
    QStringList stewEffects;
    int choices = 0;            // SET_INSTRUMENT: size of the holder set
    QString text;               // potion, map destination, instrument tag, BAD type
    // FILTERED
    std::vector<int> filterItems;
    bool filterAnyItem = true;
    bool filterMap = false;     // item_filter needs minecraft:map_id
    bool filterBad = false;
    std::vector<Func> pass, fail;
    std::vector<Func> seq;      // SEQUENCE
};

struct Table;

struct Entry
{
    enum Kind { ITEM, EMPTY, TABLE, TAG, ALTERNATIVES, GROUP, SEQUENCE, BAD };
    Kind kind = EMPTY;
    int weight = 1, quality = 0;
    std::vector<Cond> conds;
    Funcs funcs;
    int item = -1;                      // ITEM
    std::vector<int> items;             // TAG
    bool expand = false;                // TAG, TABLE
    QStringList tableIds;               // TABLE (resolved into 'tables')
    std::vector<const Table*> tables;
    std::shared_ptr<Table> inlineTable;
    std::vector<Entry> children;        // composites
    QString bad;
};

// An item, tag element or table an entry of a pool can pick, with the
// functions on the way (inner to outer)
struct PoolLeaf
{
    enum { MAXCHAIN = 8 };
    const Entry *e;
    int element;                // expanded tag / table element, -1 for all
    int weight;
    int nchain;
    const Funcs *chain[MAXCHAIN];
};

struct Pool
{
    Num rolls, bonus;
    std::vector<Cond> conds;
    Funcs funcs;
    std::vector<Entry> entries;
    // Pools whose entries draw nothing while they are expanded (no
    // conditions): the leaves are the same in every roll, found once
    // (prepareTables()).
    bool fixedLeaves = false;
    std::vector<PoolLeaf> leaves;
    int total = 0;
};

struct Table
{
    QString id;
    std::vector<Pool> pools;
    Funcs funcs;
};

struct EnchantDef
{
    QString id;
    int weight = 1;
    int maxLevel = 1;
    int minBase = 0, minPer = 0, maxBase = 0, maxPer = 0;
    std::vector<char> supported;        // per item
    std::vector<char> primary;          // per item; empty if none (then 'supported')
    std::vector<char> exclusive;        // per enchantment
    int minCost(int level) const { return minBase + minPer * (level - 1); }
    int maxCost(int level) const { return maxBase + maxPer * (level - 1); }
};

// The parts of a structure template that place chests: blocks with block
// entity data, in the game's block order (StructureTemplate.buildInfoList).
struct TemplateBlock
{
    int x, y, z;                // template coordinates
    bool container = false;     // a RandomizableContainer block entity
    bool chestMarker = false;   // data structure block "Chest..."
    QString marker;             // a data structure block: its metadata, else empty
    QString block;              // block id
    QString lootTable;          // a container's LootTable, else empty
};

// Directions as Direction.ordinal(): down, up, north, south, west, east
enum { DIR_DOWN, DIR_UP, DIR_NORTH, DIR_SOUTH, DIR_WEST, DIR_EAST };

// A jigsaw block of a structure template (StructureTemplate.JigsawBlockInfo)
struct JigsawInfo
{
    int x = 0, y = 0, z = 0;
    int front = DIR_NORTH, top = DIR_UP;    // orientation (FrontAndTop)
    bool rollable = false;                  // joint type
    bool hasName = true;                    // false: matches any target (26.x feature elements)
    QString name, target, pool;
    int placementPriority = 0, selectionPriority = 0;
};

struct TemplatePalette
{
    std::vector<JigsawInfo> jigsaws;    // in block order
    std::vector<TemplateBlock> blocks;  // with nbt, sorted by (y, x, z)
    std::vector<TemplateBlock> markers; // the data structure blocks among them, same order
};

struct Template
{
    bool found = false;
    int sx = 0, sy = 0, sz = 0;
    std::vector<TemplatePalette> palettes;   // at least one if found
    // the first palette (most templates have only one)
    const std::vector<TemplateBlock>& blocks() const { return palettes[0].blocks; }
    const std::vector<TemplateBlock>& markers() const { return palettes[0].markers; }
};

struct ItemProps
{
    int stack = 64;
    int enchantable = 0;
    int maxDamage = 0;
};

// Reads files of a folder, zip or jar (also the server bundle).
class Files
{
public:
    Files();
    ~Files();
    bool open(const QString& path, QString *error);
    bool has(const QString& name) const;
    QStringList list(const QString& prefix) const;  // names starting with prefix, sorted
    bool read(const QString& name, QByteArray *data) const;
private:
    QString folder;
    std::unique_ptr<dp::ZipReader> zip;
    QHash<QString, size_t> index;
    mutable QMutex mutex;
};

class GameData::Private
{
public:
    int mc = 0;
    Files files;
    bool assets = false;

    QStringList itemIds;
    QHash<QString, int> itemIndex;
    std::vector<ItemProps> itemProps;
    int bookItem = -1, enchantedBookItem = -1, stewItem = -1;

    std::vector<EnchantDef> enchants;
    QHash<QString, int> enchantIndex;

    std::vector<std::unique_ptr<Table>> tables;
    QHash<QString, int> tableIndex;

    QHash<QString, std::pair<int, int>> structureFeatures;  // id -> (index, step)
    const uint64_t serial;      // unique per instance: key of the per-thread caches
    Private();
    mutable QMutex jsonMutex;
    mutable QHash<QString, QJsonObject> jsonCache;  // dataJson()
    mutable QMutex jigsawMutex;
    mutable std::shared_ptr<void> jigsawCache;  // lootjigsaw.cpp: parsed pools
    mutable QMutex templateMutex;
    mutable QHash<QString, std::shared_ptr<const Template>> templates;

    QHash<QString, QString> lang;
    mutable QMutex iconMutex;
    mutable QHash<int, QImage> icons;

    int intern(const QString& id);              // item index, added if new
    // A structure template of the game files ("end_city/ship" or with
    // namespace), read on first use; null if there is none. Thread safe.
    std::shared_ptr<const Template> templ(const QString& name) const;
    std::shared_ptr<const Template> templShared(const QString& name) const;
    // A JSON file of the game's data ("worldgen/structure/igloo" with or
    // without namespace), empty if there is none.
    QJsonObject dataJson(const QString& path) const;
    QJsonObject dataJsonShared(const QString& path) const;
    QImage loadIcon(int item) const;
};

// lootgen.cpp: finds the pools with fixed leaves, once the tables are
// loaded and resolved
void prepareTables(GameData::Private *d);

// lootitems.cpp: the item properties the game keeps in code
ItemProps codeItemProps(const QString& id);

// A Minecraft id with namespace ("diamond" -> "minecraft:diamond").
QString normalizeId(const QString& id);

// lootnbt.cpp
bool readTemplate(const QByteArray& gz, Template *t, QString *error);

} // namespace loot

#endif // LOOTINTERNAL_H

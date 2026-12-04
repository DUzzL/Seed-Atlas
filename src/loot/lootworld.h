#ifndef LOOTWORLD_H
#define LOOTWORLD_H

// Internal helpers of the structure analysis (lootstructures.cpp,
// lootjigsaw.cpp): the random sources of world generation, boxes and the
// placement of structure templates.

#include "lootinternal.h"

#include "rng.h"

#include <QJsonArray>
#include <QJsonObject>

#include <atomic>
#include <climits>
#include <mutex>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace loot
{
namespace detail
{

// WorldgenRandom.setDecorationSeed + setFeatureSeed
inline uint64_t decorationSeed(uint64_t seed, int chunkX, int chunkZ, int index, int step)
{
    Xoroshiro xr;
    xSetSeed(&xr, seed);
    uint64_t a = xNextLongJ(&xr) | 1;
    uint64_t b = xNextLongJ(&xr) | 1;
    uint64_t x = (uint64_t)(int64_t) chunkX * 16, z = (uint64_t)(int64_t) chunkZ * 16;
    return ((x * a + z * b) ^ seed) + (uint64_t) index + 10000ull * (uint64_t) step;
}

// The decoration RNG of a chunk: WorldgenRandom over Xoroshiro128++, whose
// java.util.Random-style draws take the high bits of 64-bit outputs.
// It counts its 64-bit outputs: a search over seeds that share a layout
// (lootsearch.cpp) computes a loot seed from its chunk and that count. The
// count is fixed as long as no nextInt() with a bound other than a power of
// two came before (that one can draw again).
struct DecoRng
{
    Xoroshiro xr;
    int cx = 0, cz = 0;     // the chunk (Decoration::at)
    int count = 0;          // 64-bit outputs drawn so far
    bool fixed = true;      // count does not depend on the values drawn
    DecoRng(uint64_t seed) { xSetSeed(&xr, seed); }
    int next(int bits) { count++; return (int)(xNextLong(&xr) >> (64 - bits)); }
    int64_t nextLong() { count += 2; return (int64_t) xNextLongJ(&xr); }
    int nextInt(int n)
    {
        if (n > 0 && (n & (n - 1)) == 0)
            count++;    // one output
        else
            fixed = false;
        return xNextIntJ(&xr, (uint32_t) n);
    }
    float nextFloat() { return next(24) * 5.9604645E-8F; }
    bool nextBoolean() { return next(1) != 0; }
    double nextDouble()
    {
        int64_t hi = next(26), lo = next(27);
        return (double)((hi << 27) + lo) * 1.1102230246251565E-16;
    }
};

// A container's LootTableSeed: the next long of its chunk's random, and
// where in that random it is.
inline void drawLootSeed(DecoRng& r, Chest *c)
{
    c->drawX = r.cx;
    c->drawZ = r.cz;
    c->draw = r.fixed ? r.count : -1;
    c->lootSeed = r.nextLong();
}

// java.util.Random over a LegacyRandomSource seed (structure generation)
struct LegacyRng
{
    uint64_t s;
    explicit LegacyRng(uint64_t seed) { setSeed(&s, seed); }
    int nextInt(int n) { return ::nextInt(&s, n); }
    int64_t nextLong() { return (int64_t) ::nextLong(&s); }
    float nextFloat() { return ::nextFloat(&s); }
    double nextDouble() { return ::nextDouble(&s); }
    bool nextBoolean() { return ::next(&s, 1) != 0; }
};

// WorldgenRandom.setLargeFeatureSeed (the random of Structure.GenerationContext)
inline LegacyRng largeFeatureRng(uint64_t seed, int chunkX, int chunkZ)
{
    LegacyRng r(seed);
    int64_t a = r.nextLong(), b = r.nextLong();
    LegacyRng out(((uint64_t)(int64_t) chunkX * (uint64_t) a) ^ ((uint64_t)(int64_t) chunkZ * (uint64_t) b) ^ seed);
    return out;
}

// Mth.getSeed: the seed of StructurePlaceSettings.getRandom(pos)
inline int64_t positionSeed(int x, int y, int z)
{
    int64_t l = (int64_t)(int32_t)((uint32_t) x * 3129871u) ^ ((int64_t) z * 116129781LL) ^ (int64_t) y;
    l = (int64_t)((uint64_t) l * (uint64_t) l * 42317861ull + (uint64_t) l * 11ull);
    return l >> 16;
}

struct Box
{
    int x0, y0, z0, x1, y1, z1;
    bool inChunk(int cx, int cz) const
    {
        return x1 >= cx * 16 && x0 <= cx * 16 + 15 && z1 >= cz * 16 && z0 <= cz * 16 + 15;
    }
};

inline int floorDiv16(int v) { return v >> 4; }

// every chunk a box touches, sorted
inline std::vector<std::pair<int, int>> chunksOf(const std::vector<Box>& boxes)
{
    std::vector<std::pair<int, int>> out;
    for (const Box& b : boxes)
        for (int cx = floorDiv16(b.x0); cx <= floorDiv16(b.x1); cx++)
            for (int cz = floorDiv16(b.z0); cz <= floorDiv16(b.z1); cz++)
                out.push_back(std::make_pair(cx, cz));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// StructurePiece.getWorldX/getWorldZ of a piece with an orientation
// (0 north, 1 east, 2 south, 3 west: Plane.HORIZONTAL) and its box.
inline void pieceWorld(int orientation, const Box& b, int x, int z, int *wx, int *wz)
{
    switch (orientation)
    {
    case 0: *wx = b.x0 + x; *wz = b.z1 - z; break;
    case 2: *wx = b.x0 + x; *wz = b.z0 + z; break;
    case 3: *wx = b.x1 - z; *wz = b.z0 + x; break;
    default: *wx = b.x0 + z; *wz = b.z0 + x; break;
    }
}

// Rotation (Rotation.ordinal()): 0 none, 1 clockwise 90, 2 180, 3 counterclockwise 90.
// Mirror: 0 none, 1 LEFT_RIGHT (z = -z), 2 FRONT_BACK (x = -x).
// StructureTemplate.transform
inline void transform(int x, int z, int mirror, int rot, int px, int pz, int *ox, int *oz)
{
    if (mirror == 1)
        z = -z;
    else if (mirror == 2)
        x = -x;
    switch (rot)
    {
    case 3: *ox = px - pz + z; *oz = px + pz - x; break;
    case 1: *ox = px + pz - z; *oz = pz - px + x; break;
    case 2: *ox = px + px - x; *oz = pz + pz - z; break;
    default: *ox = x; *oz = z; break;
    }
}

// A structure template placed by a piece: StructurePlaceSettings + position
struct Placed
{
    std::shared_ptr<const Template> t;
    int x = 0, y = 0, z = 0;        // template position
    int rot = 0, mirror = 0;
    int pivotX = 0, pivotZ = 0;

    void world(int tx, int tz, int *wx, int *wz) const
    {
        int rx, rz;
        transform(tx, tz, mirror, rot, pivotX, pivotZ, &rx, &rz);
        *wx = x + rx;
        *wz = z + rz;
    }
    Box box() const
    {
        int ax, az, bx, bz;
        world(0, 0, &ax, &az);
        world(t->sx - 1, t->sz - 1, &bx, &bz);
        return Box{std::min(ax, bx), y, std::min(az, bz), std::max(ax, bx), y + t->sy - 1, std::max(az, bz)};
    }
    // StructurePlaceSettings.getRandomPalette without a fixed random
    const TemplatePalette& palette() const
    {
        if (t->palettes.size() == 1)
            return t->palettes[0];
        LegacyRng r((uint64_t) positionSeed(x, y, z));
        return t->palettes[(size_t) r.nextInt((int) t->palettes.size())];
    }
};

using MarkerFn = std::function<void(const TemplateBlock& b, int wx, int wy, int wz)>;
using KeepFn = std::function<bool(const TemplateBlock& b, int wx, int wy, int wz)>;

// TemplateStructurePiece.postProcess in chunk (cx, cz): StructureTemplate.placeInWorld
// draws a LootTableSeed for every container block it places (the ones
// with a LootTable become chests), then the data markers in the chunk are
// handled in block order. @keep: what the processors leave of a block.
inline void placeTemplate(const Placed& p, int cx, int cz, DecoRng& r, std::vector<Chest> *chests,
    const MarkerFn& marker, const KeepFn& keep = KeepFn())
{
    const TemplatePalette& pal = p.palette();
    for (const TemplateBlock& b : pal.blocks)
    {
        if (!b.container)
            continue;
        int wx, wz;
        p.world(b.x, b.z, &wx, &wz);
        if (floorDiv16(wx) != cx || floorDiv16(wz) != cz)
            continue;
        if (keep && !keep(b, wx, p.y + b.y, wz))
            continue;
        Chest c;
        drawLootSeed(r, &c);
        if (b.lootTable.isEmpty())
            continue;
        c.table = b.lootTable;
        c.x = wx;
        c.y = p.y + b.y;
        c.z = wz;
        chests->push_back(c);
    }
    if (!marker)
        return;
    for (const TemplateBlock& b : pal.markers)
    {
        int wx, wz;
        p.world(b.x, b.z, &wx, &wz);
        if (floorDiv16(wx) == cx && floorDiv16(wz) == cz)
            marker(b, wx, p.y + b.y, wz);
    }
}

inline void sortChests(std::vector<Chest> *chests)
{
    std::stable_sort(chests->begin(), chests->end(), [](const Chest& a, const Chest& b) {
        return a.y != b.y ? a.y < b.y : a.x != b.x ? a.x < b.x : a.z < b.z;
    });
}

// The decoration of a structure, chunk by chunk.
struct Decoration
{
    uint64_t seed = 0;
    int index = 0, step = 0;
    QString error;

    bool init(const GameData& gd, uint64_t worldSeed, const char *structure)
    {
        seed = worldSeed;
        if (!gd.structureFeature(QString::fromLatin1(structure), &index, &step))
        {
            error = QStringLiteral("The game files have no structure %1.").arg(QString::fromLatin1(structure));
            return false;
        }
        return true;
    }
    DecoRng at(int cx, int cz) const
    {
        DecoRng r(decorationSeed(seed, cx, cz, index, step));
        r.cx = cx;
        r.cz = cz;
        return r;
    }
};


// Whether an id ("minecraft:beach") is in a holder set of the game's data:
// an id, a tag ("#minecraft:is_ocean") or a list of them. @registry: the
// tag folder ("worldgen/biome", "block").
inline bool inHolderSet(const GameData& gd, const QJsonValue& v, const QString& id, const QString& registry,
    int depth = 0)
{
    if (depth > 16)
        return false;
    if (v.isArray())
    {
        for (const QJsonValue& e : v.toArray())
            if (inHolderSet(gd, e, id, registry, depth + 1))
                return true;
        return false;
    }
    if (v.isObject())   // a tag entry {"id": ..., "required": ...}
        return inHolderSet(gd, v.toObject().value(QLatin1String("id")), id, registry, depth + 1);
    const QString s = v.toString();
    if (!s.startsWith(QLatin1Char('#')))
        return normalizeId(s) == id;
    const QString tag = normalizeId(s.mid(1));
    const int colon = tag.indexOf(QLatin1Char(':'));
    const QJsonObject o = gd.priv()->dataJson(tag.left(colon + 1) + QStringLiteral("tags/") + registry +
        QLatin1Char('/') + tag.mid(colon + 1));
    return inHolderSet(gd, o.value(QLatin1String("values")), id, registry, depth + 1);
}

//------------------------------------------------------------------------------
// Jigsaw structures (lootjigsaw.cpp)

// A pool element (StructurePoolElement) with what the analysis needs
struct PoolElement
{
    enum Kind { SINGLE, LIST, FEATURE, EMPTY };
    Kind kind = EMPTY;
    bool legacy = false;            // legacy_single_pool_element
    bool rigid = true;              // projection
    QString location;               // SINGLE: template id
    std::shared_ptr<const Template> t;
    std::vector<std::shared_ptr<const PoolElement>> list;   // LIST
    QString feature;                // FEATURE
    // the block_rot processors of the element's processor list
    struct Rot { float integrity; QJsonValue rottable; bool all; };
    std::vector<Rot> rots;
};

struct Pool
{
    std::vector<std::shared_ptr<const PoolElement>> templates;  // weight times each
    QString fallback;
    // filled by lootjigsaw.cpp on first use, thread safe
    mutable std::atomic<int> maxSize{INT_MIN};
    mutable std::shared_ptr<const Pool> fallbackPtr;
    mutable std::once_flag fallbackOnce;
};

// A piece of a jigsaw structure (PoolElementStructurePiece)
struct JigsawPiece
{
    std::shared_ptr<const PoolElement> elem;
    int x = 0, y = 0, z = 0;        // position
    int rot = 0;
    Box box;
};

// WORLD_SURFACE_WG first free height of a column (ChunkGenerator.getFirstFreeHeight)
using HeightFn = TerrainFn;

// The pieces of the jigsaw structure @id started in chunk (cx, cz), as
// JigsawStructure / JigsawPlacement build them. @heights: the terrain, for
// pieces that follow it; *terrainUsed is set if the layout depended on it.
// @start (nullable) receives the position the game checks the biome at
// (Structure.GenerationStub); @startOnly stops after the start piece.
bool jigsawPieces(const GameData& gd, const QString& id, uint64_t seed, int cx, int cz, const HeightFn& heights,
    std::vector<JigsawPiece> *pieces, bool *terrainUsed, QString *error, int *start = nullptr,
    bool startOnly = false);

// Their containers, decorated chunk by chunk. Containers after a feature
// element in the same chunk are estimates.
void jigsawChests(const GameData& gd, const Decoration& deco, const std::vector<JigsawPiece>& pieces,
    std::vector<Chest> *chests);

// Mineshafts (lootmineshaft.cpp): estimates
// @heights: the surface (mesa mineshafts start at it), @solid: the terrain
// fill; without them solid stone everywhere is assumed.
bool mineshaftChests(const GameData& gd, const Decoration& deco, int cx, int cz, bool mesa, const TerrainFn& heights,
    const SolidFn& solid, std::vector<Chest> *chests, QString *error);

// Woodland mansions (lootmansion.cpp)
bool mansionChests(const GameData& gd, const Decoration& deco, int cx, int cz, std::vector<Chest> *chests,
    QString *error);

} // namespace detail

// startChests with the terrain for the structures that follow it
bool startChestsWith(const GameData& gd, uint64_t seed, const QString& id, int chunkX, int chunkZ,
    int startY, const detail::HeightFn& heights, std::vector<Chest> *chests, QString *error,
    const SolidFn& solid = SolidFn());

} // namespace loot

#endif // LOOTWORLD_H

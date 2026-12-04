// Chests of structures and the LootTableSeed world generation gives them.
//
// During the decoration of a chunk the game seeds a WorldgenRandom
// (Xoroshiro128++) per structure: setDecorationSeed(worldSeed, chunk origin)
// + structure index + 10000 * generation step (setFeatureSeed). Every piece of
// the structure that intersects the chunk is placed in piece order, and a
// chest's LootTableSeed is the nextLong() (two 32-bit draws) at that point.

#include "lootinternal.h"
#include "lootworld.h"

#include "finders.h"
#include "generator.h"
#include "rng.h"
#include "strongholds.h"
#include "../../seedatlas-engine/util.h"

#include <QJsonArray>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>

namespace loot
{

std::vector<Item> StructureLoot::totals() const
{
    std::vector<Item> out;
    for (const Chest& c : chests)
    {
        for (const Item& it : c.contents)
        {
            if (it.empty())
                continue;
            bool merged = false;
            for (Item& o : out)
            {
                if (o.sameKind(it))
                {
                    o.count += it.count;
                    merged = true;
                    break;
                }
            }
            if (!merged)
                out.push_back(it);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.item < b.item; });
    return out;
}

int structureTypeOfKind(int kind)
{
    switch (kind)
    {
    case STRUCT_END_CITY: return End_City;
    case STRUCT_STRONGHOLD: return -1;
    case STRUCT_DESERT_PYRAMID: return Desert_Pyramid;
    case STRUCT_JUNGLE_TEMPLE: return Jungle_Temple;
    case STRUCT_IGLOO: return Igloo;
    case STRUCT_SHIPWRECK: return Shipwreck;
    case STRUCT_OCEAN_RUIN: return Ocean_Ruin;
    case STRUCT_BURIED_TREASURE: return Treasure;
    case STRUCT_RUINED_PORTAL: return Ruined_Portal;
    case STRUCT_RUINED_PORTAL_NETHER: return Ruined_Portal_N;
    case STRUCT_OUTPOST: return Outpost;
    case STRUCT_FORTRESS: return Fortress;
    case STRUCT_BASTION: return Bastion;
    case STRUCT_VILLAGE: return Village;
    case STRUCT_MINESHAFT: return Mineshaft;
    case STRUCT_MANSION: return Mansion;
    case STRUCT_TRIAL_CHAMBERS: return Trial_Chambers;
    case STRUCT_ANCIENT_CITY: return Ancient_City;
    case STRUCT_ABANDONED_CAMP: return Abandoned_Camp;
    }
    return -1;
}

int kindOfStructureType(int structureType)
{
    for (int k = 0; k < STRUCT_KIND_COUNT; k++)
        if (k != STRUCT_STRONGHOLD && structureTypeOfKind(k) == structureType)
            return k;
    return -1;
}

bool kindSupported(int kind)
{
    switch (kind)
    {
    case STRUCT_END_CITY:
    case STRUCT_STRONGHOLD:
    case STRUCT_IGLOO:
    case STRUCT_BURIED_TREASURE:
    case STRUCT_DESERT_PYRAMID:
    case STRUCT_JUNGLE_TEMPLE:
    case STRUCT_SHIPWRECK:
    case STRUCT_OCEAN_RUIN:
    case STRUCT_RUINED_PORTAL:
    case STRUCT_RUINED_PORTAL_NETHER:
    case STRUCT_FORTRESS:
    case STRUCT_BASTION:
    case STRUCT_ANCIENT_CITY:
    case STRUCT_TRIAL_CHAMBERS:
    case STRUCT_OUTPOST:
    case STRUCT_VILLAGE:
    case STRUCT_ABANDONED_CAMP:
    case STRUCT_MANSION:
    case STRUCT_MINESHAFT:
        return true;
    }
    return false;
}

QString kindName(int kind)
{
    static const char *const names[STRUCT_KIND_COUNT] = {
        "End city", "Stronghold", "Desert pyramid", "Jungle temple", "Igloo", "Shipwreck",
        "Ocean ruin", "Buried treasure", "Ruined portal", "Ruined portal (Nether)", "Pillager outpost",
        "Nether fortress", "Bastion remnant", "Village", "Mineshaft", "Woodland mansion",
        "Trial chambers", "Ancient city", "Abandoned camp",
    };
    return kind >= 0 && kind < STRUCT_KIND_COUNT ? QString::fromLatin1(names[kind]) : QString();
}

bool StructureLoot::allExact() const
{
    for (const Chest& c : chests)
        if (!c.exact || !c.issues.isEmpty())
            return false;
    return true;
}

void fillChests(const GameData& gd, std::vector<Chest> *chests)
{
    for (Chest& c : *chests)
    {
        c.issues.clear();
        int t = gd.tableIndex(c.table);
        if (t < 0)
        {
            c.contents.assign((size_t) std::max(1, c.slotCount), Item());
            c.issues.append(QStringLiteral("the game version has no loot table %1").arg(c.table));
            continue;
        }
        gd.fill(t, c.lootSeed, &c.contents, &c.issues, c.slotCount);
    }
}

using namespace detail;


bool endCityChests(const GameData& gd, uint64_t seed, int chunkX, int chunkZ, int surfaceY,
    std::vector<Chest> *chests, bool *ship, QString *error)
{
    chests->clear();
    Decoration deco;
    if (!deco.init(gd, seed, "minecraft:end_city"))
    {
        *error = deco.error;
        return false;
    }
    thread_local std::unique_ptr<Piece[]> pieces(new Piece[END_CITY_PIECES_MAX]);
    int n = getEndCityPieces(pieces.get(), seed, chunkX, chunkZ);
    if (ship)
    {
        *ship = false;
        for (int i = 0; i < n; i++)
            *ship |= pieces[i].type == END_SHIP;
    }
    const GameData::Private *d = gd.priv();
    // the templates by piece type, per thread
    thread_local uint64_t templSerial = 0;
    // one template per piece type (BASE_FLOOR to TOWER_TOP of finders.h;
    // END_CITY_PIECES_MAX there is the most pieces of a city, not a type)
    constexpr int kPieceTypes = TOWER_TOP + 1;
    thread_local std::shared_ptr<const Template> byType[kPieceTypes];
    if (templSerial != d->serial)
    {
        for (auto& t : byType)
            t.reset();
        templSerial = d->serial;
    }
    thread_local std::vector<Placed> placed;
    thread_local std::vector<Box> boxes;
    placed.assign((size_t) n, Placed());
    boxes.assign((size_t) n, Box());
    for (int i = 0; i < n; i++)
    {
        const Piece& p = pieces[i];
        Placed& pl = placed[(size_t) i];
        const auto load = [&]() {
            return d->templ(QStringLiteral("end_city/") + QString::fromLatin1(p.name));
        };
        if (p.type >= 0 && p.type < kPieceTypes)
        {
            std::shared_ptr<const Template>& cached = byType[p.type];
            if (!cached)
                cached = load();
            pl.t = cached;
        }
        else    // (no type of the engine: not cached)
            pl.t = load();
        if (!pl.t)
        {
            *error = QStringLiteral("The game files have no End city template %1.").arg(QString::fromLatin1(p.name));
            return false;
        }
        pl.x = p.pos.x;
        pl.y = surfaceY + p.pos.y;
        pl.z = p.pos.z;
        pl.rot = p.rot;
        boxes[(size_t) i] = Box{p.bb0.x, p.bb0.y, p.bb0.z, p.bb1.x, p.bb1.y, p.bb1.z};
    }
    const QString table = QStringLiteral("minecraft:chests/end_city_treasure");
    for (const auto& ch : chunksOf(boxes))
    {
        const int cx = ch.first, cz = ch.second;
        DecoRng r = deco.at(cx, cz);
        for (int i = 0; i < n; i++)
        {
            if (!boxes[(size_t) i].inChunk(cx, cz))
                continue;
            // "Chest" markers set the chest below them
            placeTemplate(placed[(size_t) i], cx, cz, r, chests, [&](const TemplateBlock& b, int wx, int wy, int wz) {
                if (!b.chestMarker)
                    return;
                Chest c;
                c.table = table;
                c.x = wx;
                c.y = wy - 1;
                c.z = wz;
                drawLootSeed(r, &c);
                chests->push_back(c);
            });
        }
    }
    sortChests(chests);
    return true;
}

bool strongholdChests(const GameData& gd, uint64_t seed, int chunkX, int chunkZ,
    std::vector<Chest> *chests, QString *error)
{
    chests->clear();
    std::unique_ptr<Stronghold> sh(new Stronghold);
    if (!getStrongholdLayout(sh.get(), gd.mc(), seed, chunkX, chunkZ))
    {
        *error = QStringLiteral("The stronghold layout could not be generated.");
        return false;
    }
    std::vector<StrongholdChest> list(256);
    int n = getStrongholdChests(sh.get(), list.data(), (int) list.size());
    static const char *const tables[] = {
        "minecraft:chests/stronghold_corridor",
        "minecraft:chests/stronghold_crossing",
        "minecraft:chests/stronghold_library",
    };
    for (int i = 0; i < n; i++)
    {
        const StrongholdChest& s = list[(size_t) i];
        Chest c;
        c.table = QString::fromLatin1(tables[s.table]);
        c.x = s.pos.x;
        c.y = s.pos.y;
        c.z = s.pos.z;
        c.lootSeed = getStrongholdChestLootSeed(gd.mc(), seed, &s);
        c.exact = s.wallCells == 0 && !s.afterPortal;
        if (s.afterPortal)
            c.note = QStringLiteral("The portal room comes first in this chunk; its spawner is not modelled.");
        else if (s.wallCells > 0)
            c.note = QStringLiteral("Assumes that caves left none of the %1 wall blocks in this chunk as air.")
                .arg(s.wallCells);
        chests->push_back(c);
    }
    return true;
}

} // namespace loot

namespace loot
{

int containerSlots(const QString& id)
{
    if (id == QLatin1String("minecraft:dispenser") || id == QLatin1String("minecraft:dropper") ||
        id == QLatin1String("minecraft:crafter"))
        return 9;
    if (id == QLatin1String("minecraft:hopper") || id == QLatin1String("minecraft:hopper_minecart"))
        return 5;
    if (id == QLatin1String("minecraft:decorated_pot"))
        return 1;
    return CONTAINER_SLOTS;
}

namespace
{

// The pieces of the structures that only need their own generation random.

// BuriedTreasurePiece: one chest at (9, ?, 9) of the start chunk, the
// first draw of the chunk; its height is found in the terrain.
void buriedTreasure(const Decoration& deco, int cx, int cz, std::vector<Chest> *chests)
{
    DecoRng r = deco.at(cx, cz);
    Chest c;
    c.table = QStringLiteral("minecraft:chests/buried_treasure");
    c.x = cx * 16 + 9;
    c.z = cz * 16 + 9;
    c.y = 60;
    c.yExact = false;
    drawLootSeed(r, &c);
    chests->push_back(c);
}

// IglooPieces: the laboratory (with the chest) and the ladder pieces below
// the igloo in half of the cases, then the igloo.
bool igloo(const GameData& gd, const Decoration& deco, int cx, int cz, std::vector<Chest> *chests, QString *error)
{
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    const int rot = r.nextInt(4);
    const int x0 = cx * 16, z0 = cz * 16;
    struct P { const char *name; int ox, oy, oz, px, pz; };
    std::vector<Placed> pieces;
    auto add = [&](const char *name, int ox, int oy, int oz, int px, int pz) {
        Placed p;
        p.t = gd.priv()->templ(QStringLiteral("igloo/") + QLatin1String(name));
        p.x = x0 + ox;
        p.y = 90 + oy;
        p.z = z0 + oz;
        p.rot = rot;
        p.pivotX = px;
        p.pivotZ = pz;
        pieces.push_back(p);
        return bool(p.t);
    };
    bool ok = true;
    if (r.nextDouble() < 0.5)
    {
        const int depth = r.nextInt(8) + 4;
        ok &= add("bottom", 0, -3 - depth * 3, -2, 3, 7);
        for (int i = 0; i < depth - 1; i++)
            ok &= add("middle", 2, -3 - i * 3, 4, 1, 1);
    }
    ok &= add("top", 0, 0, 0, 3, 5);
    if (!ok)
    {
        *error = QStringLiteral("The game files have no igloo templates.");
        return false;
    }
    std::vector<Box> boxes;
    for (const Placed& p : pieces)
        boxes.push_back(p.box());
    for (const auto& ch : chunksOf(boxes))
    {
        DecoRng dr = deco.at(ch.first, ch.second);
        for (size_t i = 0; i < pieces.size(); i++)
        {
            if (!boxes[i].inChunk(ch.first, ch.second))
                continue;
            placeTemplate(pieces[i], ch.first, ch.second, dr, chests, [&](const TemplateBlock& b, int wx, int wy, int wz) {
                if (b.marker != QLatin1String("chest"))
                    return;
                Chest c;
                c.table = QStringLiteral("minecraft:chests/igloo_chest");
                c.x = wx;
                c.y = wy - 1;
                c.z = wz;
                drawLootSeed(dr, &c);
                chests->push_back(c);
            });
        }
    }
    // the igloo sits on the terrain: heights are relative to y 90
    for (Chest& c : *chests)
        c.yExact = false;
    return true;
}

// StructurePiece.makeBoundingBox at y 64
Box pieceBox(int x, int z, int orientation, int width, int height, int depth)
{
    if (orientation == 0 || orientation == 2)
        return Box{x, 64, z, x + width - 1, 64 + height - 1, z + depth - 1};
    return Box{x, 64, z, x + depth - 1, 64 + height - 1, z + width - 1};
}

// DesertPyramidPiece: 21 x 21, in every chunk it touches first a draw for
// its height (nextInt(3)); the four chests around the center are all in the
// start chunk, placed north, east, south, west.
void desertPyramid(const Decoration& deco, int cx, int cz, std::vector<Chest> *chests)
{
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    const int o = r.nextInt(4);
    const Box b = pieceBox(cx * 16, cz * 16, o, 21, 15, 21);
    DecoRng dr = deco.at(cx, cz);
    dr.nextInt(3);
    static const int offsets[4][2] = {{10, 8}, {12, 10}, {10, 12}, {8, 10}};
    for (const auto& off : offsets)
    {
        Chest c;
        c.table = QStringLiteral("minecraft:chests/desert_pyramid");
        pieceWorld(o, b, off[0], off[1], &c.x, &c.z);
        c.y = 64 - 11;
        c.yExact = false;
        drawLootSeed(dr, &c);
        chests->push_back(c);
    }
}

// JungleTemplePiece: 12 x 15, always inside the start chunk. Its moss stone
// selector draws a float for every block of its boxes, wherever they are.
void jungleTemple(const Decoration& deco, int cx, int cz, std::vector<Chest> *chests)
{
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    const int o = r.nextInt(4);
    const Box b = pieceBox(cx * 16, cz * 16, o, 12, 10, 15);
    DecoRng dr = deco.at(cx, cz);
    struct C { int skip, x, y, z; bool dispenser; };
    // the draws before each container, counted from JungleTemplePiece.postProcess
    static const C list[] = {
        {1511, 3, -2, 1, true}, {0, 9, -2, 3, true}, {0, 8, -3, 3, false}, {11, 9, -3, 10, false},
    };
    for (const C& e : list)
    {
        for (int i = 0; i < e.skip; i++)
            dr.nextFloat();
        Chest c;
        c.table = e.dispenser ? QStringLiteral("minecraft:chests/jungle_temple_dispenser")
                              : QStringLiteral("minecraft:chests/jungle_temple");
        c.container = e.dispenser ? QStringLiteral("minecraft:dispenser") : QStringLiteral("minecraft:chest");
        pieceWorld(o, b, e.x, e.z, &c.x, &c.z);
        c.y = 64 + e.y;
        c.yExact = false;
        drawLootSeed(dr, &c);
        chests->push_back(c);
    }
}

// ShipwreckPieces: one template, rotated around (4, 0, 15). A beached
// ship draws its height (nextInt(3)) in the first chunk the game decorates,
// unless the template is too big for a world generation region.
bool shipwreck(const GameData& gd, const Decoration& deco, int cx, int cz, bool beached,
    std::vector<Chest> *chests, QString *error)
{
    static const char *const beachedNames[] = {
        "with_mast", "sideways_full", "sideways_fronthalf", "sideways_backhalf", "rightsideup_full",
        "rightsideup_fronthalf", "rightsideup_backhalf", "with_mast_degraded", "rightsideup_full_degraded",
        "rightsideup_fronthalf_degraded", "rightsideup_backhalf_degraded",
    };
    static const char *const oceanNames[] = {
        "with_mast", "upsidedown_full", "upsidedown_fronthalf", "upsidedown_backhalf", "sideways_full",
        "sideways_fronthalf", "sideways_backhalf", "rightsideup_full", "rightsideup_fronthalf",
        "rightsideup_backhalf", "with_mast_degraded", "upsidedown_full_degraded",
        "upsidedown_fronthalf_degraded", "upsidedown_backhalf_degraded", "sideways_full_degraded",
        "sideways_fronthalf_degraded", "sideways_backhalf_degraded", "rightsideup_full_degraded",
        "rightsideup_fronthalf_degraded", "rightsideup_backhalf_degraded",
    };
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    Placed p;
    p.rot = r.nextInt(4);
    const char *name = beached ? beachedNames[r.nextInt(11)] : oceanNames[r.nextInt(20)];
    p.t = gd.priv()->templ(QStringLiteral("shipwreck/") + QLatin1String(name));
    if (!p.t)
    {
        *error = QStringLiteral("The game files have no shipwreck template %1.").arg(QLatin1String(name));
        return false;
    }
    p.x = cx * 16;
    p.y = 90;
    p.z = cz * 16;
    p.pivotX = 4;
    p.pivotZ = 15;
    const bool heightDraw = beached && !(p.t->sx > 32 || p.t->sy > 32);
    const bool oldVersion = gd.mc() < MC_26_1;
    const Box box = p.box();
    const auto chunks = chunksOf({box});
    for (const auto& ch : chunks)
    {
        DecoRng dr = deco.at(ch.first, ch.second);
        // Up to 1.21.11 every chunk draws. Since 26.1 the piece remembers its
        // height (height_adjusted) and only the chunk the game generates
        // first draws: across several chunks that order is unknown, it is
        // assumed to be another one than the chest's.
        if (heightDraw && (oldVersion || chunks.size() == 1))
            dr.nextInt(3);
        const size_t first = chests->size();
        placeTemplate(p, ch.first, ch.second, dr, chests, [&](const TemplateBlock& b, int wx, int wy, int wz) {
            QString table;
            if (b.marker == QLatin1String("map_chest"))
                table = QStringLiteral("minecraft:chests/shipwreck_map");
            else if (b.marker == QLatin1String("treasure_chest"))
                table = QStringLiteral("minecraft:chests/shipwreck_treasure");
            else if (b.marker == QLatin1String("supply_chest"))
                table = QStringLiteral("minecraft:chests/shipwreck_supply");
            else
                return;
            Chest c;
            c.table = table;
            c.x = wx;
            c.y = wy - 1;
            c.z = wz;
            drawLootSeed(dr, &c);
            chests->push_back(c);
        });
        if (heightDraw && !oldVersion && chunks.size() > 1)
        {
            for (size_t i = first; i < chests->size(); i++)
            {
                (*chests)[i].exact = false;
                (*chests)[i].note = QStringLiteral("The ship lies on the beach across several chunks; the "
                    "game draws its height in whichever of them it generates first (assumed: another one).");
            }
        }
    }
    for (Chest& c : *chests)
        c.yExact = false;
    return true;
}

// Mth.nextInt
inline int mthNextInt(LegacyRng& r, int a, int b)
{
    return a >= b ? a : a + r.nextInt(b - a + 1);
}

// OceanRuinPieces: a ruin (cold: brick, cracked and mossy templates on top
// of each other), large ones with a cluster of small ruins around. Chests
// come from "chest" markers; BlockRotProcessor (integrity) draws from the
// position's own random, not from the chunk's.
bool oceanRuin(const GameData& gd, const Decoration& deco, int cx, int cz, bool warm,
    std::vector<Chest> *chests, QString *error)
{
    const QJsonObject cfg = gd.priv()->dataJson(warm ? QStringLiteral("worldgen/structure/ocean_ruin_warm")
                                                     : QStringLiteral("worldgen/structure/ocean_ruin_cold"));
    const float largeProbability = (float) cfg.value(QLatin1String("large_probability")).toDouble(0.3);
    const float clusterProbability = (float) cfg.value(QLatin1String("cluster_probability")).toDouble(0.9);
    struct Ruin { Placed p; float integrity; bool large; };
    std::vector<Ruin> pieces;
    bool ok = true;
    auto add = [&](int x, int z, int rot, LegacyRng& r, bool large, float integrity) {
        auto one = [&](const QString& name, float integ) {
            Ruin ru;
            ru.p.t = gd.priv()->templ(QStringLiteral("underwater_ruin/") + name);
            ok &= bool(ru.p.t);
            ru.p.x = x;
            ru.p.y = 90;
            ru.p.z = z;
            ru.p.rot = rot;
            ru.integrity = integ;
            ru.large = large;
            pieces.push_back(ru);
        };
        if (warm)
        {
            if (large)
                one(QStringLiteral("big_warm_%1").arg(4 + r.nextInt(4)), integrity);
            else
                one(QStringLiteral("warm_%1").arg(1 + r.nextInt(8)), integrity);
            return;
        }
        static const int big[] = {1, 2, 3, 8};
        const int idx = r.nextInt(large ? 4 : 8);
        const int n = large ? big[idx] : idx + 1;
        const QString pre = large ? QStringLiteral("big_") : QString();
        one(pre + QStringLiteral("brick_%1").arg(n), integrity);
        one(pre + QStringLiteral("cracked_%1").arg(n), 0.7F);
        one(pre + QStringLiteral("mossy_%1").arg(n), 0.5F);
    };
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    const int rot = r.nextInt(4);
    const int x0 = cx * 16, z0 = cz * 16;
    const bool large = r.nextFloat() <= largeProbability;
    add(x0, z0, rot, r, large, large ? 0.9F : 0.8F);
    if (large && r.nextFloat() <= clusterProbability)
    {
        int ex, ez;
        transform(15, 15, 0, rot, 0, 0, &ex, &ez);
        const Box parent{std::min(x0, x0 + ex), 90, std::min(z0, z0 + ez), std::max(x0, x0 + ex), 90, std::max(z0, z0 + ez)};
        const int ox = parent.x0, oz = parent.z0;
        std::vector<std::pair<int, int>> all;
        // allPositions: the arguments in this order
        int a, b;
        a = mthNextInt(r, 1, 8); b = mthNextInt(r, 1, 7); all.push_back({ox - 16 + a, oz + 16 + b});
        a = mthNextInt(r, 1, 8); b = mthNextInt(r, 1, 7); all.push_back({ox - 16 + a, oz + b});
        a = mthNextInt(r, 1, 8); b = mthNextInt(r, 4, 8); all.push_back({ox - 16 + a, oz - 16 + b});
        a = mthNextInt(r, 1, 7); b = mthNextInt(r, 1, 7); all.push_back({ox + a, oz + 16 + b});
        a = mthNextInt(r, 1, 7); b = mthNextInt(r, 4, 6); all.push_back({ox + a, oz - 16 + b});
        a = mthNextInt(r, 1, 7); b = mthNextInt(r, 3, 8); all.push_back({ox + 16 + a, oz + 16 + b});
        a = mthNextInt(r, 1, 7); b = mthNextInt(r, 1, 7); all.push_back({ox + 16 + a, oz + b});
        a = mthNextInt(r, 1, 7); b = mthNextInt(r, 4, 8); all.push_back({ox + 16 + a, oz - 16 + b});
        const int ruins = mthNextInt(r, 4, 8);
        for (int i = 0; i < ruins; i++)
        {
            if (all.empty())
                continue;
            const int idx = r.nextInt((int) all.size());
            const auto pos = all[(size_t) idx];
            all.erase(all.begin() + idx);
            const int nrot = r.nextInt(4);
            transform(5, 6, 0, nrot, 0, 0, &ex, &ez);
            const Box next{std::min(pos.first, pos.first + ex), 90, std::min(pos.second, pos.second + ez),
                std::max(pos.first, pos.first + ex), 90, std::max(pos.second, pos.second + ez)};
            const bool hit = next.x1 >= parent.x0 && next.x0 <= parent.x1 && next.z1 >= parent.z0 && next.z0 <= parent.z1;
            if (!hit)
                add(pos.first, pos.second, nrot, r, false, 0.8F);
        }
    }
    if (!ok)
    {
        *error = QStringLiteral("The game files have no ocean ruin templates.");
        return false;
    }
    std::vector<Box> boxes;
    for (const Ruin& ru : pieces)
        boxes.push_back(ru.p.box());
    for (const auto& ch : chunksOf(boxes))
    {
        DecoRng dr = deco.at(ch.first, ch.second);
        for (size_t i = 0; i < pieces.size(); i++)
        {
            if (!boxes[i].inChunk(ch.first, ch.second))
                continue;
            const Ruin& ru = pieces[i];
            const float integrity = ru.integrity;
            placeTemplate(ru.p, ch.first, ch.second, dr, chests, [&](const TemplateBlock& b, int wx, int wy, int wz) {
                if (b.marker != QLatin1String("chest"))
                    return;
                Chest c;
                c.table = ru.large ? QStringLiteral("minecraft:chests/underwater_ruin_big")
                                   : QStringLiteral("minecraft:chests/underwater_ruin_small");
                c.x = wx;
                c.y = wy;
                c.z = wz;
                c.yExact = false;
                drawLootSeed(dr, &c);
                // The layers of a cold ruin each set this chest: where the
                // terrain puts them at the same height, the last one stays;
                // where not, each layer leaves a chest of its own.
                for (auto it = chests->begin(); it != chests->end(); ++it)
                    if (it->x == wx && it->y == wy && it->z == wz)
                    {
                        chests->erase(it);
                        c.exact = false;
                        c.note = QStringLiteral("The three layers of a cold ruin each place this chest. Usually "
                            "they lie at the same height and the last one stays (shown); where the terrain puts "
                            "them at different heights, there are up to three chests here.");
                        break;
                    }
                chests->push_back(c);
            }, [&](const TemplateBlock&, int wx, int wy, int wz) {
                LegacyRng pr((uint64_t) positionSeed(wx, wy, wz));
                return pr.nextFloat() <= integrity;
            });
        }
    }
    return true;
}

// RuinedPortalStructure / RuinedPortalPiece: the setup, template,
// rotation and mirror from the structure's random. The piece is placed only
// while the chunk with its center is decorated, all of it at once.
bool ruinedPortal(const GameData& gd, const Decoration& deco, const QString& id, int cx, int cz,
    std::vector<Chest> *chests, QString *error)
{
    const QJsonObject cfg = gd.priv()->dataJson(QStringLiteral("worldgen/structure/") + id.section(':', 1));
    const QJsonArray setups = cfg.value(QLatin1String("setups")).toArray();
    if (setups.isEmpty())
    {
        *error = QStringLiteral("The game files have no setups of %1.").arg(id);
        return false;
    }
    LegacyRng r = largeFeatureRng(deco.seed, cx, cz);
    QJsonObject setup = setups.first().toObject();
    if (setups.size() > 1)
    {
        float total = 0;
        for (const QJsonValue& v : setups)
            total += (float) v.toObject().value(QLatin1String("weight")).toDouble();
        float pick = r.nextFloat();
        for (const QJsonValue& v : setups)
        {
            pick -= (float) v.toObject().value(QLatin1String("weight")).toDouble() / total;
            if (pick < 0)
            {
                setup = v.toObject();
                break;
            }
        }
    }
    const float air = (float) setup.value(QLatin1String("air_pocket_probability")).toDouble();
    if (air != 0.0F && air != 1.0F)
        r.nextFloat();
    QString name;
    if (r.nextFloat() < 0.05F)
        name = QStringLiteral("ruined_portal/giant_portal_%1").arg(1 + r.nextInt(3));
    else
        name = QStringLiteral("ruined_portal/portal_%1").arg(1 + r.nextInt(10));
    Placed p;
    p.t = gd.priv()->templ(name);
    if (!p.t)
    {
        *error = QStringLiteral("The game files have no template %1.").arg(name);
        return false;
    }
    p.rot = r.nextInt(4);
    p.mirror = r.nextFloat() < 0.5F ? 0 : 2;
    p.pivotX = p.t->sx / 2;
    p.pivotZ = p.t->sz / 2;
    p.x = cx * 16;
    p.y = 64;
    p.z = cz * 16;
    const Box b = p.box();
    // BoundingBox.getCenter
    const int mx = b.x0 + (b.x1 - b.x0 + 1) / 2, mz = b.z0 + (b.z1 - b.z0 + 1) / 2;
    const int ccx = floorDiv16(mx), ccz = floorDiv16(mz);
    DecoRng dr = deco.at(ccx, ccz);
    // the whole template in that chunk's decoration
    const TemplatePalette& pal = p.palette();
    for (const TemplateBlock& tb : pal.blocks)
    {
        if (!tb.container)
            continue;
        Chest c;
        drawLootSeed(dr, &c);
        if (tb.lootTable.isEmpty())
            continue;
        c.table = tb.lootTable;
        p.world(tb.x, tb.z, &c.x, &c.z);
        c.y = p.y + tb.y;
        c.yExact = false;
        chests->push_back(c);
    }
    return true;
}

// NetherFortressPieces: only the corridor turns that drew a chest place one,
// in the chunk of the chest, with the chunk's next draw. No other piece
// draws from the decoration random.
bool fortress(const GameData& gd, const Decoration& deco, int cx, int cz, std::vector<Chest> *chests,
    QString *error)
{
    const int maxPieces = 4096;
    std::vector<Piece> pieces((size_t) maxPieces);
    std::vector<uint8_t> chest((size_t) maxPieces);
    const int n = getFortressPiecesWithChests(pieces.data(), chest.data(), maxPieces, gd.mc(), deco.seed, cx, cz);
    if (n <= 0)
    {
        *error = QStringLiteral("The fortress layout could not be generated.");
        return false;
    }
    struct C { int piece; int x, z; Chest c; };
    std::vector<C> list;
    for (int i = 0; i < n; i++)
    {
        if (!chest[(size_t) i])
            continue;
        const Piece& p = pieces[(size_t) i];
        const Box b{p.bb0.x, p.bb0.y, p.bb0.z, p.bb1.x, p.bb1.y, p.bb1.z};
        C e;
        e.piece = i;
        const int px = p.type == CORRIDOR_TURN_RIGHT ? 1 : 3;
        pieceWorld(p.rot, b, px, 3, &e.x, &e.z);
        e.c.table = QStringLiteral("minecraft:chests/nether_bridge");
        e.c.x = e.x;
        e.c.z = e.z;
        e.c.y = p.bb0.y + 2;
        e.c.yExact = false;
        list.push_back(e);
    }
    // per chunk with a chest: the chests of the pieces in piece order
    std::map<std::pair<int, int>, std::vector<size_t>> byChunk;
    for (size_t i = 0; i < list.size(); i++)
        byChunk[std::make_pair(floorDiv16(list[i].x), floorDiv16(list[i].z))].push_back(i);
    for (auto& ch : byChunk)
    {
        DecoRng dr = deco.at(ch.first.first, ch.first.second);
        for (size_t i : ch.second)
        {
            drawLootSeed(dr, &list[i].c);
            chests->push_back(list[i].c);
        }
    }
    return true;
}

} // namespace

bool startChests(const GameData& gd, uint64_t seed, const QString& id, int chunkX, int chunkZ,
    int startY, std::vector<Chest> *chests, QString *error)
{
    return startChestsWith(gd, seed, id, chunkX, chunkZ, startY, HeightFn(), chests, error);
}

bool startChestsWith(const GameData& gd, uint64_t seed, const QString& id, int chunkX, int chunkZ,
    int startY, const HeightFn& heights, std::vector<Chest> *chests, QString *error, const SolidFn& solid)
{
    chests->clear();
    const QString name = normalizeId(id);
    if (name == QLatin1String("minecraft:end_city"))
        return endCityChests(gd, seed, chunkX, chunkZ, startY, chests, nullptr, error);
    if (name == QLatin1String("minecraft:stronghold"))
        return strongholdChests(gd, seed, chunkX, chunkZ, chests, error);
    Decoration deco;
    if (!deco.init(gd, seed, name.toLatin1().constData()))
    {
        *error = deco.error;
        return false;
    }
    bool ok = false;
    if (name == QLatin1String("minecraft:buried_treasure"))
    {
        buriedTreasure(deco, chunkX, chunkZ, chests);
        ok = true;
    }
    else if (name == QLatin1String("minecraft:igloo"))
        ok = igloo(gd, deco, chunkX, chunkZ, chests, error);
    else if (name == QLatin1String("minecraft:shipwreck") || name == QLatin1String("minecraft:shipwreck_beached"))
        ok = shipwreck(gd, deco, chunkX, chunkZ, name.endsWith(QLatin1String("beached")), chests, error);
    else if (name == QLatin1String("minecraft:ocean_ruin_warm") || name == QLatin1String("minecraft:ocean_ruin_cold"))
        ok = oceanRuin(gd, deco, chunkX, chunkZ, name.endsWith(QLatin1String("warm")), chests, error);
    else if (name.startsWith(QLatin1String("minecraft:ruined_portal")))
        ok = ruinedPortal(gd, deco, name, chunkX, chunkZ, chests, error);
    else if (name == QLatin1String("minecraft:bastion_remnant") || name == QLatin1String("minecraft:ancient_city") ||
        name == QLatin1String("minecraft:trial_chambers") || name == QLatin1String("minecraft:pillager_outpost") ||
        name.startsWith(QLatin1String("minecraft:village_")) || name.startsWith(QLatin1String("minecraft:abandoned_camp")))
    {
        std::vector<JigsawPiece> pieces;
        bool terrain = false;
        const HeightFn flat = [](int, int) { return 64; };
        ok = jigsawPieces(gd, name, seed, chunkX, chunkZ, heights ? heights : flat, &pieces, &terrain, error);
        if (ok)
        {
            jigsawChests(gd, deco, pieces, chests);
            if (terrain)
                for (Chest& c : *chests)
                    c.yExact = false;
        }
    }
    else if (name == QLatin1String("minecraft:mineshaft") || name == QLatin1String("minecraft:mineshaft_mesa"))
        ok = mineshaftChests(gd, deco, chunkX, chunkZ, name.endsWith(QLatin1String("mesa")), heights, solid, chests, error);
    else if (name == QLatin1String("minecraft:mansion"))
        ok = mansionChests(gd, deco, chunkX, chunkZ, chests, error);
    else if (name == QLatin1String("minecraft:fortress"))
        ok = fortress(gd, deco, chunkX, chunkZ, chests, error);
    else if (name == QLatin1String("minecraft:desert_pyramid"))
    {
        desertPyramid(deco, chunkX, chunkZ, chests);
        ok = true;
    }
    else if (name == QLatin1String("minecraft:jungle_pyramid"))
    {
        jungleTemple(deco, chunkX, chunkZ, chests);
        ok = true;
    }
    else
        *error = QStringLiteral("The loot of %1 is not known yet.").arg(name);
    for (Chest& c : *chests)
        c.slotCount = containerSlots(c.container);
    sortChests(chests);
    return ok;
}

static bool inBiomes(const GameData& gd, const QJsonValue& v, const QString& biome)
{
    return inHolderSet(gd, v, biome, QStringLiteral("worldgen/biome"));
}

// ChunkGenerator.createStructures for a set with several structures: the
// order in which the game tries them in chunk (cx, cz).
static QStringList setOrder(const GameData& gd, const QString& set, uint64_t seed, int cx, int cz)
{
    struct E { QString id; int weight; };
    std::vector<E> options;
    for (const QJsonValue& v : gd.priv()->dataJson(QStringLiteral("worldgen/structure_set/") + set)
             .value(QLatin1String("structures")).toArray())
    {
        const QJsonObject o = v.toObject();
        options.push_back(E{normalizeId(o.value(QLatin1String("structure")).toString()), o.value(QLatin1String("weight")).toInt(1)});
    }
    LegacyRng r = largeFeatureRng(seed, cx, cz);
    int total = 0;
    for (const E& e : options)
        total += e.weight;
    QStringList out;
    while (!options.empty() && total > 0)
    {
        int choice = r.nextInt(total);
        size_t index = 0;
        for (const E& e : options)
        {
            choice -= e.weight;
            if (choice < 0)
                break;
            index++;
        }
        if (index >= options.size())
            index = options.size() - 1;
        out.append(options[index].id);
        total -= options[index].weight;
        options.erase(options.begin() + (long) index);
    }
    return out;
}

// The jigsaw structure of a set the game builds in chunk (cx, cz): the
// first one in the game's order whose biomes have the biome at its start
// (Structure.isValidBiome). Empty if none.
static QString jigsawOfSet(const GameData& gd, const QString& set, uint64_t seed, int cx, int cz, Generator *g,
    const TerrainFn& terrain)
{
    const TerrainFn flat = [](int, int) { return 64; };
    for (const QString& id : setOrder(gd, set, seed, cx, cz))
    {
        std::vector<JigsawPiece> pieces;
        bool used;
        QString err;
        int start[3];
        if (!jigsawPieces(gd, id, seed, cx, cz, terrain ? terrain : flat, &pieces, &used, &err, start, true))
            continue;
        const int b = getBiomeAt(g, 4, start[0] >> 2, start[1] >> 2, start[2] >> 2);
        const char *name = biome2str(gd.mc(), b);
        const QJsonObject o = gd.priv()->dataJson(QStringLiteral("worldgen/structure/") + id.section(':', 1));
        if (inHolderSet(gd, o.value(QLatin1String("biomes")), QStringLiteral("minecraft:") + QLatin1String(name ? name : ""),
                QStringLiteral("worldgen/biome")))
            return id;
    }
    return QString();
}

// The game's structure id of a kind at a position: of the structures of
// the kind's structure set, the one whose biomes have the biome there.
static QString structureId(const GameData& gd, int kind, Generator *g, int x, int z, bool *uncertain)
{
    if (uncertain)
        *uncertain = false;
    QStringList ids;
    switch (kind)
    {
    case STRUCT_END_CITY: return QStringLiteral("minecraft:end_city");
    case STRUCT_STRONGHOLD: return QStringLiteral("minecraft:stronghold");
    case STRUCT_IGLOO: return QStringLiteral("minecraft:igloo");
    case STRUCT_BURIED_TREASURE: return QStringLiteral("minecraft:buried_treasure");
    case STRUCT_DESERT_PYRAMID: return QStringLiteral("minecraft:desert_pyramid");
    case STRUCT_JUNGLE_TEMPLE: return QStringLiteral("minecraft:jungle_pyramid");
    case STRUCT_FORTRESS: return QStringLiteral("minecraft:fortress");
    case STRUCT_BASTION: return QStringLiteral("minecraft:bastion_remnant");
    case STRUCT_ANCIENT_CITY: return QStringLiteral("minecraft:ancient_city");
    case STRUCT_TRIAL_CHAMBERS: return QStringLiteral("minecraft:trial_chambers");
    case STRUCT_OUTPOST: return QStringLiteral("minecraft:pillager_outpost");
    case STRUCT_MANSION: return QStringLiteral("minecraft:mansion");
    case STRUCT_RUINED_PORTAL_NETHER: return QStringLiteral("minecraft:ruined_portal_nether");
    case STRUCT_SHIPWRECK:
        ids = {QStringLiteral("shipwreck"), QStringLiteral("shipwreck_beached")};
        break;
    case STRUCT_OCEAN_RUIN:
        ids = {QStringLiteral("ocean_ruin_cold"), QStringLiteral("ocean_ruin_warm")};
        break;
    case STRUCT_RUINED_PORTAL:
        ids = {QStringLiteral("ruined_portal"), QStringLiteral("ruined_portal_desert"),
            QStringLiteral("ruined_portal_jungle"), QStringLiteral("ruined_portal_swamp"),
            QStringLiteral("ruined_portal_mountain"), QStringLiteral("ruined_portal_ocean")};
        break;
    case STRUCT_MINESHAFT:
        ids = {QStringLiteral("mineshaft"), QStringLiteral("mineshaft_mesa")};
        break;
    case STRUCT_VILLAGE:
        ids = {QStringLiteral("village_plains"), QStringLiteral("village_desert"), QStringLiteral("village_savanna"),
            QStringLiteral("village_snowy"), QStringLiteral("village_taiga")};
        break;
    case STRUCT_ABANDONED_CAMP:
        // the structures of the set, one per biome
        for (const QJsonValue& v : gd.priv()->dataJson(QStringLiteral("worldgen/structure_set/abandoned_camp"))
                 .value(QLatin1String("structures")).toArray())
            ids.append(normalizeId(v.toObject().value(QLatin1String("structure")).toString()).section(':', 1));
        if (ids.isEmpty())
            return QString();
        break;
    default:
        return QString();
    }
    // The game checks the biome at the start position: the chunk's middle
    // for most, its corner for ruined portals, at a height that depends on
    // the terrain. Taken at the top, as the engine does (for ruined portals
    // that picks the variant of the game for 158 of 164 reference chests);
    // where the biome at y 64 gives another variant, it is uncertain.
    auto pick = [&](int y) {
        const int id = kind == STRUCT_RUINED_PORTAL
            ? getBiomeAt(g, 4, (x >> 4) * 4, y >> 2, (z >> 4) * 4)
            : getBiomeAt(g, 4, (x >> 4) * 4 + 2, y >> 2, (z >> 4) * 4 + 2);
        const char *name = biome2str(gd.mc(), id);
        const QString biome = QStringLiteral("minecraft:") + QLatin1String(name ? name : "");
        for (const QString& sid : ids)
        {
            const QJsonObject o = gd.priv()->dataJson(QStringLiteral("worldgen/structure/") + sid);
            if (inBiomes(gd, o.value(QLatin1String("biomes")), biome))
                return QStringLiteral("minecraft:") + sid;
        }
        return QString();
    };
    QString top = pick(319);
    if (uncertain)
    {   // ruined portals can start deep underground, in cave biomes
        *uncertain = false;
        for (int y : {64, 32, 0, -32})
        {
            if (y < 64 && kind != STRUCT_RUINED_PORTAL)
                break;
            const QString at = pick(y);
            *uncertain |= !at.isEmpty() && at != top;
        }
    }
    if (top.isEmpty())
        top = pick(64);
    return top.isEmpty() ? QStringLiteral("minecraft:") + ids.first() : top;
}

QStringList kindTables(const GameData& gd, int kind)
{
    static const char *const prefixes[STRUCT_KIND_COUNT][3] = {
        {"chests/end_city"}, {"chests/stronghold"}, {"chests/desert_pyramid"}, {"chests/jungle_temple"},
        {"chests/igloo"}, {"chests/shipwreck"}, {"chests/underwater_ruin"}, {"chests/buried_treasure"},
        {"chests/ruined_portal"}, {"chests/ruined_portal"}, {"chests/pillager_outpost"}, {"chests/nether_bridge"},
        {"chests/bastion"}, {"chests/village/"}, {"chests/abandoned_mineshaft"}, {"chests/woodland_mansion"},
        {"chests/trial_chambers/", "dispensers/trial_chambers/", "pots/trial_chambers/"}, {"chests/ancient_city"},
        {"abandoned_camp"},
    };
    QStringList out;
    if (kind < 0 || kind >= STRUCT_KIND_COUNT)
        return out;
    for (int t = 0; t < gd.tableCount(); t++)
    {
        const QString id = gd.tableId(t);
        for (const char *p : prefixes[kind])
            if (p && id.contains(QLatin1String(p)))
            {
                out.append(id);
                break;
            }
    }
    return out;
}

QString fixedStructureId(int kind)
{
    switch (kind)
    {
    case STRUCT_END_CITY: return QStringLiteral("minecraft:end_city");
    case STRUCT_IGLOO: return QStringLiteral("minecraft:igloo");
    case STRUCT_BURIED_TREASURE: return QStringLiteral("minecraft:buried_treasure");
    case STRUCT_DESERT_PYRAMID: return QStringLiteral("minecraft:desert_pyramid");
    case STRUCT_JUNGLE_TEMPLE: return QStringLiteral("minecraft:jungle_pyramid");
    case STRUCT_FORTRESS: return QStringLiteral("minecraft:fortress");
    case STRUCT_RUINED_PORTAL_NETHER: return QStringLiteral("minecraft:ruined_portal_nether");
    case STRUCT_BASTION: return QStringLiteral("minecraft:bastion_remnant");
    case STRUCT_ANCIENT_CITY: return QStringLiteral("minecraft:ancient_city");
    case STRUCT_TRIAL_CHAMBERS: return QStringLiteral("minecraft:trial_chambers");
    case STRUCT_OUTPOST: return QStringLiteral("minecraft:pillager_outpost");
    case STRUCT_MANSION: return QStringLiteral("minecraft:mansion");
    }
    return QString();
}

bool structureLoot(const GameData& gd, uint64_t seed, uint32_t genFlags, int kind,
    int blockX, int blockZ, StructureLoot *out, const TerrainFn& terrain, bool terrainExact, Generator *seeded,
    bool fill, const SolidFn& solid)
{
    *out = StructureLoot();
    out->kind = kind;
    out->x = blockX;
    out->z = blockZ;
    if (!kindSupported(kind))
    {
        out->error = QStringLiteral("The loot of this structure is not known yet.");
        return false;
    }
    const int stype = structureTypeOfKind(kind);
    int dim = DIM_OVERWORLD;
    if (kind == STRUCT_END_CITY)
        dim = DIM_END;
    else if (kind == STRUCT_FORTRESS || kind == STRUCT_BASTION || kind == STRUCT_RUINED_PORTAL_NETHER)
        dim = DIM_NETHER;
    Generator own;
    Generator& g = seeded ? *seeded : own;
    if (!seeded)
    {
        setupGenerator(&g, gd.mc(), genFlags);
        applySeed(&g, dim, seed);
    }
    if (stype >= 0 && !isViableStructurePos(stype, &g, blockX, blockZ, 0))
    {
        out->error = QStringLiteral("This structure does not generate here.");
        return false;
    }
    int startY = 0;
    if (kind == STRUCT_END_CITY)
    {
        SurfaceNoise sn;
        initSurfaceNoise(&sn, DIM_END, seed);
        startY = isViableEndCityTerrain(&g, &sn, blockX, blockZ);
        if (!startY)
        {
            out->error = QStringLiteral("No End city generates here: the terrain is too low.");
            return false;
        }
        out->y = startY;
    }
    QString err;
    bool uncertain = false;
    QString id;
    if (kind == STRUCT_VILLAGE || kind == STRUCT_ABANDONED_CAMP)
    {   // as the game: the candidates in its order, the biome at each one's start
        id = jigsawOfSet(gd, kind == STRUCT_VILLAGE ? QStringLiteral("villages") : QStringLiteral("abandoned_camp"),
            seed, blockX >> 4, blockZ >> 4, &g, terrain);
        if (id.isEmpty())
        {
            out->error = QStringLiteral("This structure does not generate here.");
            return false;
        }
    }
    else
        id = structureId(gd, kind, &g, blockX, blockZ, &uncertain);
    const bool ok = kind == STRUCT_END_CITY
        ? endCityChests(gd, seed, blockX >> 4, blockZ >> 4, startY, &out->chests, &out->ship, &err)
        : startChestsWith(gd, seed, id, blockX >> 4, blockZ >> 4, startY, terrain, &out->chests, &err, solid);
    if (!ok)
    {
        out->error = err;
        out->chests.clear();
        return false;
    }
    if (kind == STRUCT_STRONGHOLD && !out->chests.empty())
        out->y = out->chests.front().y;
    // Abandoned camps: the tent and the campsite with the containers come
    // first, the terrain only changes the trees after them (all 178
    // reference containers the same with approximated heights).
    if (kind == STRUCT_VILLAGE && !terrainExact)
    {
        for (Chest& c : out->chests)
        {
            c.exact = false;
            if (c.note.isEmpty())
                c.note = QStringLiteral("Which pieces the structure gets depends on the height of the "
                    "terrain, which is only approximated for this version.");
        }
    }
    if (uncertain)
    {
        for (Chest& c : out->chests)
        {
            c.exact = false;
            if (c.note.isEmpty())
                c.note = QStringLiteral("The biome at the start decides which variant of the structure the "
                    "game builds (%1 assumed), and here it changes with the height of the terrain.").arg(id.section(':', 1));
        }
    }
    if (fill)
        fillChests(gd, &out->chests);
    return true;
}

} // namespace loot

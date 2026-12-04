// Console tests of the loot analysis (src/loot) against reference data of
// real vanilla servers (tools/loot-reference).
//
//   loottest contents <game files> <version> <contents_<version>.txt>
//       Fills every container of the reference file (loot table + seed) and
//       compares slot, item, count, enchantments and damage.
//   loottest chests <game files> <version> <chests_<structure>_<version>.txt>
//       Recomputes the chests of every structure of the reference file
//       (End city, stronghold) and compares positions and loot seeds.
//   loottest show <game files> <version> <loot table> <seed>
//       Prints the contents of one container.
//   loottest near <game files> <version> <end_city|stronghold> <seed> <x> <z>
//       Prints the chests of the structures near a block position.
//   loottest bench <game files> <version> <loot table> <count>
//       Containers per second.
//   loottest evalcheck <game files> <version> <seeds>
//       The evaluator with and without the fixed leaves of the pools gives
//       the same items for every loot table; and a table the search skips
//       for an item never gives it.
//   loottest searchcheck <game files> <version> <kind> <item|-> <min> <whole> <radius> <families> <sisters> [genflags]
//       The family search (lootsearch.h) against the seed by seed search:
//       the same hits (position, value, exact) for <sisters> seeds of each
//       of <families> random families (sisters with and without the top
//       bit). <kind>: loot::StructureKind; <item>: item id or - (most
//       enchantments); <whole>: 1 counts the whole structure.
//   loottest searchbench <game files> <version> <kind> <item|-> <min> <whole> <radius> <seconds> [threads] [direct]
//       Seeds per second of the search on [threads] threads (12); "direct"
//       searches seed by seed.
//
// <game files>: the game's jar (client or server) or a data folder of the
// version; it is never part of the repository.

#include "loot/loot.h"
#include "loot/lootworld.h"
#include "loot/lootinternal.h"
#include "loot/lootsearch.h"
#include "datapack/dpworld.h"

#include "biomes.h"
#include "finders.h"
#include "generator.h"
#include "biomenoise.h"
#include "strongholds.h"
#include "../../../seedatlas-engine/util.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTextStream>

#include <cstdio>
#include <array>
#include <map>
#include <string>
#include <iterator>
#include <atomic>
#include <functional>
#include <thread>
#include <tuple>
#include <unordered_map>

using namespace loot;

static QTextStream out(stdout);

static std::shared_ptr<const GameData> loadData(const char *path, const char *version)
{
    int mc = str2mc(version);
    QString err;
    auto gd = GameData::load(mc, QString::fromLocal8Bit(path), &err);
    if (!gd)
        out << "cannot load " << path << ": " << err << "\n";
    return gd;
}

static QString describe(const GameData& gd, const Item& it)
{
    if (it.empty())
        return QStringLiteral("-");
    QString s = QStringLiteral("%1 x%2").arg(gd.itemId(it.item)).arg(it.count);
    if (it.damage)
        s += QStringLiteral(" damage %1").arg(it.damage);
    QStringList e;
    for (const Enchant& x : it.enchants)
        e.append(QStringLiteral("%1=%2").arg(gd.enchantmentId(x.id)).arg(x.level));
    e.sort();
    if (!e.isEmpty())
        s += QStringLiteral(" {%1}").arg(e.join(QLatin1Char(',')));
    return s;
}

// The reference item in the same form as describe()
static QString describeRef(const QString& id, int count, const QJsonObject& comp)
{
    QString s = QStringLiteral("%1 x%2").arg(id).arg(count);
    if (comp.contains(QLatin1String("minecraft:damage")))
    {
        int dmg = comp.value(QLatin1String("minecraft:damage")).toInt();
        if (dmg)
            s += QStringLiteral(" damage %1").arg(dmg);
    }
    QStringList e;
    for (const char *key : {"minecraft:enchantments", "minecraft:stored_enchantments"})
    {
        QJsonObject m = comp.value(QLatin1String(key)).toObject();
        if (m.contains(QLatin1String("levels")))     // 1.21.x
            m = m.value(QLatin1String("levels")).toObject();
        for (auto it = m.constBegin(); it != m.constEnd(); ++it)
            e.append(QStringLiteral("%1=%2").arg(it.key()).arg(it.value().toInt()));
    }
    e.sort();
    if (!e.isEmpty())
        s += QStringLiteral(" {%1}").arg(e.join(QLatin1Char(',')));
    return s;
}

static int cmdContents(const char *path, const char *version, const char *file)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    QFile f(QString::fromLocal8Bit(file));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        out << "cannot read " << file << "\n";
        return 1;
    }
    struct Case { QString table; int64_t seed; QVector<QString> contents; };
    std::vector<Case> cases;
    while (!f.atEnd())
    {
        QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.startsWith(QLatin1Char('T')))
        {
            QStringList p = line.split(QLatin1Char(' '));
            Case c;
            c.table = p[1];
            c.seed = p[2].toLongLong();
            c.contents = QVector<QString>(CONTAINER_SLOTS, QStringLiteral("-"));
            cases.push_back(c);
        }
        else if (line.startsWith(QLatin1Char('I')) && !cases.empty())
        {
            QStringList p = line.split(QLatin1Char(' '));
            int slot = p[1].toInt();
            QJsonObject comp = QJsonDocument::fromJson(p.mid(4).join(QLatin1Char(' ')).toUtf8()).object();
            if (slot >= 0 && slot < CONTAINER_SLOTS)
                cases.back().contents[slot] = describeRef(p[2], p[3].toInt(), comp);
        }
    }
    QMap<QString, QPair<int, int>> perTable;    // ok, bad
    QMap<QString, QStringList> issuesOf;
    int ok = 0, bad = 0, shown = 0;
    for (const Case& c : cases)
    {
        int t = gd->tableIndex(c.table);
        std::vector<Item> contents;
        QStringList issues;
        // the container loot_reference.py used: dispensers 9 slots, decorated pots 1
        const int size = c.table.contains(QLatin1String("dispensers/")) ? 9
            : c.table.contains(QLatin1String("pots/")) ? 1 : CONTAINER_SLOTS;
        gd->fill(t, c.seed, &contents, &issues, size);
        contents.resize(CONTAINER_SLOTS);
        bool same = t >= 0;
        for (int s = 0; s < CONTAINER_SLOTS && same; s++)
            same = describe(*gd, contents[(size_t) s]) == c.contents[s];
        auto& pt = perTable[c.table];
        (same ? pt.first : pt.second)++;
        (same ? ok : bad)++;
        for (const QString& i : issues)
            if (!issuesOf[c.table].contains(i))
                issuesOf[c.table].append(i);
        if (!same && shown < 6)
        {
            shown++;
            out << "MISMATCH " << c.table << " seed " << c.seed << "\n";
            for (int s = 0; s < CONTAINER_SLOTS; s++)
            {
                QString mine = describe(*gd, contents[(size_t) s]);
                if (mine != c.contents[s])
                    out << "  slot " << s << ": mine " << mine << " | server " << c.contents[s] << "\n";
            }
        }
    }
    for (auto it = perTable.constBegin(); it != perTable.constEnd(); ++it)
    {
        if (it.value().second || !issuesOf.value(it.key()).isEmpty())
            out << it.key() << ": " << it.value().first << " ok, " << it.value().second << " differ"
                << (issuesOf.value(it.key()).isEmpty() ? QString() : QStringLiteral("; issues: ") + issuesOf.value(it.key()).join(QStringLiteral("; ")))
                << "\n";
    }
    out << "containers: " << ok << " ok, " << bad << " differ\n";
    return bad ? 2 : 0;
}

// Exact terrain heights (the datapack generator with the vanilla data of the
// game files; 1.21.1 to 26.2) for structures that follow the terrain.
static loot::detail::HeightFn terrainHeights(const char *path, int mc, uint64_t seed, bool *exact = nullptr)
{
    if (exact)
        *exact = qgetenv("LOOTTEST_ENGINE") != "1";
    if (qgetenv("LOOTTEST_ENGINE") == "1")
    {   // the approximation the app uses where the datapack generator has no terrain
        auto g = std::make_shared<Generator>();
        setupGenerator(g.get(), mc, 0);
        applySeed(g.get(), DIM_OVERWORLD, seed);
        return [g, seed](int x, int z) {
            return std::max(63, getTerrainHeightAt(&g->bn, getThreadTerrainNoise(seed), x, z));
        };
    }
    static std::shared_ptr<const dp::World> world;
    static int worldMc = -1;
    if (!world || worldMc != mc)
    {
        dp::Request req;
        req.mc = mc;
        req.vanillaPath = QString::fromLocal8Bit(path);
        dp::Report rep;
        world = dp::World::load(req, &rep);
        worldMc = mc;
    }
    const int dim = world->dimension(QStringLiteral("minecraft:overworld"));
    auto sampler = dim >= 0 ? std::make_shared<dp::Sampler>(world, dim, seed) : nullptr;
    if (!sampler || !sampler->hasTerrain())
    {   // as the app (lootTerrain()): the engine's approximation
        if (exact)
            *exact = false;
        auto g = std::make_shared<Generator>();
        setupGenerator(g.get(), mc, 0);
        applySeed(g.get(), DIM_OVERWORLD, seed);
        return [g, seed](int x, int z) {
            return std::max(63, getTerrainHeightAt(&g->bn, getThreadTerrainNoise(seed), x, z));
        };
    }
    return [sampler](int x, int z) {
        const int h = sampler->surfaceHeight(x, z, dp::HEIGHT_SURFACE);
        return h == dp::NO_HEIGHT ? -64 : h + 1;
    };
}

// The terrain fill (noise caves, no carvers) of the datapack generator
static loot::SolidFn terrainSolid(const char *path, int mc, uint64_t seed)
{
    if (qgetenv("LOOTTEST_NOSOLID") == "1")
        return loot::SolidFn();
    dp::Request req;
    req.mc = mc;
    req.vanillaPath = QString::fromLocal8Bit(path);
    static std::shared_ptr<const dp::World> world;
    static int worldMc = -1;
    if (!world || worldMc != mc)
    {
        dp::Report rep;
        world = dp::World::load(req, &rep);
        worldMc = mc;
    }
    const int dim = world->dimension(QStringLiteral("minecraft:overworld"));
    auto sampler = dim >= 0 ? std::make_shared<dp::Sampler>(world, dim, seed) : nullptr;
    if (!sampler || !sampler->hasTerrain())
        return loot::SolidFn();
    return [sampler](int x, int y, int z) { return sampler->solidAt(x, y, z); };
}

static bool followsTerrain(const QString& kind)
{
    return kind.startsWith(QLatin1String("village")) || kind.startsWith(QLatin1String("pillager")) ||
        kind.startsWith(QLatin1String("abandoned_camp")) || kind.startsWith(QLatin1String("mineshaft"));
}

// Whether a container of the reference file belongs to the structure (its
// bounding box can hold dungeons, mineshafts and other structures).
static bool tableOf(const QString& structure, const QString& table)
{
    static const std::vector<std::pair<const char*, std::vector<const char*>>> tables = {
        {"end_city", {"chests/end_city"}},
        {"stronghold", {"chests/stronghold"}},
        {"desert_pyramid", {"chests/desert_pyramid"}},
        {"jungle_pyramid", {"chests/jungle_temple"}},
        {"igloo", {"chests/igloo"}},
        {"shipwreck", {"chests/shipwreck"}},
        {"ocean_ruin", {"chests/underwater_ruin"}},
        {"buried_treasure", {"chests/buried_treasure"}},
        {"ruined_portal", {"chests/ruined_portal"}},
        {"pillager_outpost", {"chests/pillager_outpost"}},
        {"fortress", {"chests/nether_bridge"}},
        {"bastion_remnant", {"chests/bastion"}},
        {"village", {"chests/village/"}},
        {"mineshaft", {"chests/abandoned_mineshaft"}},
        {"mansion", {"chests/woodland_mansion"}},
        {"trial_chambers", {"trial_chambers/"}},
        {"ancient_city", {"chests/ancient_city"}},
        {"abandoned_camp", {"abandoned_camp"}},
    };
    for (const auto& t : tables)
        if (structure.startsWith(QLatin1String(t.first)))
        {
            for (const char *x : t.second)
                if (table.contains(QLatin1String(x)))
                    return true;
            return false;
        }
    return false;
}

static int cmdChests(const char *path, const char *version, const char *file)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    QFile f(QString::fromLocal8Bit(file));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        out << "cannot read " << file << "\n";
        return 1;
    }
    uint64_t seed = 0;
    std::vector<Chest> mine;
    QString kind;
    int ok = 0, bad = 0, missing = 0, extra = 0, exactBad = 0, structures = 0, heightBad = 0, failed = 0;
    int estimates = 0;
    std::vector<bool> matched;
    std::vector<std::array<int, 6>> pieceBoxes;
    auto finish = [&]() {
        for (size_t i = 0; i < mine.size(); i++)
        {
            if (i < matched.size() && matched[i])
                continue;
            const Chest& c = mine[i];
            extra++;
            out << "  EXTRA seed " << (int64_t) seed << " " << c.x << " " << c.y << " " << c.z << " " << c.table << "\n";
        }
        matched.clear();
        mine.clear();
    };
    while (!f.atEnd())
    {
        QStringList p = QString::fromUtf8(f.readLine()).trimmed().split(QLatin1Char(' '));
        if (p[0] == QLatin1String("W"))
        {
            finish();
            seed = (uint64_t) p[1].toLongLong();
        }
        else if (p[0] == QLatin1String("S"))
        {
            finish();
            kind = p[1];
            int cx = p[2].toInt(), cz = p[3].toInt();
            QString err;
            int y0 = 0;
            if (kind == QLatin1String("end_city"))
            {
                // the first piece (the base floor) starts at the start height;
                // the terrain test of the engine has to give the same
                QStringList first = QString::fromUtf8(f.readLine()).trimmed().split(QLatin1Char(' '));
                y0 = first.size() > 3 ? first[3].toInt() : 0;
                Generator g;
                setupGenerator(&g, gd->mc(), 0);
                applySeed(&g, DIM_END, seed);
                SurfaceNoise sn;
                initSurfaceNoise(&sn, DIM_END, seed);
                const int ty = isViableEndCityTerrain(&g, &sn, cx * 16, cz * 16);
                if (ty != y0 || !isViableStructurePos(End_City, &g, cx * 16, cz * 16, 0))
                {
                    heightBad++;
                    out << "  START HEIGHT seed " << (int64_t) seed << " chunk " << cx << " " << cz
                        << ": engine " << ty << ", server " << y0 << "\n";
                }
            }
            // LOOTTEST_APP=1: the way the app gets there (structureLoot: viability,
            // variant by biome) instead of the structure id of the file
            static const bool app = qgetenv("LOOTTEST_APP") == "1";
            int lk = -1;
            for (int k = 0; k < loot::STRUCT_KIND_COUNT && app; k++)
            {
                static const char *const pre[] = {"end_city", "stronghold", "desert_pyramid", "jungle_pyramid",
                    "igloo", "shipwreck", "ocean_ruin", "buried_treasure", "ruined_portal", "ruined_portal_nether",
                    "pillager_outpost", "fortress", "bastion_remnant", "village", "mineshaft", "mansion",
                    "trial_chambers", "ancient_city", "abandoned_camp"};
                if (kind.startsWith(QLatin1String(pre[k])))
                    lk = k;
            }
            if (lk >= 0 && lk != loot::STRUCT_STRONGHOLD)
            {
                loot::StructureLoot sl;
                bool exact = false;
                const loot::TerrainFn terrain = followsTerrain(kind) ? terrainHeights(path, gd->mc(), seed, &exact)
                                                                     : loot::TerrainFn();
                if (!loot::structureLoot(*gd, seed, 0, lk, cx * 16, cz * 16, &sl, terrain, exact, nullptr, true,
                        kind.startsWith(QLatin1String("mineshaft")) ? terrainSolid(path, gd->mc(), seed) : loot::SolidFn()))
                {
                    failed++;
                    out << "seed " << (int64_t) seed << " " << kind << " " << cx << " " << cz << ": " << sl.error << "\n";
                }
                mine = sl.chests;
            }
            else if (!startChestsWith(*gd, seed, QStringLiteral("minecraft:") + kind, cx, cz, y0,
                         followsTerrain(kind) ? terrainHeights(path, gd->mc(), seed) : loot::detail::HeightFn(),
                         &mine, &err,
                         kind.startsWith(QLatin1String("mineshaft")) ? terrainSolid(path, gd->mc(), seed) : loot::SolidFn()))
            {
                failed++;
                out << "seed " << (int64_t) seed << " " << kind << " " << cx << " " << cz << ": " << err << "\n";
            }
            matched.assign(mine.size(), false);
            pieceBoxes.clear();
            if (qgetenv("LOOTTEST_DUMP") == "1")
                for (const Chest& c : mine)
                    out << "  MINE " << c.x << " " << c.y << " " << c.z << " " << c.table << " " << c.lootSeed << "\n";
            structures++;
        }
        else if (p[0] == QLatin1String("P") && p.size() >= 8)
            pieceBoxes.push_back({p[2].toInt(), p[3].toInt(), p[4].toInt(), p[5].toInt(), p[6].toInt(), p[7].toInt()});
        else if (p[0] == QLatin1String("C") || p[0] == QLatin1String("E"))
        {
            QString table = p[5];
            if (!tableOf(kind, table))
                continue;
            int x = p[1].toInt(), y = p[2].toInt(), z = p[3].toInt();
            // only containers inside a piece of this structure (neighbours can overlap)
            bool inside = false;
            for (const auto& b : pieceBoxes)
                inside |= x >= b[0] && x <= b[3] && z >= b[2] && z <= b[5];
            if (!inside)
                continue;
            int64_t ls = p[6].toLongLong();
            int at = -1;
            for (size_t i = 0; i < mine.size(); i++)
            {
                const Chest& m = mine[i];
                if (!matched[i] && m.x == x && m.z == z && (m.y == y || !m.yExact))
                {
                    at = (int) i;
                    if (m.y == y)
                        break;
                }
            }
            if (at < 0)
            {
                missing++;
                out << "  MISSING seed " << (int64_t) seed << " " << x << " " << y << " " << z << " " << table << "\n";
                continue;
            }
            matched[(size_t) at] = true;
            const Chest *c = &mine[(size_t) at];
            if (!c->exact)
                estimates++;
            if (c->lootSeed == ls && c->table == table)
                ok++;
            else
            {
                bad++;
                if (c->exact)
                    exactBad++;
                out << "  DIFFERENT seed " << (int64_t) seed << " " << x << " " << y << " " << z << " " << table
                    << " mine " << c->lootSeed << " " << c->table << " server " << ls
                    << (c->exact ? " (claimed exact)" : "") << "\n";
            }
        }
    }
    finish();
    out << structures << " structures; containers: " << ok << " same seed, " << bad << " different ("
        << exactBad << " of them claimed exact), " << missing << " missing, " << extra << " extra, "
        << estimates << " estimates";
    if (failed)
        out << ", " << failed << " structures failed";
    if (kind == QLatin1String("end_city"))
        out << "; start heights: " << heightBad << " differ";
    out << "\n";
    return (missing || extra || exactBad || heightBad || failed) ? 2 : 0;
}

// The pieces of the jigsaw structures of a reference file against the
// server's (template, position, rotation, in order); prints the first
// difference of every structure.
static int cmdPieces(const char *path, const char *version, const char *file)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    QFile f(QString::fromLocal8Bit(file));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return 1;
    static const char *const rots[] = {"none", "clockwise_90", "clockwise_180", "counterclockwise_90"};
    uint64_t seed = 0;
    QString kind;
    std::vector<loot::detail::JigsawPiece> mine;
    size_t k = 0;
    bool reported = true;
    int structures = 0, same = 0;
    auto finish = [&]() {
        if (!reported)
        {
            if (k == mine.size())
                same++;
            else
                out << "  seed " << (int64_t) seed << " " << kind << ": server " << k << " pieces, mine " << mine.size() << "\n";
        }
        reported = true;
    };
    while (!f.atEnd())
    {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        const QStringList p = line.split(QLatin1Char(' '));
        if (p[0] == QLatin1String("W"))
        {
            finish();
            seed = (uint64_t) p[1].toLongLong();
        }
        else if (p[0] == QLatin1String("S"))
        {
            finish();
            kind = p[1];
            bool terrain;
            QString err;
            loot::detail::HeightFn heights = followsTerrain(kind) ? terrainHeights(path, gd->mc(), seed) : loot::detail::HeightFn();
            if (!heights)
                heights = [](int, int) { return 64; };
            if (!loot::detail::jigsawPieces(*gd, QStringLiteral("minecraft:") + kind, seed, p[2].toInt(), p[3].toInt(), heights,
                    &mine, &terrain, &err))
                out << "  seed " << (int64_t) seed << " " << kind << ": " << err << "\n";
            k = 0;
            reported = false;
            structures++;
        }
        else if (p[0] == QLatin1String("Q") && !reported)
        {
            // "Q <element> <x> <y> <z> <rotation>" (loot_reference.py), or the
            // piece's NBT as JSON (older files)
            QString loc, rot;
            int x, y, z;
            if (line.mid(2).startsWith(QLatin1Char('{')))
            {
                const QJsonObject o = QJsonDocument::fromJson(line.mid(2).toUtf8()).object();
                const QJsonObject pe = o.value(QLatin1String("pool_element")).toObject();
                loc = pe.value(QLatin1String("location")).toString();
                if (loc.isEmpty())
                    loc = pe.value(QLatin1String("element_type")).toString();
                x = o.value(QLatin1String("PosX")).toInt();
                y = o.value(QLatin1String("PosY")).toInt();
                z = o.value(QLatin1String("PosZ")).toInt();
                rot = o.value(QLatin1String("rotation")).toString().toLower();
            }
            else if (p.size() >= 6)
            {
                loc = p[1];
                x = p[2].toInt();
                y = p[3].toInt();
                z = p[4].toInt();
                rot = p[5];
            }
            else
                continue;
            if (k >= mine.size())
            {
                out << "  seed " << (int64_t) seed << " " << kind << ": piece " << k << " " << loc << " missing\n";
                reported = true;
                continue;
            }
            const auto& m = mine[k];
            QString mloc = m.elem->location.isEmpty() ? QStringLiteral("(not single)") : m.elem->location;
            const bool okLoc = m.elem->location.isEmpty() || mloc == normalizeId(loc);
            if (!okLoc || m.x != x || m.z != z || m.y != y || QLatin1String(rots[m.rot]) != rot)
            {
                out << "  seed " << (int64_t) seed << " " << kind << ": piece " << k << " server " << loc << " " << x << " "
                    << y << " " << z << " " << rot << ", mine " << mloc << " " << m.x << " " << m.y << " " << m.z << " "
                    << rots[m.rot] << "\n";
                reported = true;
                continue;
            }
            k++;
        }
    }
    finish();
    out << structures << " structures, " << same << " with the same pieces\n";
    return same == structures ? 0 : 2;
}

static int cmdShow(const char *path, const char *version, const char *table, const char *seed)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    int t = gd->tableIndex(QString::fromLocal8Bit(table));
    if (t < 0)
    {
        out << "no loot table " << table << "\n";
        return 1;
    }
    std::vector<Item> contents;
    QStringList issues;
    gd->fill(t, (int64_t) strtoll(seed, nullptr, 10), &contents, &issues);
    for (int s = 0; s < CONTAINER_SLOTS; s++)
        if (!contents[(size_t) s].empty())
            out << s << ": " << describe(*gd, contents[(size_t) s]) << "\n";
    for (const QString& i : issues)
        out << "issue: " << i << "\n";
    return 0;
}

static int cmdNear(const char *path, const char *version, const char *kind, const char *seedText,
    const char *xText, const char *zText)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    uint64_t seed = (uint64_t) strtoll(seedText, nullptr, 10);
    int x = atoi(xText), z = atoi(zText);
    bool endCity = !strcmp(kind, "end_city");
    std::vector<std::pair<int, int>> starts;
    if (endCity)
    {
        StructureConfig sc;
        getStructureConfig(End_City, gd->mc(), &sc);
        int reg = sc.regionSize * 16;
        for (int rx = x / reg - 2; rx <= x / reg + 2; rx++)
            for (int rz = z / reg - 2; rz <= z / reg + 2; rz++)
            {
                Pos p;
                if (getStructurePos(End_City, gd->mc(), seed, rx, rz, &p) &&
                    std::abs(p.x - x) < 200 && std::abs(p.z - z) < 200)
                    starts.emplace_back(p.x >> 4, p.z >> 4);
            }
    }
    else
    {
        Generator g;
        setupGenerator(&g, gd->mc(), 0);
        applySeed(&g, DIM_OVERWORLD, seed);
        StrongholdIter it;
        initFirstStronghold(&it, gd->mc(), seed);
        for (int i = 0; i < 128; i++)
        {
            int more = nextStronghold(&it, &g);
            if (std::abs(it.pos.x - x) < 300 && std::abs(it.pos.z - z) < 300)
                starts.emplace_back(it.pos.x >> 4, it.pos.z >> 4);
            if (more <= 0)
                break;
        }
    }
    for (auto s : starts)
    {
        std::vector<Chest> chests;
        QString err;
        bool ok = endCity ? endCityChests(*gd, seed, s.first, s.second, 0, &chests, nullptr, &err)
                          : strongholdChests(*gd, seed, s.first, s.second, &chests, &err);
        out << kind << " start chunk " << s.first << " " << s.second << (ok ? "" : " " + err) << "\n";
        fillChests(*gd, &chests);
        for (const Chest& c : chests)
        {
            out << "  chest " << c.x << " " << c.y << " " << c.z << " seed " << c.lootSeed
                << (c.exact ? "" : " (estimate)") << "\n";
            for (const Item& it : c.contents)
                if (!it.empty())
                    out << "    " << describe(*gd, it) << "\n";
        }
    }
    return 0;
}

static int cmdBench(const char *path, const char *version, const char *table, const char *count)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    int t = gd->tableIndex(QString::fromLocal8Bit(table));
    long n = atol(count);
    std::vector<Item> items;
    QElapsedTimer timer;
    timer.start();
    long total = 0;
    for (long i = 1; i <= n; i++)
    {
        gd->generate(t, i * 0x9E3779B97F4A7C15LL, &items, nullptr);
        total += (long) items.size();
    }
    double s = timer.nsecsElapsed() / 1e9;
    out << n << " tables in " << s << " s: " << (n / s) << " per second (" << total << " stacks)\n";
    return 0;
}

static int cmdEvalCheck(const char *path, const char *version, const char *count)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    const long n = atol(count);
    // the pools with fixed leaves, and the same evaluation without them
    std::vector<Pool*> fixed;
    std::function<void(Table&)> collect = [&](Table& t) {
        for (Pool& p : t.pools)
        {
            if (p.fixedLeaves)
                fixed.push_back(&p);
            for (Entry& e : p.entries)
                if (e.inlineTable)
                    collect(*e.inlineTable);
        }
    };
    GameData::Private *d = const_cast<GameData::Private*>(gd->priv());
    for (auto& t : d->tables)
        collect(*t);
    long pools = 0;
    for (auto& t : d->tables)
        pools += (long) t->pools.size();
    out << fixed.size() << " pools with fixed leaves (of " << pools << " in the tables)\n";
    auto same = [](const std::vector<Item>& a, const std::vector<Item>& b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++)
        {
            const Item& x = a[i];
            const Item& y = b[i];
            if (x.item != y.item || x.count != y.count || x.damage != y.damage || x.stored != y.stored ||
                x.detail != y.detail || x.enchants.size() != y.enchants.size())
                return false;
            for (size_t k = 0; k < x.enchants.size(); k++)
                if (x.enchants[k].id != y.enchants[k].id || x.enchants[k].level != y.enchants[k].level)
                    return false;
        }
        return true;
    };
    long diff = 0, checked = 0;
    std::vector<Item> a, b;
    QElapsedTimer ta, tb;
    qint64 fastNs = 0, slowNs = 0;
    for (int t = 0; t < gd->tableCount(); t++)
    {
        for (long i = 1; i <= n; i++)
        {
            const int64_t seed = (int64_t) ((uint64_t) i * 0x9E3779B97F4A7C15ULL ^ (uint64_t) t * 0x632BE59BD9B4E019ULL);
            ta.start();
            gd->generate(t, seed, &a, nullptr);
            fastNs += ta.nsecsElapsed();
            for (Pool *p : fixed)
                p->fixedLeaves = false;
            tb.start();
            gd->generate(t, seed, &b, nullptr);
            slowNs += tb.nsecsElapsed();
            for (Pool *p : fixed)
                p->fixedLeaves = true;
            checked++;
            if (!same(a, b))
            {
                if (diff < 5)
                    out << "  different: " << gd->tableId(t) << " seed " << seed << "\n";
                diff++;
            }
        }
    }
    out << checked << " tables evaluated, " << diff << " different; " << (fastNs / 1e3 / checked)
        << " us with fixed leaves, " << (slowNs / 1e3 / checked) << " us without\n";
    // the tables the search skips never give the item
    long skipWrong = 0, skipped = 0;
    for (const char *id : {"minecraft:enchanted_golden_apple", "minecraft:diamond", "minecraft:enchanted_book",
                           "minecraft:netherite_ingot", "minecraft:golden_apple"})
    {
        const int item = gd->itemIndex(QString::fromLatin1(id));
        if (item < 0)
            continue;
        for (int t = 0; t < gd->tableCount(); t++)
        {
            const std::vector<int> items = gd->tableItems(t);
            if (std::find(items.begin(), items.end(), item) != items.end())
                continue;
            skipped++;
            for (long i = 1; i <= n; i++)
            {
                gd->generate(t, (int64_t) i * 7919, &a, nullptr);
                for (const Item& it : a)
                    skipWrong += !it.empty() && it.item == item;
            }
        }
    }
    out << skipped << " (table, item) pairs the search skips; items found in them: " << skipWrong << "\n";
    return diff || skipWrong ? 2 : 0;
}

static loot::SearchSpec searchSpec(const GameData& gd, char **a)
{
    loot::SearchSpec sp;
    sp.mc = gd.mc();
    sp.kind = atoi(a[0]);
    sp.item = strcmp(a[1], "-") ? gd.itemIndex(QString::fromLatin1(a[1])) : -1;
    sp.minCount = atoi(a[2]);
    sp.wholeStructure = atoi(a[3]) != 0;
    sp.radius = atoi(a[4]);
    sp.order = qEnvironmentVariableIntValue("LOOTTEST_ORDER");
    return sp;
}

// The terrain of the app (lootTerrain()): exact where the datapack generator
// has it; thread safe.
static loot::TerrainSource terrainSource(const char *path, int mc, uint32_t flags)
{
    dp::Request req;
    req.mc = mc;
    req.vanillaPath = QString::fromLocal8Bit(path);
    req.preset = (flags & AMPLIFIED) ? QStringLiteral("minecraft:amplified")
        : (flags & LARGE_BIOMES) ? QStringLiteral("minecraft:large_biomes") : QStringLiteral("minecraft:normal");
    dp::Report rep;
    std::shared_ptr<const dp::World> world = dp::World::load(req, &rep);
    return [world, mc, flags](uint64_t seed, bool *exact, loot::SolidFn *solid) -> loot::TerrainFn {
        const int dim = world ? world->dimension(QStringLiteral("minecraft:overworld")) : -1;
        auto sampler = dim >= 0 ? std::make_shared<dp::Sampler>(world, dim, seed) : nullptr;
        if (sampler && sampler->valid() && sampler->hasTerrain())
        {
            *exact = true;
            *solid = [sampler](int x, int y, int z) { return sampler->solidAt(x, y, z); };
            auto cache = std::make_shared<std::unordered_map<int64_t, int>>();
            return [sampler, cache](int x, int z) {
                const int64_t key = ((int64_t) x << 32) ^ (uint32_t) z;
                auto it = cache->find(key);
                if (it != cache->end())
                    return it->second;
                const int h = sampler->surfaceHeight(x, z, dp::HEIGHT_SURFACE);
                const int v = h == dp::NO_HEIGHT ? -64 : h + 1;
                cache->emplace(key, v);
                return v;
            };
        }
        *exact = false;
        *solid = loot::SolidFn();
        auto g = std::make_shared<Generator>();
        setupGenerator(g.get(), mc, flags);
        applySeed(g.get(), DIM_OVERWORLD, seed);
        return [g, seed](int x, int z) {
            return std::max(63, getTerrainHeightAt(&g->bn, getThreadTerrainNoise(seed), x, z));
        };
    };
}

static int cmdSearchCheck(const char *path, const char *version, char **a, int nFam, int nSis, uint32_t flags)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    loot::SearchSpec sp = searchSpec(*gd, a);
    sp.genFlags = flags;
    const loot::TerrainSource terrain = terrainSource(path, gd->mc(), flags);
    loot::SeedSearch search(gd, sp, terrain);
    // the reference: seed by seed, every table evaluated
    loot::SearchSpec refSpec = sp;
    refSpec.noSkip = true;
    loot::SeedSearch reference(gd, refSpec, terrain);
    out << "kind " << kindName(sp.kind) << ": " << (search.byFamily() ? "by families" : "seed by seed")
        << (search.depthPrefilter() ? ", depth prefilter" : "") << "\n";
    out.flush();
    loot::SeedChecker check(search);
    check.checkDepth = true;
    loot::SeedChecker direct(reference);
    auto key = [](const loot::SearchHit& h) {
        return std::make_tuple(h.seed, h.x, h.z, h.value, h.exact);
    };
    typedef decltype(key(loot::SearchHit())) Key;
    long seeds = 0, hits = 0, inexact = 0, different = 0, planBad = 0;
    QString report;
    uint64_t rnd = 0x5DEECE66DULL ^ (uint64_t) nFam * 31;
    std::vector<uint64_t> lows;
    for (int f = 0; f < nFam; f++)
    {
        rnd = rnd * 6364136223846793005ULL + 1442695040888963407ULL;
        const uint64_t low = (rnd >> 11) & ((1ULL << 48) - 1);
        lows.push_back(low);
        for (int k = 0; k < nSis; k++)
        {
            // sisters 0, 0xffff, 0x8000, then spread over both halves
            const uint64_t top = k == 0 ? 0 : k == 1 ? 0xffff : k == 2 ? 0x8000
                : (uint64_t) ((k * 40503u) & 0xffff);
            const uint64_t seed = (top << 48) | low;
            std::vector<loot::SearchHit> fam, ref;
            check.checkIndices(loot::searchIndexOf(seed), 1, &fam);
            direct.checkSeed(seed, &ref);
            planBad += check.verifyFamily(seed, &report);
            std::vector<Key> x, y;
            for (const auto& h : fam)
                x.push_back(key(h));
            for (const auto& h : ref)
                y.push_back(key(h));
            std::sort(x.begin(), x.end());
            std::sort(y.begin(), y.end());
            seeds++;
            hits += (long) ref.size();
            for (const auto& h : ref)
                inexact += !h.exact;
            if (x != y)
            {
                if (different < 10)
                {
                    out << "  different: seed " << (qint64) seed << ": family";
                    for (const auto& h : fam)
                        out << " (" << h.x << "," << h.z << " " << h.value << (h.exact ? "" : "~") << ")";
                    out << "; seed by seed";
                    for (const auto& h : ref)
                        out << " (" << h.x << "," << h.z << " " << h.value << (h.exact ? "" : "~") << ")";
                    out << "\n";
                }
                different++;
            }
        }
        out.flush();
    }
    out << report;
    out << seeds << " seeds, " << hits << " hits (" << inexact << " estimates), " << different
        << " seeds with other hits; plans: " << check.containersChecked << " structures compared, "
        << planBad << " differences";
    if (search.depthPrefilter())
        out << "; depth prefilter: " << check.depthChecked << " candidates, " << check.depthDifferent << " wrong";
    out << "\n";
    out.flush();
    long batchDifferent = 0;
    if (qEnvironmentVariableIntValue("LOOTTEST_FAMILIES") > 0)
    {   // whole families on 12 threads as the app searches them, stopped and
        // resumed twice, against the reference seed by seed
        const int families = qEnvironmentVariableIntValue("LOOTTEST_FAMILIES");
        const uint64_t first = (lows[0] & 0xffffffffffULL) << 16, end = first + (uint64_t) families * 65536;
        loot::SearchRunner runner(search);
        runner.start(first, 12, 0, end);
        std::vector<loot::SearchHit> fam;
        for (int stops = 0; !runner.finished(); )
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(stops < 2 ? 700 : 100));
            if (stops < 2 && !runner.finished())
            {   // a stop in the middle of batches and plans
                runner.stop();
                stops++;
                runner.resume(12);
            }
            uint64_t found;
            for (const auto& h : runner.takeHits(&found))
                fam.push_back(h);
        }
        runner.stop();
        uint64_t found;
        for (const auto& h : runner.takeHits(&found))
            fam.push_back(h);
        std::vector<std::vector<loot::SearchHit>> parts(12);
        std::vector<std::thread> th;
        for (int t = 0; t < 12; t++)
            th.emplace_back([&, t]() {
                loot::SeedChecker c(reference);
                for (uint64_t i = first + (uint64_t) t; i < end; i += 12)
                    c.checkSeed(loot::searchSeedAt(i), &parts[(size_t) t]);
            });
        for (auto& x : th)
            x.join();
        std::vector<Key> x, y;
        for (const auto& h : fam)
            x.push_back(key(h));
        for (const auto& p : parts)
            for (const auto& h : p)
                y.push_back(key(h));
        std::sort(x.begin(), x.end());
        std::sort(y.begin(), y.end());
        const long dup = long(x.size()) - long(std::unique(x.begin(), x.end()) - x.begin());
        x.erase(std::unique(x.begin(), x.end()), x.end());
        std::vector<Key> onlyFam, onlyRef;
        std::set_difference(x.begin(), x.end(), y.begin(), y.end(), std::back_inserter(onlyFam));
        std::set_difference(y.begin(), y.end(), x.begin(), x.end(), std::back_inserter(onlyRef));
        batchDifferent = long(onlyFam.size() + onlyRef.size()) + dup;
        out << families << " whole families on 12 threads (stopped twice): " << (end - first) << " seeds, "
            << y.size() << " hits seed by seed; only in the family search " << onlyFam.size()
            << ", only seed by seed " << onlyRef.size() << ", twice " << dup << "\n";
    }
    return different || planBad || check.depthDifferent || batchDifferent ? 2 : 0;
}

static int cmdSearchBench(const char *path, const char *version, char **a, double secs, int threads, bool direct)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    loot::SearchSpec sp = searchSpec(*gd, a);
    loot::SeedSearch search(gd, sp, terrainSource(path, gd->mc(), 0));
    QElapsedTimer t;
    uint64_t done = 0;
    long hitCount = 0;
    if (direct)
    {   // seed by seed, consecutive seeds
        const int batch = sp.kind == STRUCT_END_CITY || sp.kind == STRUCT_STRONGHOLD ? 16 : 2;
        std::atomic<uint64_t> next{0x5eed5eed12345ULL}, n{0};
        std::atomic<long> h{0};
        std::atomic_bool quit{false};
        std::vector<std::thread> th;
        t.start();
        for (int i = 0; i < threads; i++)
            th.emplace_back([&]() {
                loot::SeedChecker check(search);
                std::vector<loot::SearchHit> hits;
                while (!quit)
                {
                    const uint64_t base = next.fetch_add((uint64_t) batch);
                    for (int k = 0; k < batch; k++)
                        check.checkSeed(base + (uint64_t) k, &hits);
                    n += (uint64_t) batch;
                    h += (long) hits.size();
                    hits.clear();
                }
            });
        while (t.nsecsElapsed() < secs * 1e9)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        quit = true;
        for (auto& x : th)
            x.join();
        done = n;
        hitCount = h;
    }
    else
    {   // as the app: the runner
        loot::SearchRunner runner(search);
        t.start();
        runner.start(loot::searchIndexOf(0x5eed5eed12345ULL), threads, 500);
        while (t.nsecsElapsed() < secs * 1e9)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            uint64_t found;
            runner.takeHits(&found);
            hitCount += (long) found;
        }
        QElapsedTimer s;
        s.start();
        runner.stop();
        uint64_t found;
        runner.takeHits(&found);
        hitCount += (long) found;
        done = runner.checked();
        out << "stop took " << (s.nsecsElapsed() / 1e6) << " ms\n";
    }
    const double el = t.nsecsElapsed() / 1e9;
    out << (direct ? "direct" : search.byFamily() ? "family" : "seed by seed") << " kind " << sp.kind << ": "
        << (qulonglong) done << " seeds in " << QString::number(el, 'f', 1) << " s = "
        << QString::number(done / el, 'f', 0) << " seeds/s, " << hitCount << " hits\n";
    return 0;
}

// The hits of the family search for the seeds start .. start + count - 1,
// sorted (to compare with older builds)
static int cmdSearchDump(const char *path, const char *version, char **a, uint64_t start, long count)
{
    auto gd = loadData(path, version);
    if (!gd)
        return 1;
    loot::SearchSpec sp = searchSpec(*gd, a);
    loot::SeedSearch search(gd, sp, terrainSource(path, gd->mc(), 0));
    loot::SeedChecker check(search);
    std::vector<loot::SearchHit> hits;
    for (long i = 0; i < count; i++)
        check.checkIndices(loot::searchIndexOf(start + (uint64_t) i), 1, &hits);
    std::vector<std::string> lines;
    for (const loot::SearchHit& h : hits)
    {
        char b[200];
        snprintf(b, sizeof(b), "%llu %d %d %d %d", (unsigned long long) h.seed, h.x, h.z, h.value, (int) h.exact);
        lines.push_back(b);
    }
    std::sort(lines.begin(), lines.end());
    for (const auto& l : lines)
        printf("%s\n", l.c_str());
    return 0;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 5 && !strcmp(argv[1], "contents"))
        return cmdContents(argv[2], argv[3], argv[4]);
    if (argc == 5 && !strcmp(argv[1], "pieces"))
        return cmdPieces(argv[2], argv[3], argv[4]);
    if (argc == 5 && !strcmp(argv[1], "chests"))
        return cmdChests(argv[2], argv[3], argv[4]);
    if (argc == 6 && !strcmp(argv[1], "show"))
        return cmdShow(argv[2], argv[3], argv[4], argv[5]);
    if (argc == 8 && !strcmp(argv[1], "near"))
        return cmdNear(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
    if (argc == 6 && !strcmp(argv[1], "bench"))
        return cmdBench(argv[2], argv[3], argv[4], argv[5]);
    if (argc == 5 && !strcmp(argv[1], "evalcheck"))
        return cmdEvalCheck(argv[2], argv[3], argv[4]);
    if ((argc == 11 || argc == 12) && !strcmp(argv[1], "searchcheck"))
        return cmdSearchCheck(argv[2], argv[3], argv + 4, atoi(argv[9]), atoi(argv[10]),
            argc == 12 ? (uint32_t) atoi(argv[11]) : 0);
    if (argc == 11 && !strcmp(argv[1], "searchdump"))
        return cmdSearchDump(argv[2], argv[3], argv + 4, strtoull(argv[9], nullptr, 0), atol(argv[10]));
    if (argc >= 10 && argc <= 12 && !strcmp(argv[1], "searchbench"))
        return cmdSearchBench(argv[2], argv[3], argv + 4, atof(argv[9]), argc >= 11 ? atoi(argv[10]) : 12,
            argc == 12 && !strcmp(argv[11], "direct"));
    fprintf(stderr, "usage: see the comment at the top of loottest.cpp\n");
    return 1;
}

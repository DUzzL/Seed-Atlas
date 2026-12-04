// The seed search of the loot tool (lootsearch.h).

#include "lootsearch.h"
#include "lootinternal.h"
#include "lootworld.h"

extern "C" {
#include "biomenoise.h"
#include "finders.h"
#include "generator.h"
#include "strongholds.h"
}

#include <QElapsedTimer>

#include <algorithm>
#include <deque>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

namespace loot
{

using namespace detail;

namespace
{

int kindDim(int kind)
{
    switch (kind)
    {
    case STRUCT_END_CITY:
        return DIM_END;
    case STRUCT_FORTRESS:
    case STRUCT_BASTION:
    case STRUCT_RUINED_PORTAL_NETHER:
        return DIM_NETHER;
    }
    return DIM_OVERWORLD;
}

bool structureConfig(int stype, int mc, StructureConfig *sc)
{
#if STRUCT_CONFIG_OVERRIDE
    return getStructureConfig_override(stype, mc, sc);
#else
    return getStructureConfig(stype, mc, sc);
#endif
}

// How a kind is searched by families (lootsearch.h). Every kind listed
// here was checked: its position, layout and container draws come from
// randoms of the lower 48 bits, the decoration of its containers draws a
// number of values that does not depend on the values (else the plan
// replays the decoration per seed), and the order of the draws in a
// chunk follows from the layout alone.
enum FamilyMode
{
    NO_FAMILY,
    // Nether and End: the biomes and the End terrain take the lower 48 bits
    // too (legacy random sources), so whether the structure generates is
    // part of the plan; per seed only the loot.
    FAMILY_ALL,
    // Overworld: the biome test per seed
    FAMILY_BIOME,
};

FamilyMode familyMode(int kind)
{
    switch (kind)
    {
    case STRUCT_END_CITY:
    case STRUCT_BASTION:
    case STRUCT_FORTRESS:
    case STRUCT_RUINED_PORTAL_NETHER:
        return FAMILY_ALL;
    case STRUCT_ANCIENT_CITY:
    case STRUCT_TRIAL_CHAMBERS:
    case STRUCT_MANSION:
    case STRUCT_IGLOO:
    case STRUCT_BURIED_TREASURE:
    case STRUCT_DESERT_PYRAMID:
    case STRUCT_JUNGLE_TEMPLE:
        return FAMILY_BIOME;
    }
    return NO_FAMILY;
}

int countIn(const std::vector<Item>& items, int item)
{
    int n = 0;
    for (const Item& it : items)
    {
        if (it.empty())
            continue;
        if (item < 0)
            n = std::max(n, int(it.enchants.size()));
        else if (it.item == item)
            n += it.count;
    }
    return n;
}

bool funcsEnchant(const Funcs& fs)
{
    for (const Func& f : fs)
    {
        switch (f.kind)
        {
        case Func::ENCHANT_WITH_LEVELS:
        case Func::ENCHANT_RANDOMLY:
        case Func::SET_ENCHANTMENTS:
        case Func::BAD:
            return true;
        case Func::FILTERED:
            if (funcsEnchant(f.pass) || funcsEnchant(f.fail))
                return true;
            break;
        case Func::SEQUENCE:
            if (funcsEnchant(f.seq))
                return true;
            break;
        default:
            break;
        }
    }
    return false;
}

// whether a table (with the tables it uses) has a function that enchants
bool tableEnchants(const Table& t, std::vector<const Table*>& seen)
{
    if (std::find(seen.begin(), seen.end(), &t) != seen.end())
        return false;
    seen.push_back(&t);
    std::function<bool(const Entry&)> entry = [&](const Entry& e) {
        if (funcsEnchant(e.funcs))
            return true;
        for (const Entry& c : e.children)
            if (entry(c))
                return true;
        for (const Table *n : e.tables)
            if (tableEnchants(*n, seen))
                return true;
        return e.inlineTable && tableEnchants(*e.inlineTable, seen);
    };
    if (funcsEnchant(t.funcs))
        return true;
    for (const loot::Pool& p : t.pools)
    {
        if (funcsEnchant(p.funcs))
            return true;
        for (const Entry& e : p.entries)
            if (entry(e))
                return true;
    }
    return false;
}

// A structure of a family plan
struct PlanStructure
{
    int x = 0, z = 0;
    // the containers in the order of the analysis (sortChests)
    std::vector<int> table;
    std::vector<char> exact;
    // per chunk the draws: (64-bit output number, container)
    struct Chunk { int cx, cz; std::vector<std::pair<int, int>> draws; };
    std::vector<Chunk> chunks;
    bool replay = false;        // the draws are not fixed: decorate per seed
    // the 1:4 position of the biome test (depth prefilter)
    int bx = 0, by = 0, bz = 0;
};

struct Plan
{
    std::vector<PlanStructure> list;
};

// A plan being built by the threads that need it
struct PlanBuild
{
    int r0 = 0, rows = 0;
    std::atomic<int> next{0};           // the next row to take
    std::atomic<bool> ready{false}, aborted{false};
    std::mutex mutex;                   // the rest
    std::condition_variable cv;
    int finished = 0;
    std::vector<std::vector<PlanStructure>> parts;
    std::shared_ptr<const Plan> plan;
};

} // namespace

struct SeedSearch::Private
{
    std::shared_ptr<const GameData> gd;
    SearchSpec spec;
    TerrainSource terrain;
    FamilyMode mode = NO_FAMILY;
    int stype = -1;
    QString fixedId;
    int decoIndex = 0, decoStep = 0;
    bool prefilter = false;
    int64_t depthFloor = 0;
    // per table: whether it can give what the search counts
    std::vector<char> counts;

    std::mutex mutex;
    std::map<uint64_t, std::shared_ptr<PlanBuild>> plans;
    std::deque<uint64_t> planOrder;
};

SeedSearch::SeedSearch(std::shared_ptr<const GameData> gd, const SearchSpec& spec, TerrainSource terrain)
    : d(new Private)
{
    d->gd = std::move(gd);
    d->spec = spec;
    d->terrain = std::move(terrain);
    d->stype = structureTypeOfKind(spec.kind);
    d->fixedId = fixedStructureId(spec.kind);
    StructureConfig sc;
    d->mode = familyMode(spec.kind);
    if (d->stype < 0 || !structureConfig(d->stype, spec.mc, &sc) || d->fixedId.isEmpty() ||
        !d->gd->structureFeature(d->fixedId, &d->decoIndex, &d->decoStep))
        d->mode = NO_FAMILY;
    if (d->mode == FAMILY_BIOME && (d->stype == Ancient_City || d->stype == Trial_Chambers))
    {   // the biomes of the structure need a depth of at least ... (see getBiomeDepthFloor())
        uint64_t set[4] = {0, 0, 0, 0};
        for (int id = 0; id < 256; id++)
            if (isViableFeatureBiome(spec.mc, d->stype, id))
                set[id >> 6] |= 1ULL << (id & 63);
        d->prefilter = getBiomeDepthFloor(spec.mc, set, &d->depthFloor) != 0;
    }
    const GameData::Private *gp = d->gd->priv();
    d->counts.assign(gp->tables.size(), 1);
    for (size_t t = 0; t < gp->tables.size(); t++)
    {
        if (spec.item >= 0)
        {
            const std::vector<int> items = d->gd->tableItems(int(t));
            d->counts[t] = std::find(items.begin(), items.end(), spec.item) != items.end();
        }
        else
        {
            std::vector<const Table*> seen;
            d->counts[t] = tableEnchants(*gp->tables[t], seen);
        }
        if (spec.noSkip)
            d->counts[t] = 1;
    }
}

SeedSearch::~SeedSearch() = default;

const SearchSpec& SeedSearch::spec() const { return d->spec; }
const GameData& SeedSearch::data() const { return *d->gd; }
bool SeedSearch::byFamily() const { return d->mode != NO_FAMILY; }
bool SeedSearch::depthPrefilter() const { return d->prefilter; }

struct SeedChecker::State
{
    SeedSearch::Private *s;
    const std::atomic_bool *quit = nullptr;
    Generator g;        // seeded per seed (direct way, biome tests)
    Generator gPlan;    // plans
    Generator gDepth;   // the depth prefilter: only the noises it needs
    SurfaceNoise sn;
    std::vector<Chest> chests;
    std::vector<Item> items;
    std::unique_ptr<Stronghold> sh;
    // judging
    std::vector<int64_t> seeds;
    std::vector<int> tableTmp;
    std::vector<char> exactTmp;
    // Overworld kinds: the loot before the biome test? Which one is faster
    // depends on the condition (how many tables can hold the item, how often
    // a structure has it); every thread measures both now and then.
    bool lootFirst = false;
    double nsPerSeed[2] = {0, 0};   // measured: biome first, loot first
    long seedsSinceMeasure = -1;    // -1: not measured yet

    bool stopped() const { return quit && quit->load(std::memory_order_relaxed); }

    // Whether the containers meet the condition; the value found and
    // whether the hit is exact. @lootSeeds: their loot seeds.
    bool judge(const int *table, const char *exact, const int64_t *lootSeeds, size_t n, int *value, bool *ex)
    {
        const SearchSpec& sp = s->spec;
        const GameData& gd = *s->gd;
        int total = 0;
        bool hit = false;
        *ex = true;
        for (size_t i = 0; i < n; i++)
        {
            int v = 0;
            if (table[i] >= 0 && s->counts[(size_t) table[i]])
            {
                gd.generate(table[i], lootSeeds[i], &items, nullptr);
                v = countIn(items, sp.item);
            }
            total = sp.item < 0 ? std::max(total, v) : total + v;
            if (sp.wholeStructure)
                *ex &= exact[i] || v == 0;
            else if (v >= sp.minCount && !hit)
            {
                hit = true;
                *value = v;
                *ex = exact[i];
            }
        }
        if (sp.wholeStructure)
        {
            hit = total >= sp.minCount;
            *value = total;
        }
        return hit;
    }

    bool judgeChests(int *value, bool *ex)
    {
        tableTmp.clear();
        exactTmp.clear();
        seeds.clear();
        for (const Chest& c : chests)
        {
            tableTmp.push_back(s->gd->tableIndex(c.table));
            exactTmp.push_back(c.exact);
            seeds.push_back(c.lootSeed);
        }
        return judge(tableTmp.data(), exactTmp.data(), seeds.data(), chests.size(), value, ex);
    }

    uint64_t gPlanLow = UINT64_MAX;     // the family gPlan is seeded for (Nether, End)
    bool planRow(uint64_t low, int rx, std::vector<PlanStructure> *out);
    std::shared_ptr<const Plan> planOf(uint64_t low);

    // One seed of a family: what it needs of the noises is set up on demand.
    struct Sister
    {
        uint64_t seed;
        bool partReady = false, fullReady = false, abReady = false;
        uint64_t a = 0, b = 0;
    };
    bool viable(Sister& sis, const PlanStructure& ps, SeedChecker *owner);
    void lootSeeds(Sister& sis, const PlanStructure& ps);
    bool loot(Sister& sis, const PlanStructure& ps, int *value, bool *exact);
    // false if stopped
    bool checkSister(const Plan& plan, uint64_t seed, std::vector<SearchHit> *hits, SeedChecker *owner);
};

SeedChecker::SeedChecker(SeedSearch& search) : st(new State)
{
    st->s = search.priv();
    st->sh.reset(new Stronghold);
    setupGenerator(&st->g, st->s->spec.mc, st->s->spec.genFlags);
    setupGenerator(&st->gPlan, st->s->spec.mc, st->s->spec.genFlags);
    setupGenerator(&st->gDepth, st->s->spec.mc, st->s->spec.genFlags);
}

SeedChecker::~SeedChecker() = default;

void SeedChecker::setQuit(const std::atomic_bool *quit)
{
    st->quit = quit;
}

//------------------------------------------------------------------------------
// Seed by seed

bool SeedChecker::checkSeed(uint64_t seed, std::vector<SearchHit> *hits)
{
    State& S = *st;
    const SearchSpec& s = S.s->spec;
    const GameData& gd = *S.s->gd;
    QString err;
    std::vector<SearchHit> found;   // given out only for a whole seed
    auto record = [&](int kind, int x, int z, int value, bool exact) {
        found.push_back(SearchHit{seed, kind, x, z, value, exact});
    };
    if (s.kind == STRUCT_END_CITY)
    {
        StructureConfig sc;
        if (!structureConfig(End_City, s.mc, &sc))
            return true;
        const int reg = sc.regionSize * 16;
        const int r0 = floordiv(-s.radius, reg) - 1, r1 = floordiv(s.radius, reg) + 1;
        bool endReady = false;
        for (int rx = r0; rx <= r1; rx++)
        {
            if (S.stopped())
                return false;
            for (int rz = r0; rz <= r1; rz++)
            {
                Pos p;
                if (!getStructurePos(End_City, s.mc, seed, rx, rz, &p))
                    continue;
                if (double(p.x) * p.x + double(p.z) * p.z > double(s.radius) * s.radius)
                    continue;
                // the loot first: it is cheaper than the terrain test
                if (!endCityChests(gd, seed, p.x >> 4, p.z >> 4, 0, &S.chests, nullptr, &err))
                    continue;
                int value;
                bool exact;
                if (!S.judgeChests(&value, &exact))
                    continue;
                if (!endReady)
                {
                    applySeed(&S.g, DIM_END, seed);
                    initSurfaceNoise(&S.sn, DIM_END, seed);
                    endReady = true;
                }
                if (isViableStructurePos(End_City, &S.g, p.x, p.z, 0) &&
                    isViableEndCityTerrain(&S.g, &S.sn, p.x, p.z))
                    record(STRUCT_END_CITY, p.x, p.z, value, exact);
            }
        }
    }
    else if (s.kind != STRUCT_STRONGHOLD)
    {
        const int stype = structureTypeOfKind(s.kind);
        StructureConfig sc;
        if (stype < 0 || !structureConfig(stype, s.mc, &sc))
            return true;
        const int reg = sc.regionSize * 16;
        const int r0 = floordiv(-s.radius, reg) - 1, r1 = floordiv(s.radius, reg) + 1;
        TerrainFn terrain;
        SolidFn solid;
        bool terrainExact = false;
        const QString fixedId = fixedStructureId(s.kind);
        const bool cheap = !fixedId.isEmpty() && s.kind != STRUCT_BASTION && s.kind != STRUCT_ANCIENT_CITY &&
            s.kind != STRUCT_TRIAL_CHAMBERS && s.kind != STRUCT_OUTPOST;
        bool seeded = false;
        for (int rx = r0; rx <= r1; rx++)
        {
            for (int rz = r0; rz <= r1; rz++)
            {
                if (S.stopped())
                    return false;
                Pos p;
                if (!getStructurePos(stype, s.mc, seed, rx, rz, &p))
                    continue;
                if (double(p.x) * p.x + double(p.z) * p.z > double(s.radius) * s.radius)
                    continue;
                if (!terrain && S.s->terrain && (s.kind == STRUCT_VILLAGE || s.kind == STRUCT_OUTPOST ||
                                                 s.kind == STRUCT_ABANDONED_CAMP || s.kind == STRUCT_MINESHAFT))
                    terrain = S.s->terrain(seed, &terrainExact, &solid);
                // Structures without a variant and without a costly layout: the
                // loot first, the biome test only for a hit
                int value;
                bool exact;
                if (cheap)
                {
                    if (!startChests(gd, seed, fixedId, p.x >> 4, p.z >> 4, 0, &S.chests, &err) ||
                        !S.judgeChests(&value, &exact))
                        continue;
                }
                if (!seeded)
                    applySeed(&S.g, kindDim(s.kind), seed);
                seeded = true;
                StructureLoot sl;
                if (!structureLoot(gd, seed, s.genFlags, s.kind, p.x, p.z, &sl, terrain, terrainExact, &S.g, false,
                        s.kind == STRUCT_MINESHAFT ? solid : SolidFn()))
                    continue;
                S.chests = std::move(sl.chests);
                if (S.judgeChests(&value, &exact))
                    record(s.kind, p.x, p.z, value, exact);
            }
        }
    }
    else
    {
        applySeed(&S.g, DIM_OVERWORLD, seed);
        StrongholdIter it;
        initFirstStronghold(&it, s.mc, seed);
        for (int i = 0; i < s.strongholdCount; i++)
        {
            if (S.stopped())
                return false;
            const int more = nextStronghold(&it, &S.g);
            int value;
            bool exact;
            if (strongholdChests(gd, seed, it.pos.x >> 4, it.pos.z >> 4, &S.chests, &err) &&
                S.judgeChests(&value, &exact))
                record(STRUCT_STRONGHOLD, it.pos.x, it.pos.z, value, exact);
            if (more <= 0)
                break;
        }
    }
    hits->insert(hits->end(), found.begin(), found.end());
    return true;
}

//------------------------------------------------------------------------------
// By families

// The structures of one row of regions (rx) of a family's plan. False if stopped.
bool SeedChecker::State::planRow(uint64_t low, int rx, std::vector<PlanStructure> *out)
{
    const SearchSpec& sp = s->spec;
    const GameData& gd = *s->gd;
    StructureConfig sc;
    if (!structureConfig(s->stype, sp.mc, &sc))
        return true;
    const int reg = sc.regionSize * 16;
    const int r0 = floordiv(-sp.radius, reg) - 1, r1 = floordiv(sp.radius, reg) + 1;
    QString err;
    std::vector<Chest> list;
    for (int rz = r0; rz <= r1; rz++)
    {
        if (stopped())
            return false;
        Pos p;
        if (!getStructurePos(s->stype, sp.mc, low, rx, rz, &p))
            continue;
        if (double(p.x) * p.x + double(p.z) * p.z > double(sp.radius) * sp.radius)
            continue;
        PlanStructure ps;
        ps.x = p.x;
        ps.z = p.z;
        if (s->mode == FAMILY_ALL)
        {   // whether it generates is the same for the whole family
            if (gPlanLow != low)
                applySeed(&gPlan, kindDim(sp.kind), low);
            gPlanLow = low;
            StructureLoot sl;
            if (!structureLoot(gd, low, sp.genFlags, sp.kind, p.x, p.z, &sl, TerrainFn(), false, &gPlan, false))
                continue;
            list = std::move(sl.chests);
        }
        else
        {
            if (!startChests(gd, low, s->fixedId, p.x >> 4, p.z >> 4, 0, &list, &err))
                continue;   // as structureLoot(): no containers known
            if (s->prefilter)
            {   // where isViableStructurePos() takes the biome of a jigsaw structure
                StructureVariant sv;
                getVariant(&sv, s->stype, sp.mc, low, p.x, p.z, -1);
                const int64_t chunkX = p.x >> 4, chunkZ = p.z >> 4;
                ps.bx = (int) ((chunkX * 32 + 2 * sv.x + sv.sx - 1) / 2 >> 2);
                ps.bz = (int) ((chunkZ * 32 + 2 * sv.z + sv.sz - 1) / 2 >> 2);
                ps.by = sv.y >> 2;
            }
        }
        std::map<std::pair<int, int>, size_t> chunkOf;
        for (size_t i = 0; i < list.size(); i++)
        {
            const Chest& c = list[i];
            ps.table.push_back(gd.tableIndex(c.table));
            ps.exact.push_back(c.exact);
            if (c.draw < 0)
                ps.replay = true;
            const auto key = std::make_pair(c.drawX, c.drawZ);
            auto it = chunkOf.find(key);
            if (it == chunkOf.end())
            {
                it = chunkOf.emplace(key, ps.chunks.size()).first;
                ps.chunks.push_back(PlanStructure::Chunk{c.drawX, c.drawZ, {}});
            }
            ps.chunks[it->second].draws.push_back(std::make_pair(c.draw, int(i)));
        }
        for (PlanStructure::Chunk& ch : ps.chunks)
            std::sort(ch.draws.begin(), ch.draws.end());
        out->push_back(std::move(ps));
    }
    return true;
}

// The plan of a family. The threads that need it build it together, a row
// of regions each at a time; null if stopped (then it is built anew).
std::shared_ptr<const Plan> SeedChecker::State::planOf(uint64_t low)
{
    std::shared_ptr<PlanBuild> build;
    {
        std::lock_guard<std::mutex> lock(s->mutex);
        auto it = s->plans.find(low);
        if (it != s->plans.end())
            build = it->second;
        else
        {
            build = std::make_shared<PlanBuild>();
            StructureConfig sc;
            const SearchSpec& sp = s->spec;
            const int reg = structureConfig(s->stype, sp.mc, &sc) ? sc.regionSize * 16 : 1;
            build->r0 = floordiv(-sp.radius, reg) - 1;
            build->rows = floordiv(sp.radius, reg) + 1 - build->r0 + 1;
            build->parts.resize((size_t) build->rows);
            s->plans.emplace(low, build);
            s->planOrder.push_back(low);
            // the threads work on one or two families at a time
            while (s->planOrder.size() > 8)
            {
                s->plans.erase(s->planOrder.front());
                s->planOrder.pop_front();
            }
        }
    }
    if (build->ready)
        return build->plan;
    for (;;)
    {
        const int row = build->next++;
        if (row >= build->rows)
            break;
        std::vector<PlanStructure> part;
        if (!planRow(low, build->r0 + row, &part))
        {   // stopped: this build stays unfinished, a new one starts later
            build->aborted = true;
            std::lock_guard<std::mutex> lock(s->mutex);
            auto it = s->plans.find(low);
            if (it != s->plans.end() && it->second == build)
            {
                s->plans.erase(it);
                s->planOrder.erase(std::remove(s->planOrder.begin(), s->planOrder.end(), low), s->planOrder.end());
            }
            build->cv.notify_all();
            return nullptr;
        }
        std::unique_lock<std::mutex> lock(build->mutex);
        build->parts[(size_t) row] = std::move(part);
        if (++build->finished == build->rows)
        {   // in the order of the regions, as seed by seed
            auto plan = std::make_shared<Plan>();
            for (auto& p : build->parts)
                for (PlanStructure& ps : p)
                    plan->list.push_back(std::move(ps));
            build->parts.clear();
            build->plan = plan;
            build->ready = true;
            build->cv.notify_all();
        }
    }
    std::unique_lock<std::mutex> lock(build->mutex);
    while (!build->ready)
    {
        if (build->aborted || stopped())
            return nullptr;
        build->cv.wait_for(lock, std::chrono::milliseconds(20));
    }
    return build->plan;
}

bool SeedChecker::State::viable(Sister& sis, const PlanStructure& ps, SeedChecker *owner)
{
    if (s->mode != FAMILY_BIOME)
        return true;
    const SearchSpec& sp = s->spec;
    const uint32_t partMask = (1u << NP_SHIFT) | (1u << NP_CONTINENTALNESS) | (1u << NP_EROSION) | (1u << NP_WEIRDNESS);
    const int large = (sp.genFlags & LARGE_BIOMES) != 0;
    int64_t depth = 0;
    if (s->prefilter)
    {   // the biomes of the structure need this depth
        if (!sis.partReady)
            setBiomeSeedParts(&gDepth.bn, sis.seed, large, partMask);
        sis.partReady = true;
        depth = sampleBiomeNoiseDepth(&gDepth.bn, ps.bx, ps.by, ps.bz, 0);
        if (depth < s->depthFloor && !owner->checkDepth)
            return false;
    }
    // the generator of the biome test: with the prefilter, the noises it
    // has not set up yet (setBiomeSeedParts() then equals applySeed())
    Generator& gb = s->prefilter ? gDepth : g;
    if (!sis.fullReady)
    {
        if (s->prefilter)
        {
            setBiomeSeedParts(&gDepth.bn, sis.seed, large, ((1u << NP_MAX) - 1) & ~partMask);
            gDepth.dim = DIM_OVERWORLD;
            gDepth.seed = sis.seed;
            gDepth.sha = getVoronoiSHA(sis.seed);
            if (owner->checkDepth)
                applySeed(&g, DIM_OVERWORLD, sis.seed);
        }
        else
            applySeed(&g, DIM_OVERWORLD, sis.seed);
    }
    sis.fullReady = true;
    const bool ok = isViableStructurePos(s->stype, &gb, ps.x, ps.z, 0) != 0;
    if (s->prefilter && owner->checkDepth)
    {   // tests: the depth of the lookup, nothing below the bound generates,
        // and the generator set up in parts gives the same answer
        int64_t np[NP_MAX];
        sampleBiomeNoise(&g.bn, np, ps.bx, ps.by, ps.bz, nullptr, 0);
        owner->depthChecked++;
        owner->depthDifferent += np[NP_DEPTH] != depth;
        owner->depthDifferent += ok != (isViableStructurePos(s->stype, &g, ps.x, ps.z, 0) != 0);
        if (depth < s->depthFloor)
        {
            owner->depthDifferent += ok;
            return false;
        }
    }
    return ok;
}

void SeedChecker::State::lootSeeds(Sister& sis, const PlanStructure& ps)
{
    if (!sis.abReady)
    {   // WorldgenRandom.setDecorationSeed
        Xoroshiro xr;
        xSetSeed(&xr, sis.seed);
        sis.a = xNextLongJ(&xr) | 1;
        sis.b = xNextLongJ(&xr) | 1;
        sis.abReady = true;
    }
    seeds.assign(ps.table.size(), 0);
    for (const PlanStructure::Chunk& ch : ps.chunks)
    {
        const uint64_t x = (uint64_t)(int64_t) ch.cx * 16, z = (uint64_t)(int64_t) ch.cz * 16;
        Xoroshiro xr;
        xSetSeed(&xr, ((x * sis.a + z * sis.b) ^ sis.seed) + (uint64_t) s->decoIndex + 10000ull * (uint64_t) s->decoStep);
        int drawn = 0;
        for (const auto& dc : ch.draws)
        {
            xSkipN(&xr, dc.first - drawn);
            seeds[(size_t) dc.second] = (int64_t) xNextLongJ(&xr);
            drawn = dc.first + 2;
        }
    }
}

bool SeedChecker::State::loot(Sister& sis, const PlanStructure& ps, int *value, bool *exact)
{
    if (ps.replay)
    {   // the containers of this seed
        QString err;
        if (!startChests(*s->gd, sis.seed, s->fixedId, ps.x >> 4, ps.z >> 4, 0, &chests, &err))
            return false;
        return judgeChests(value, exact);
    }
    lootSeeds(sis, ps);
    return judge(ps.table.data(), ps.exact.data(), seeds.data(), ps.table.size(), value, exact);
}

bool SeedChecker::State::checkSister(const Plan& plan, uint64_t seed, std::vector<SearchHit> *hits,
    SeedChecker *owner)
{
    Sister sis;
    sis.seed = seed;
    const size_t before = hits->size();
    size_t n = 0;
    for (const PlanStructure& ps : plan.list)
    {
        if ((++n & 255) == 0 && stopped())
        {   // a whole seed or nothing
            hits->resize(before);
            return false;
        }
        int value;
        bool exact;
        const bool hit = lootFirst ? loot(sis, ps, &value, &exact) && viable(sis, ps, owner)
                                   : viable(sis, ps, owner) && loot(sis, ps, &value, &exact);
        if (hit)
            hits->push_back(SearchHit{seed, s->spec.kind, ps.x, ps.z, value, exact});
    }
    return true;
}

int SeedChecker::checkIndices(uint64_t first, int count, std::vector<SearchHit> *hits)
{
    State& S = *st;
    if (S.s->mode == NO_FAMILY)
    {
        for (int i = 0; i < count; i++)
            if (!checkSeed(searchSeedAt(first + uint64_t(i)), hits))
                return i;
        return count;
    }
    // The order of loot and biome test: now and then the first seeds of a
    // batch try each order, the rest takes the faster one.
    const int order = S.s->spec.order;
    int measure = 0;
    if (S.s->mode == FAMILY_BIOME && order == 0 && count >= 32 &&
        (S.seedsSinceMeasure < 0 || S.seedsSinceMeasure >= 16384))
    {
        measure = std::min(64, count / 2);
        S.seedsSinceMeasure = 0;
    }
    if (order != 0)
        S.lootFirst = order == 2;
    std::shared_ptr<const Plan> plan;
    uint64_t planLow = 0;
    QElapsedTimer t;
    for (int i = 0; i < count; i++)
    {
        if (S.stopped())
            return i;
        const uint64_t seed = searchSeedAt(first + uint64_t(i));
        const uint64_t low = seed & ((1ULL << 48) - 1);
        if (!plan || low != planLow)
        {
            plan = S.planOf(low);
            if (!plan)
                return i;   // stopped
            planLow = low;
        }
        if (i < 2 * measure && i % measure == 0)
        {
            S.lootFirst = i == measure;
            t.start();
        }
        if (!S.checkSister(*plan, seed, hits, this))
            return i;
        if (i < 2 * measure && i % measure == measure - 1)
        {
            S.nsPerSeed[i / measure] = double(t.nsecsElapsed()) / measure;
            if (i == 2 * measure - 1)
                S.lootFirst = S.nsPerSeed[1] < S.nsPerSeed[0];
        }
    }
    if (S.seedsSinceMeasure >= 0)
        S.seedsSinceMeasure += count;
    return count;
}

long SeedChecker::verifyFamily(uint64_t seed, QString *report)
{
    State& S = *st;
    if (S.s->mode == NO_FAMILY)
        return 0;
    const SearchSpec& sp = S.s->spec;
    const GameData& gd = *S.s->gd;
    std::shared_ptr<const Plan> plan = S.planOf(seed & ((1ULL << 48) - 1));
    long bad = 0;
    auto note = [&](const QString& what) {
        bad++;
        if (report && report->count(QLatin1Char('\n')) < 20)
            *report += QStringLiteral("seed %1: %2\n").arg(qint64(seed)).arg(what);
    };
    // the structures of the seed itself, as the analysis finds them
    StructureConfig sc;
    structureConfig(S.s->stype, sp.mc, &sc);
    const int reg = sc.regionSize * 16;
    const int r0 = floordiv(-sp.radius, reg) - 1, r1 = floordiv(sp.radius, reg) + 1;
    std::map<std::pair<int, int>, StructureLoot> ref;
    for (int rx = r0; rx <= r1; rx++)
        for (int rz = r0; rz <= r1; rz++)
        {
            Pos p;
            if (!getStructurePos(S.s->stype, sp.mc, seed, rx, rz, &p) ||
                double(p.x) * p.x + double(p.z) * p.z > double(sp.radius) * sp.radius)
                continue;
            StructureLoot sl;
            if (structureLoot(gd, seed, sp.genFlags, sp.kind, p.x, p.z, &sl, TerrainFn(), false, nullptr, false))
                ref[std::make_pair(p.x, p.z)] = std::move(sl);
        }
    State::Sister sis;
    sis.seed = seed;
    size_t generated = 0;
    for (const PlanStructure& ps : plan->list)
    {
        const bool gen = S.viable(sis, ps, this);
        auto it = ref.find(std::make_pair(ps.x, ps.z));
        if (gen != (it != ref.end()))
        {
            note(QStringLiteral("structure at %1, %2 generates: family %3, analysis %4")
                .arg(ps.x).arg(ps.z).arg(gen).arg(it != ref.end()));
            continue;
        }
        if (!gen)
            continue;
        generated++;
        const std::vector<Chest>& want = it->second.chests;
        std::vector<int> table;
        std::vector<char> exact;
        std::vector<int64_t> got;
        if (ps.replay)
        {
            QString err;
            startChests(gd, seed, S.s->fixedId, ps.x >> 4, ps.z >> 4, 0, &S.chests, &err);
            for (const Chest& c : S.chests)
            {
                table.push_back(gd.tableIndex(c.table));
                exact.push_back(c.exact);
                got.push_back(c.lootSeed);
            }
        }
        else
        {
            S.lootSeeds(sis, ps);
            table = ps.table;
            exact = ps.exact;
            got = S.seeds;
        }
        bool same = got.size() == want.size();
        for (size_t i = 0; same && i < want.size(); i++)
            same = table[i] == gd.tableIndex(want[i].table) && got[i] == want[i].lootSeed &&
                bool(exact[i]) == want[i].exact;
        if (!same)
            note(QStringLiteral("containers of the structure at %1, %2 differ").arg(ps.x).arg(ps.z));
    }
    if (generated != ref.size())
        note(QStringLiteral("%1 structures generate, the family plan has %2").arg(ref.size()).arg(generated));
    containersChecked += long(generated);
    return bad;
}

//------------------------------------------------------------------------------
// Threads

struct SearchRunner::Private
{
    SeedSearch *search = nullptr;
    std::vector<std::thread> workers;
    std::atomic_bool quit{false};
    std::mutex mutex;           // the rest below
    uint64_t next = 0;          // the first index not handed out
    uint64_t end = UINT64_MAX;  // searches stop here (tests)
    // parts of batches a stop left unfinished: done first when the search goes on
    std::vector<std::pair<uint64_t, uint64_t>> pending;    // first, count
    int inFlight = 0;           // batches being searched
    std::atomic<uint64_t> done{0};
    std::vector<SearchHit> hits;
    uint64_t found = 0;
    size_t keep = 0;

    void work();
};

SearchRunner::SearchRunner(SeedSearch& search) : d(new Private)
{
    d->search = &search;
}

SearchRunner::~SearchRunner()
{
    stop();
}

void SearchRunner::start(uint64_t firstIndex, int threads, size_t keep, uint64_t endIndex)
{
    stop();
    d->next = firstIndex;
    d->end = endIndex;
    d->pending.clear();
    d->done = 0;
    d->hits.clear();
    d->found = 0;
    d->keep = keep;
    resume(threads);
}

void SearchRunner::resume(int threads)
{
    stop();
    d->quit = false;
    d->done = 0;
    for (int i = 0; i < std::max(1, threads); i++)
        d->workers.emplace_back([this]() { d->work(); });
}

void SearchRunner::stop()
{
    d->quit = true;
    for (std::thread& t : d->workers)
        t.join();
    d->workers.clear();
}

bool SearchRunner::running() const
{
    return !d->workers.empty();
}

bool SearchRunner::finished() const
{
    std::lock_guard<std::mutex> lock(d->mutex);
    return d->pending.empty() && d->next >= d->end && d->inFlight == 0;
}

uint64_t SearchRunner::resumeIndex() const
{
    std::lock_guard<std::mutex> lock(d->mutex);
    uint64_t r = d->next;
    for (const auto& p : d->pending)
        r = std::min(r, p.first);
    return r;
}

uint64_t SearchRunner::checked() const
{
    return d->done.load();
}

std::vector<SearchHit> SearchRunner::takeHits(uint64_t *found)
{
    std::lock_guard<std::mutex> lock(d->mutex);
    std::vector<SearchHit> out;
    out.swap(d->hits);
    *found = d->found;
    d->found = 0;
    return out;
}

void SearchRunner::Private::work()
{
    SeedChecker check(*search);
    check.setQuit(&quit);
    // batches of about 100 ms: a stop waits for a seed at most
    int batch = 1;
    std::vector<SearchHit> got;
    QElapsedTimer t;
    while (!quit)
    {
        uint64_t first;
        int count;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!pending.empty())
            {
                first = pending.back().first;
                const uint64_t n = std::min<uint64_t>(pending.back().second, uint64_t(batch));
                count = int(n);
                pending.back().first += n;
                pending.back().second -= n;
                if (pending.back().second == 0)
                    pending.pop_back();
            }
            else
            {
                if (next >= end)
                    return;
                first = next;
                count = int(std::min<uint64_t>(uint64_t(batch), end - next));
                next += uint64_t(count);
            }
            inFlight++;
        }
        t.start();
        const int n = check.checkIndices(first, count, &got);
        const qint64 ns = t.nsecsElapsed();
        done += uint64_t(n);
        std::lock_guard<std::mutex> lock(mutex);
        inFlight--;
        if (n < count)  // stopped: the rest is searched when the search goes on
            pending.push_back(std::make_pair(first + uint64_t(n), uint64_t(count - n)));
        found += got.size();
        hits.insert(hits.end(), got.begin(), got.end());
        got.clear();
        // loose conditions find millions: the best ones are kept
        if (keep && hits.size() > 4 * keep)
        {
            std::stable_sort(hits.begin(), hits.end(), [](const SearchHit& a, const SearchHit& b) {
                return a.value > b.value;
            });
            hits.resize(keep);
        }
        if (n == count)
        {
            const double scale = ns > 0 ? 1e8 / double(ns) : 4.0;
            batch = int(std::max(1.0, std::min({double(batch) * std::min(scale, 4.0), 4096.0})));
        }
    }
}

} // namespace loot

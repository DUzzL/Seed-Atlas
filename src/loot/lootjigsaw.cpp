// Jigsaw structures (bastions, ancient cities, trial chambers, pillager
// outposts, villages): the pieces as JigsawStructure.findGenerationPoint and
// JigsawPlacement.addPieces build them, and their containers.
//
// The pools, structure templates and processor lists come from the game
// files. The structure's random (WorldgenRandom with setLargeFeatureSeed)
// draws, in this order: the start height, the start piece's rotation and
// element, the shuffle of its jigsaws (with a start jigsaw name), then for
// every piece taken from the queue (highest placement priority first, then
// in order) its shuffled jigsaws and per jigsaw the shuffled pool, the
// shuffled rotations and the shuffled jigsaws of every candidate. A piece
// fits if its box lies in the free space it is placed in: the structure's
// space around the start, or the inside of its parent where it attaches
// inside the parent's box; placed boxes are cut out of that space.

#include "lootworld.h"

#include "biomes.h"

#include <QMutex>

#include <deque>
#include <unordered_map>

namespace loot
{
namespace detail
{

namespace
{

const int stepX[6] = {0, 0, 0, 0, -1, 1};
const int stepY[6] = {-1, 1, 0, 0, 0, 0};
const int stepZ[6] = {0, 0, -1, 1, 0, 0};

int opposite(int d)
{
    static const int o[6] = {DIR_UP, DIR_DOWN, DIR_SOUTH, DIR_NORTH, DIR_EAST, DIR_WEST};
    return o[d];
}

// Rotation.rotate(Direction): rot quarter turns clockwise
int rotateDir(int d, int rot)
{
    static const int cw[6] = {DIR_DOWN, DIR_UP, DIR_EAST, DIR_WEST, DIR_NORTH, DIR_SOUTH};
    for (int i = 0; i < (rot & 3); i++)
        d = cw[d];
    return d;
}

// A jigsaw of a placed element: position and orientation, the rest in its
// template (no strings copied: searches build these lists all the time)
struct J
{
    int x, y, z;
    const JigsawInfo *info;
    int front, top;
    const QString& name() const { return info->name; }
    const QString& target() const { return info->target; }
    const QString& pool() const { return info->pool; }
};

// the jigsaw of a feature element (FeaturePoolElement.getShuffledJigsawBlocks)
const JigsawInfo& featureJigsaw(bool named)
{
    static const JigsawInfo unnamedInfo = [] {
        JigsawInfo j;
        j.front = DIR_DOWN; j.top = DIR_SOUTH; j.rollable = true; j.hasName = false;
        j.name = QStringLiteral("minecraft:bottom");
        j.target = j.pool = QStringLiteral("minecraft:empty");
        return j;
    }();
    static const JigsawInfo namedInfo = [] {
        JigsawInfo j = unnamedInfo;
        j.hasName = true;
        return j;
    }();
    return named ? namedInfo : unnamedInfo;
}

// Util.shuffle
template <class T>
void shuffle(std::vector<T>& v, LegacyRng& r)
{
    for (int i = (int) v.size(); i > 1; i--)
        std::swap(v[(size_t) i - 1], v[(size_t) r.nextInt(i)]);
}

Box elementBox(const PoolElement& e, int x, int y, int z, int rot)
{
    switch (e.kind)
    {
    case PoolElement::SINGLE:
    {
        int ax, az, bx, bz;
        transform(0, 0, 0, rot, 0, 0, &ax, &az);
        transform(e.t->sx - 1, e.t->sz - 1, 0, rot, 0, 0, &bx, &bz);
        return Box{x + std::min(ax, bx), y, z + std::min(az, bz), x + std::max(ax, bx), y + e.t->sy - 1,
            z + std::max(az, bz)};
    }
    case PoolElement::LIST:
    {
        bool any = false;
        Box out{x, y, z, x, y, z};
        for (const auto& c : e.list)
        {
            if (c->kind == PoolElement::EMPTY)
                continue;
            const Box b = elementBox(*c, x, y, z, rot);
            if (!any)
                out = b;
            else
            {
                out.x0 = std::min(out.x0, b.x0); out.y0 = std::min(out.y0, b.y0); out.z0 = std::min(out.z0, b.z0);
                out.x1 = std::max(out.x1, b.x1); out.y1 = std::max(out.y1, b.y1); out.z1 = std::max(out.z1, b.z1);
            }
            any = true;
        }
        return out;
    }
    default:
        return Box{x, y, z, x, y, z};
    }
}

// StructurePoolElement.getShuffledJigsawBlocks
std::vector<J> elementJigsaws(const PoolElement& e, int x, int y, int z, int rot, LegacyRng& r, bool featureNamed)
{
    std::vector<J> out;
    switch (e.kind)
    {
    case PoolElement::SINGLE:
    {
        if (e.t->palettes.empty())
            return out;
        Placed p;
        p.t = e.t;
        p.x = x;
        p.y = y;
        p.z = z;
        const TemplatePalette& pal = p.palette();
        out.reserve(pal.jigsaws.size());
        for (const JigsawInfo& ji : pal.jigsaws)
        {
            J j;
            int wx, wz;
            transform(ji.x, ji.z, 0, rot, 0, 0, &wx, &wz);
            j.x = x + wx;
            j.y = y + ji.y;
            j.z = z + wz;
            j.info = &ji;
            j.front = rotateDir(ji.front, rot);
            j.top = rotateDir(ji.top, rot);
            out.push_back(j);
        }
        shuffle(out, r);
        std::stable_sort(out.begin(), out.end(), [](const J& a, const J& b) {
            return a.info->selectionPriority > b.info->selectionPriority;
        });
        return out;
    }
    case PoolElement::LIST:
        return e.list.empty() ? out : elementJigsaws(*e.list.front(), x, y, z, rot, r, featureNamed);
    case PoolElement::FEATURE:
    {
        J j;
        j.x = x;
        j.y = y;
        j.z = z;
        j.info = &featureJigsaw(featureNamed);
        j.front = DIR_DOWN;
        j.top = DIR_SOUTH;
        out.push_back(j);
        return out;
    }
    default:
        return out;
    }
}

// JigsawBlock.canAttach
bool canAttach(const J& s, const J& t)
{
    return s.front == opposite(t.front) && (s.info->rollable || s.top == t.top) &&
        (!t.info->hasName || s.target() == t.name());
}

// The parsed pools and elements of one GameData
struct Cache
{
    QMutex mutex;
    QHash<QString, std::shared_ptr<const Pool>> pools;
    bool missing(const QString& id) const { return pools.contains(id) && !pools.value(id); }
};

class Pools
{
public:
    Pools(const GameData& gd) : gd(gd)
    {
        const GameData::Private *d = gd.priv();
        QMutexLocker lock(&d->jigsawMutex);
        if (!d->jigsawCache)
            d->jigsawCache = std::make_shared<Cache>();
        cache = std::static_pointer_cast<Cache>(d->jigsawCache);
    }

    // null if the game has no such pool
    std::shared_ptr<const Pool> get(const QString& rawId)
    {
        // per thread first: search threads look up the same pools all the time
        thread_local uint64_t localSerial = 0;
        thread_local QHash<QString, std::shared_ptr<const Pool>> local;
        if (localSerial != gd.priv()->serial)
        {
            local.clear();
            localSerial = gd.priv()->serial;
        }
        auto hit = local.constFind(rawId);
        if (hit != local.constEnd())
            return hit.value();
        std::shared_ptr<const Pool> p = getShared(rawId);
        local.insert(rawId, p);
        return p;
    }

    std::shared_ptr<const Pool> getShared(const QString& rawId)
    {
        const QString id = normalizeId(rawId);
        {
            QMutexLocker lock(&cache->mutex);
            auto it = cache->pools.constFind(id);
            if (it != cache->pools.constEnd())
                return it.value();
        }
        std::shared_ptr<Pool> p;
        const QJsonObject o = gd.priv()->dataJson(QStringLiteral("worldgen/template_pool/") + id.section(':', 1));
        if (!o.isEmpty() || id == QLatin1String("minecraft:empty"))
        {
            p = std::make_shared<Pool>();
            p->fallback = normalizeId(o.value(QLatin1String("fallback")).toString(QStringLiteral("minecraft:empty")));
            for (const QJsonValue& v : o.value(QLatin1String("elements")).toArray())
            {
                const QJsonObject eo = v.toObject();
                auto el = element(eo.value(QLatin1String("element")).toObject(), nullptr);
                const int w = eo.value(QLatin1String("weight")).toInt(1);
                for (int i = 0; i < w; i++)
                    p->templates.push_back(el);
            }
        }
        QMutexLocker lock(&cache->mutex);
        cache->pools.insert(id, p);
        return p;
    }

    // get() keyed by the address of a pool id that lives as long as the game
    // data (a template's jigsaw): no hashing of the string
    std::shared_ptr<const Pool> byAddress(const QString *id)
    {
        thread_local uint64_t localSerial = 0;
        thread_local std::unordered_map<const QString*, std::shared_ptr<const Pool>> local;
        if (localSerial != gd.priv()->serial)
        {
            local.clear();
            localSerial = gd.priv()->serial;
        }
        auto hit = local.find(id);
        if (hit != local.end())
            return hit->second;
        std::shared_ptr<const Pool> p = get(*id);
        local.emplace(id, p);
        return p;
    }

    // the fallback of a pool, resolved once
    std::shared_ptr<const Pool> fallbackOf(const Pool& p)
    {
        std::call_once(p.fallbackOnce, [&]() { p.fallbackPtr = get(p.fallback); });
        return p.fallbackPtr;
    }

    // StructureTemplatePool.getMaxSize
    int maxSize(const Pool& p)
    {
        if (p.maxSize.load() == INT_MIN)
        {
            int m = 0;
            for (const auto& e : p.templates)
                if (e->kind != PoolElement::EMPTY)
                {
                    const Box b = elementBox(*e, 0, 0, 0, 0);
                    m = std::max(m, b.y1 - b.y0 + 1);
                }
            p.maxSize = m;
        }
        return p.maxSize.load();
    }

    bool ok = true;     // all templates were found
    QString problem;

private:
    std::shared_ptr<const PoolElement> element(const QJsonObject& o, const PoolElement *parent)
    {
        auto e = std::make_shared<PoolElement>();
        const QString type = normalizeId(o.value(QLatin1String("element_type")).toString());
        const QString proj = o.value(QLatin1String("projection")).toString(QStringLiteral("rigid"));
        e->rigid = parent ? parent->rigid : proj != QLatin1String("terrain_matching");
        if (type == QLatin1String("minecraft:single_pool_element") ||
            type == QLatin1String("minecraft:legacy_single_pool_element"))
        {
            e->kind = PoolElement::SINGLE;
            e->legacy = type.contains(QLatin1String("legacy"));
            e->location = normalizeId(o.value(QLatin1String("location")).toString());
            e->t = gd.priv()->templ(e->location);
            if (!e->t)  // StructureTemplateManager.getOrCreate: an empty template
                e->t = std::make_shared<Template>();
            processors(o.value(QLatin1String("processors")), e.get());
        }
        else if (type == QLatin1String("minecraft:list_pool_element"))
        {
            e->kind = PoolElement::LIST;
            for (const QJsonValue& v : o.value(QLatin1String("elements")).toArray())
                e->list.push_back(element(v.toObject(), e.get()));
        }
        else if (type == QLatin1String("minecraft:feature_pool_element"))
        {
            e->kind = PoolElement::FEATURE;
            e->feature = normalizeId(o.value(QLatin1String("feature")).toString());
        }
        else
            e->kind = PoolElement::EMPTY;
        return e;
    }

    // the block_rot processors of a processor list (id, object or list)
    void processors(const QJsonValue& v, PoolElement *e)
    {
        QJsonArray list;
        if (v.isString())
            list = gd.priv()->dataJson(QStringLiteral("worldgen/processor_list/") + normalizeId(v.toString()).section(':', 1))
                       .value(QLatin1String("processors")).toArray();
        else if (v.isObject())
            list = v.toObject().value(QLatin1String("processors")).toArray();
        else if (v.isArray())
            list = v.toArray();
        for (const QJsonValue& p : list)
        {
            const QJsonObject po = p.toObject();
            if (normalizeId(po.value(QLatin1String("processor_type")).toString()) != QLatin1String("minecraft:block_rot"))
                continue;
            PoolElement::Rot rot;
            rot.integrity = (float) po.value(QLatin1String("integrity")).toDouble(1.0);
            rot.rottable = po.value(QLatin1String("rottable_blocks"));
            rot.all = rot.rottable.isUndefined() || rot.rottable.isNull();
            e->rots.push_back(rot);
        }
    }

    const GameData& gd;
    std::shared_ptr<Cache> cache;
};

// VerticalAnchor
int anchor(const QJsonValue& v, int minY, int height)
{
    const QJsonObject o = v.toObject();
    if (o.contains(QLatin1String("absolute")))
        return o.value(QLatin1String("absolute")).toInt();
    if (o.contains(QLatin1String("above_bottom")))
        return minY + o.value(QLatin1String("above_bottom")).toInt();
    if (o.contains(QLatin1String("below_top")))
        return minY + height - 1 - o.value(QLatin1String("below_top")).toInt();
    return 0;
}

// HeightProvider.sample (constant and uniform, what jigsaw structures use)
bool sampleHeight(const QJsonValue& v, LegacyRng& r, int minY, int height, int *y)
{
    const QJsonObject o = v.toObject();
    const QString type = normalizeId(o.value(QLatin1String("type")).toString());
    if (type.isEmpty() || type == QLatin1String("minecraft:"))
    {
        *y = anchor(v, minY, height);
        return true;
    }
    if (type == QLatin1String("minecraft:constant"))
    {
        *y = anchor(o.value(QLatin1String("value")), minY, height);
        return true;
    }
    if (type == QLatin1String("minecraft:uniform"))
    {
        const int a = anchor(o.value(QLatin1String("min_inclusive")), minY, height);
        const int b = anchor(o.value(QLatin1String("max_inclusive")), minY, height);
        *y = a > b ? a : a + r.nextInt(b - a + 1);
        return true;
    }
    return false;
}

// WeightedList.getRandom: the entry of nextInt(total weight)
template <class F>
int pickWeighted(const QJsonArray& list, LegacyRng& r, F weightOf)
{
    int total = 0;
    for (const QJsonValue& v : list)
        total += weightOf(v);
    if (total <= 0)
        return -1;
    int sel = r.nextInt(total);
    for (int i = 0; i < list.size(); i++)
    {
        sel -= weightOf(list.at(i));
        if (sel < 0)
            return i;
    }
    return -1;
}

// PoolAliasBinding.forEachResolved
void resolveAlias(const QJsonObject& b, LegacyRng& r, QHash<QString, QString> *out)
{
    const QString type = normalizeId(b.value(QLatin1String("type")).toString());
    auto weight = [](const QJsonValue& v) { return v.toObject().value(QLatin1String("weight")).toInt(1); };
    if (type == QLatin1String("minecraft:direct"))
        out->insert(normalizeId(b.value(QLatin1String("alias")).toString()),
            normalizeId(b.value(QLatin1String("target")).toString()));
    else if (type == QLatin1String("minecraft:random"))
    {
        const QJsonArray targets = b.value(QLatin1String("targets")).toArray();
        const int i = pickWeighted(targets, r, weight);
        if (i >= 0)
            out->insert(normalizeId(b.value(QLatin1String("alias")).toString()),
                normalizeId(targets.at(i).toObject().value(QLatin1String("data")).toString()));
    }
    else if (type == QLatin1String("minecraft:random_group"))
    {
        const QJsonArray groups = b.value(QLatin1String("groups")).toArray();
        const int i = pickWeighted(groups, r, weight);
        if (i >= 0)
            for (const QJsonValue& v : groups.at(i).toObject().value(QLatin1String("data")).toArray())
                resolveAlias(v.toObject(), r, out);
    }
}

// the free space of VoxelShapes: a box (half open) minus placed boxes
struct Free
{
    int x0, y0, z0, x1, y1, z1;
    std::vector<Box> holes;
    // !Shapes.joinIsNotEmpty(free, AABB.of(b).deflate(0.25), ONLY_SECOND)
    bool fits(const Box& b) const
    {
        if (b.x0 < x0 || b.y0 < y0 || b.z0 < z0 || b.x1 + 1 > x1 || b.y1 + 1 > y1 || b.z1 + 1 > z1)
            return false;
        for (const Box& h : holes)
            if (b.x0 <= h.x1 && h.x0 <= b.x1 && b.y0 <= h.y1 && h.y0 <= b.y1 && b.z0 <= h.z1 && h.z0 <= b.z1)
                return false;
        return true;
    }
};

} // namespace

bool jigsawPieces(const GameData& gd, const QString& id, uint64_t seed, int cx, int cz, const HeightFn& heights,
    std::vector<JigsawPiece> *pieces, bool *terrainUsed, QString *error, int *start, bool startOnly)
{
    pieces->clear();
    *terrainUsed = false;
    const QJsonObject s = gd.priv()->dataJson(QStringLiteral("worldgen/structure/") + normalizeId(id).section(':', 1));
    if (normalizeId(s.value(QLatin1String("type")).toString()) != QLatin1String("minecraft:jigsaw"))
    {
        *error = QStringLiteral("The game files have no jigsaw structure %1.").arg(id);
        return false;
    }
    // the dimension's height range (jigsaw structures with chests: Overworld, Nether)
    const bool nether = id.contains(QLatin1String("bastion"));
    const int minY = nether ? 0 : -64, height = nether ? 256 : 384, maxY = minY + height - 1;
    Pools pools(gd);
    const bool featureNamed = gd.mc() < MC_26_1;
    const int maxDepth = s.value(QLatin1String("size")).toInt();
    const bool hack = s.value(QLatin1String("use_expansion_hack")).toBool();
    const bool projected = s.contains(QLatin1String("project_start_to_heightmap"));
    int hor = 0, ver = 4064;
    const QJsonValue md = s.value(QLatin1String("max_distance_from_center"));
    if (md.isObject())
    {
        hor = md.toObject().value(QLatin1String("horizontal")).toInt();
        ver = md.toObject().value(QLatin1String("vertical")).toInt(4064);
    }
    else
        hor = md.toInt();
    int padBottom = 0, padTop = 0;
    const QJsonValue pad = s.value(QLatin1String("dimension_padding"));
    if (pad.isObject())
    {
        padBottom = pad.toObject().value(QLatin1String("bottom")).toInt();
        padTop = pad.toObject().value(QLatin1String("top")).toInt();
    }
    else
        padBottom = padTop = pad.toInt();

    LegacyRng r = largeFeatureRng(seed, cx, cz);
    int y;
    if (!sampleHeight(s.value(QLatin1String("start_height")), r, minY, height, &y))
    {
        *error = QStringLiteral("The start height of %1 is not supported.").arg(id);
        return false;
    }
    const int px = cx * 16, pz = cz * 16;
    // PoolAliasLookup.create
    QHash<QString, QString> aliases;
    const QJsonArray bindings = s.value(QLatin1String("pool_aliases")).toArray();
    if (!bindings.isEmpty())
    {
        LegacyRng base(seed);
        const uint64_t f = (uint64_t) base.nextLong();
        LegacyRng ar((uint64_t) positionSeed(px, y, pz) ^ f);
        for (const QJsonValue& b : bindings)
            resolveAlias(b.toObject(), ar, &aliases);
    }
    auto alias = [&](const QString& pool) { return aliases.value(pool, pool); };

    const int centerRot = r.nextInt(4);
    auto startPool = pools.get(alias(normalizeId(s.value(QLatin1String("start_pool")).toString())));
    if (!startPool)
    {
        *error = QStringLiteral("The game files have no start pool of %1.").arg(id);
        return false;
    }
    if (startPool->templates.empty())
    {
        *error = QStringLiteral("No %1 generates here.").arg(id);
        return false;
    }
    std::shared_ptr<const PoolElement> center = startPool->templates[(size_t) r.nextInt((int) startPool->templates.size())];
    if (center->kind == PoolElement::EMPTY)
    {
        *error = pools.ok ? QStringLiteral("No %1 generates here.").arg(id) : pools.problem;
        return false;
    }
    int ax = px, ay = y, az = pz;
    if (s.contains(QLatin1String("start_jigsaw_name")))
    {
        const QString want = normalizeId(s.value(QLatin1String("start_jigsaw_name")).toString());
        bool found = false;
        for (const J& j : elementJigsaws(*center, px, y, pz, centerRot, r, featureNamed))
            if (j.name() == want)
            {
                ax = j.x;
                ay = j.y;
                az = j.z;
                found = true;
                break;
            }
        if (!found)
        {
            *error = QStringLiteral("The start piece of %1 has no jigsaw %2.").arg(id, want);
            return false;
        }
    }
    const int lx = ax - px, ly = ay - y, lz = az - pz;
    JigsawPiece c;
    c.elem = center;
    c.x = px - lx;
    c.y = y - ly;
    c.z = pz - lz;
    c.rot = centerRot;
    c.box = elementBox(*center, c.x, c.y, c.z, centerRot);
    const int centerX = (c.box.x1 + c.box.x0) / 2, centerZ = (c.box.z1 + c.box.z0) / 2;
    int bottomY = c.y;
    if (projected)
    {
        bottomY = y + heights(centerX, centerZ);
        *terrainUsed = true;
    }
    const int dy = bottomY - (c.box.y0 + 1);
    c.y += dy;
    c.box.y0 += dy;
    c.box.y1 += dy;
    if ((padBottom || padTop) && (c.box.y0 < minY + padBottom || c.box.y1 > maxY - padTop))
    {
        *error = QStringLiteral("No %1 generates here (too close to the height limits).").arg(id);
        return false;
    }
    const int centerY = bottomY + ly;
    pieces->push_back(c);
    if (start)
    {
        start[0] = centerX;
        start[1] = centerY;
        start[2] = centerZ;
    }
    if (maxDepth <= 0 || startOnly)
    {
        if (!pools.ok)
            *error = pools.problem;
        return pools.ok;
    }

    auto root = std::make_shared<Free>();
    *root = Free{centerX - hor, std::max(centerY - ver, minY + padBottom), centerZ - hor,
        centerX + hor + 1, std::min(centerY + ver + 1, maxY + 1 - padTop), centerZ + hor + 1, {}};
    root->holes.push_back(c.box);

    struct State { size_t piece; std::shared_ptr<Free> free; int depth; };
    std::map<int, std::deque<State>, std::greater<int>> queue;     // SequencedPriorityIterator
    const std::shared_ptr<const Pool> empty = pools.get(QStringLiteral("minecraft:empty"));

    auto tryPlacingChildren = [&](size_t idx, std::shared_ptr<Free> contextFree, int depth) {
        const JigsawPiece src = (*pieces)[idx];
        const bool sourceRigid = src.elem->rigid;
        std::shared_ptr<Free> sourceFree;
        const int sourceBoxY = src.box.y0;
        for (const J& sj : elementJigsaws(*src.elem, src.x, src.y, src.z, src.rot, r, featureNamed))
        {
            const int tx = sj.x + stepX[sj.front], ty = sj.y + stepY[sj.front], tz = sj.z + stepZ[sj.front];
            const int sourceLocalY = sj.y - sourceBoxY;
            int baseHeight = INT_MIN;
            const QString poolName = alias(sj.pool());
            auto pool = aliases.isEmpty() ? pools.byAddress(&sj.pool()) : pools.get(poolName);
            if (!pool)
                continue;
            if (pool->templates.empty() && poolName != QLatin1String("minecraft:empty"))
                continue;
            auto fallback = pools.fallbackOf(*pool);
            if (!fallback)
                fallback = empty;
            if (fallback && fallback->templates.empty() && pool->fallback != QLatin1String("minecraft:empty"))
                continue;
            const bool inside = tx >= src.box.x0 && tx <= src.box.x1 && ty >= src.box.y0 && ty <= src.box.y1 &&
                tz >= src.box.z0 && tz <= src.box.z1;
            std::shared_ptr<Free> childrenFree;
            if (inside)
            {
                if (!sourceFree)
                {
                    sourceFree = std::make_shared<Free>();
                    *sourceFree = Free{src.box.x0, src.box.y0, src.box.z0, src.box.x1 + 1, src.box.y1 + 1,
                        src.box.z1 + 1, {}};
                }
                childrenFree = sourceFree;
            }
            else
                childrenFree = contextFree;
            std::vector<std::shared_ptr<const PoolElement>> targets;
            if (depth != maxDepth)
            {
                targets = pool->templates;
                shuffle(targets, r);
            }
            if (fallback)
            {
                std::vector<std::shared_ptr<const PoolElement>> fb = fallback->templates;
                shuffle(fb, r);
                targets.insert(targets.end(), fb.begin(), fb.end());
            }
            bool placed = false;
            for (const auto& te : targets)
            {
                if (te->kind == PoolElement::EMPTY)
                    break;
                std::vector<int> rots = {0, 1, 2, 3};
                shuffle(rots, r);
                for (int trot : rots)
                {
                    const std::vector<J> tjs = elementJigsaws(*te, 0, 0, 0, trot, r, featureNamed);
                    const Box hb = elementBox(*te, 0, 0, 0, trot);
                    int expandTo = 0;
                    if (hack && hb.y1 - hb.y0 + 1 <= 16)
                    {
                        for (const J& tj : tjs)
                        {
                            const int nx = tj.x + stepX[tj.front], ny = tj.y + stepY[tj.front], nz = tj.z + stepZ[tj.front];
                            if (!(nx >= hb.x0 && nx <= hb.x1 && ny >= hb.y0 && ny <= hb.y1 && nz >= hb.z0 && nz <= hb.z1))
                                continue;
                            auto cp = pools.get(alias(tj.pool()));
                            int size = 0, fsize = 0;
                            if (cp)
                            {
                                size = pools.maxSize(*cp);
                                auto cf = pools.fallbackOf(*cp);
                                fsize = cf ? pools.maxSize(*cf) : 0;
                            }
                            expandTo = std::max(expandTo, std::max(size, fsize));
                        }
                    }
                    for (const J& tj : tjs)
                    {
                        if (!canAttach(sj, tj))
                            continue;
                        const int rx = tx - tj.x, ry = ty - tj.y, rz = tz - tj.z;
                        Box tb = elementBox(*te, rx, ry, rz, trot);
                        const int rawY = tb.y0;
                        const bool targetRigid = te->rigid;
                        const int targetLocalY = tj.y;
                        const int deltaY = sourceLocalY - targetLocalY + stepY[sj.front];
                        int targetBoxY;
                        if (sourceRigid && targetRigid)
                            targetBoxY = sourceBoxY + deltaY;
                        else
                        {
                            if (baseHeight == INT_MIN)
                            {
                                baseHeight = heights(sj.x, sj.z);
                                *terrainUsed = true;
                            }
                            targetBoxY = baseHeight - targetLocalY;
                        }
                        const int yOffset = targetBoxY - rawY;
                        tb.y0 += yOffset;
                        tb.y1 += yOffset;
                        if (expandTo > 0)
                        {
                            const int newSize = std::max(expandTo + 1, tb.y1 - tb.y0);
                            tb.y1 = std::max(tb.y1, tb.y0 + newSize);
                        }
                        if (!childrenFree->fits(tb))
                            continue;
                        childrenFree->holes.push_back(tb);
                        JigsawPiece p;
                        p.elem = te;
                        p.x = rx;
                        p.y = ry + yOffset;
                        p.z = rz;
                        p.rot = trot;
                        p.box = tb;
                        pieces->push_back(p);
                        if (depth + 1 <= maxDepth)
                            queue[sj.info->placementPriority].push_back(State{pieces->size() - 1, childrenFree, depth + 1});
                        placed = true;
                        break;
                    }
                    if (placed)
                        break;
                }
                if (placed)
                    break;
            }
        }
    };
    tryPlacingChildren(0, root, 0);
    for (;;)
    {
        auto it = queue.begin();
        while (it != queue.end() && it->second.empty())
            it = queue.erase(it);
        if (it == queue.end())
            break;
        State st = it->second.front();
        it->second.pop_front();
        tryPlacingChildren(st.piece, st.free, st.depth);
        if (pieces->size() > 4096)
            break;
    }
    if (!pools.ok)
    {
        *error = pools.problem;
        return false;
    }
    return true;
}

void jigsawChests(const GameData& gd, const Decoration& deco, const std::vector<JigsawPiece>& pieces,
    std::vector<Chest> *chests)
{
    std::vector<Box> boxes;
    for (const JigsawPiece& p : pieces)
        boxes.push_back(p.box);
    for (const auto& ch : chunksOf(boxes))
    {
        DecoRng dr = deco.at(ch.first, ch.second);
        bool feature = false;   // a feature drew before: the rest of the chunk is unknown
        QString featureId;
        std::function<void(const PoolElement&, const JigsawPiece&)> place = [&](const PoolElement& e, const JigsawPiece& p) {
            switch (e.kind)
            {
            case PoolElement::SINGLE:
            {
                if (e.t->palettes.empty())
                    break;
                Placed pl;
                pl.t = e.t;
                pl.x = p.x;
                pl.y = p.y;
                pl.z = p.z;
                pl.rot = p.rot;
                const size_t first = chests->size();
                placeTemplate(pl, ch.first, ch.second, dr, chests, MarkerFn(),
                    [&](const TemplateBlock& b, int wx, int wy, int wz) {
                        for (const PoolElement::Rot& rot : e.rots)
                        {
                            if (!rot.all && !inHolderSet(gd, rot.rottable, b.block, QStringLiteral("block")))
                                continue;
                            LegacyRng pr((uint64_t) positionSeed(wx, wy, wz));
                            if (!(pr.nextFloat() <= rot.integrity))
                                return false;
                        }
                        return true;
                    });
                for (size_t i = first; i < chests->size(); i++)
                {
                    Chest& c = (*chests)[i];
                    c.container = QString();
                    for (const TemplateBlock& b : pl.palette().blocks)
                    {
                        int wx, wz;
                        pl.world(b.x, b.z, &wx, &wz);
                        if (wx == c.x && wz == c.z && pl.y + b.y == c.y)
                            c.container = b.block;
                    }
                    if (c.container.isEmpty())
                        c.container = QStringLiteral("minecraft:chest");
                    if (feature)
                    {
                        c.exact = false;
                        c.note = QStringLiteral("A feature (%1) is placed before this container in its chunk; "
                            "how many random numbers it draws depends on the blocks around it.").arg(featureId);
                    }
                }
                break;
            }
            case PoolElement::LIST:
                for (const auto& sub : e.list)
                    place(*sub, p);
                break;
            case PoolElement::FEATURE:
                feature = true;
                featureId = e.feature;
                break;
            default:
                break;
            }
        };
        for (size_t i = 0; i < pieces.size(); i++)
            if (boxes[i].inChunk(ch.first, ch.second))
                place(*pieces[i].elem, pieces[i]);
    }
}

} // namespace detail
} // namespace loot

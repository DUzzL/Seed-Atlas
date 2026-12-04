// Structure templates (.nbt files, gzip compressed NBT): the blocks with
// block entity data, which is where chests and data markers are.

#include "lootinternal.h"
#include "datapack/dpzip.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace loot
{

namespace
{

bool gunzip(const QByteArray& in, QByteArray *out)
{
    const unsigned char *p = (const unsigned char*) in.constData();
    size_t n = (size_t) in.size();
    if (n < 18 || p[0] != 0x1f || p[1] != 0x8b || p[2] != 8)
        return false;
    int flags = p[3];
    size_t pos = 10;
    if (flags & 4)
    {   // FEXTRA
        if (pos + 2 > n)
            return false;
        pos += 2 + (p[pos] | (p[pos + 1] << 8));
    }
    for (int bit : {8, 16})
    {   // FNAME, FCOMMENT: zero terminated
        if (flags & bit)
        {
            while (pos < n && p[pos])
                pos++;
            pos++;
        }
    }
    if (flags & 2)
        pos += 2;   // FHCRC
    if (pos + 8 > n)
        return false;
    uint32_t size = p[n - 4] | (p[n - 3] << 8) | (p[n - 2] << 16) | ((uint32_t) p[n - 1] << 24);
    if (size > (64u << 20))
        return false;
    out->resize((int) size);
    return dp::inflateRaw(p + pos, n - 8 - pos, (unsigned char*) out->data(), size);
}

// A minimal NBT tree: only what templates need.
struct Tag
{
    uint8_t type = 0;
    int64_t i = 0;
    QString s;
    std::vector<Tag> list;                      // list, int array
    std::vector<std::pair<QString, Tag>> map;   // compound
    const Tag *get(const char *key) const
    {
        for (const auto& kv : map)
            if (kv.first == QLatin1String(key))
                return &kv.second;
        return nullptr;
    }
};

class Reader
{
public:
    Reader(const QByteArray& d) : p((const unsigned char*) d.constData()), n((size_t) d.size()) {}
    bool ok = true;

    bool root(Tag *t)
    {
        uint8_t type = u8();
        if (type != 10)
            return false;
        str();
        return payload(type, t, 0) && ok;
    }

private:
    const unsigned char *p;
    size_t n, pos = 0;

    bool need(size_t k) { if (pos + k > n) ok = false; return ok; }
    // The elements of lists and compounds a file may hold in all: the
    // largest template of the game (26.4) has 179,660 of them, one of
    // 48 x 48 x 48 blocks with a few tags each about 780,000. (Each takes
    // about 100 bytes once read.)
    static constexpr int64_t MAX_LIST_TAGS = int64_t(1) << 20;
    int64_t listTags = 0;
    bool take(int64_t count)
    {
        listTags += count;
        return listTags <= MAX_LIST_TAGS;
    }
    uint8_t u8() { if (!need(1)) return 0; return p[pos++]; }
    int64_t be(int bytes)
    {
        if (!need((size_t) bytes))
            return 0;
        uint64_t v = 0;
        for (int k = 0; k < bytes; k++)
            v = (v << 8) | p[pos++];
        // sign extend
        if (bytes < 8 && (v >> (8 * bytes - 1)) & 1)
            v |= ~0ULL << (8 * bytes);
        return (int64_t) v;
    }
    QString str()
    {
        int len = (int) (uint16_t) be(2);
        if (!need((size_t) len))
            return QString();
        // modified UTF-8; ids and markers are ASCII
        QString s = QString::fromUtf8((const char*) p + pos, len);
        pos += (size_t) len;
        return s;
    }
    bool payload(uint8_t type, Tag *t, int depth)
    {
        if (depth > 64)
            return ok = false;
        t->type = type;
        switch (type)
        {
        case 1: t->i = be(1); break;
        case 2: t->i = be(2); break;
        case 3: t->i = be(4); break;
        case 4: t->i = be(8); break;
        case 5: be(4); break;
        case 6: be(8); break;
        case 7: { int64_t len = be(4); if (len < 0 || !need((size_t) len)) return ok = false; pos += (size_t) len; break; }
        case 8: t->s = str(); break;
        case 9:
        {
            uint8_t et = u8();
            int64_t len = be(4);
            // every element takes at least one byte: bound the length by what
            // is left, and all lists of the file by a number of tags, so a
            // broken file cannot ask for gigabytes of tags
            if (!ok || len < 0 || len > (int64_t) (n - pos) || !take(len))
                return ok = false;
            t->list.resize((size_t) len);
            for (auto& e : t->list)
                if (!payload(et, &e, depth + 1))
                    return false;
            break;
        }
        case 10:
            for (;;)
            {
                uint8_t et = u8();
                if (!ok)
                    return false;
                if (et == 0)
                    break;
                if (!take(1))   // the entries of compounds count as well
                    return ok = false;
                QString key = str();
                t->map.emplace_back(key, Tag());
                if (!payload(et, &t->map.back().second, depth + 1))
                    return false;
            }
            break;
        case 11:
        {
            int64_t len = be(4);
            if (!ok || len < 0 || !need((size_t) len * 4) || !take(len))
                return ok = false;
            t->list.resize((size_t) len);
            for (auto& e : t->list) { e.type = 3; e.i = be(4); }
            break;
        }
        case 12:
        {
            int64_t len = be(4);
            if (len < 0 || !need((size_t) len * 8))
                return ok = false;
            pos += (size_t) len * 8;
            break;
        }
        default:
            return ok = false;
        }
        return ok;
    }
};

// Block entities that are RandomizableContainer: StructureTemplate.placeInWorld
// draws a LootTableSeed (nextLong) for each of them it places.
bool isContainer(const QString& id)
{
    static const char *const names[] = {
        "minecraft:chest", "minecraft:trapped_chest", "minecraft:barrel", "minecraft:dispenser",
        "minecraft:dropper", "minecraft:hopper", "minecraft:crafter", "minecraft:decorated_pot",
        "minecraft:shulker_box",
    };
    for (const char *nm : names)
        if (id == QLatin1String(nm))
            return true;
    // shulker boxes of every colour; the copper chests of 26.x (every
    // oxidation stage, waxed or not)
    return id.startsWith(QLatin1String("minecraft:")) &&
        (id.endsWith(QLatin1String("_shulker_box")) || id.endsWith(QLatin1String("copper_chest")));
}

} // namespace

bool readTemplate(const QByteArray& gz, Template *t, QString *error)
{
    QByteArray raw;
    if (!gunzip(gz, &raw))
    {
        *error = QStringLiteral("not a gzip compressed file");
        return false;
    }
    Tag root;
    Reader r(raw);
    bool read = false;
    try
    {
        read = r.root(&root);
    }
    catch (const std::bad_alloc&)
    {   // (a file too large for the memory: the same as a damaged one)
        read = false;
    }
    if (!read)
    {
        *error = QStringLiteral("damaged NBT data");
        return false;
    }
    const Tag *size = root.get("size");
    const Tag *blocks = root.get("blocks");
    std::vector<const Tag*> palettes;
    if (const Tag *palette = root.get("palette"))
        palettes.push_back(palette);
    else if (const Tag *pals = root.get("palettes"))
        for (const Tag& p : pals->list)
            palettes.push_back(&p);
    if (!size || size->list.size() != 3 || !blocks || palettes.empty())
    {
        *error = QStringLiteral("not a structure template");
        return false;
    }
    t->sx = (int) size->list[0].i;
    t->sy = (int) size->list[1].i;
    t->sz = (int) size->list[2].i;
    auto order = [](const TemplateBlock& a, const TemplateBlock& b) {
        if (a.y != b.y) return a.y < b.y;
        if (a.x != b.x) return a.x < b.x;
        return a.z < b.z;
    };
    t->palettes.clear();
    for (const Tag *palette : palettes)
    {
        std::vector<QString> names, orientations;
        for (const Tag& e : palette->list)
        {
            // pre-26.1: {Name, Properties}; 26.1+: {id, properties} or a bare id
            const Tag *nm = e.type == 8 ? &e : e.get("Name");
            if (!nm)
                nm = e.get("id");
            if (!nm && e.type == 10 && e.map.size() == 1 && e.map[0].second.type == 8)
                nm = &e.map[0].second;
            names.push_back(nm ? normalizeId(nm->s) : QString());
            const Tag *props = e.type == 10 ? e.get("Properties") : nullptr;
            if (!props && e.type == 10)
                props = e.get("properties");
            const Tag *orient = props ? props->get("orientation") : nullptr;
            orientations.push_back(orient ? orient->s : QString());
        }
        TemplatePalette pal;
        for (const Tag& b : blocks->list)
        {
            const Tag *nbt = b.get("nbt");
            const Tag *pos = b.get("pos");
            const Tag *state = b.get("state");
            if (!nbt || !pos || pos->list.size() != 3 || !state)
                continue;
            if (state->i < 0 || state->i >= (int64_t) names.size())
                continue;
            const QString& name = names[(size_t) state->i];
            TemplateBlock tb;
            tb.x = (int) pos->list[0].i;
            tb.y = (int) pos->list[1].i;
            tb.z = (int) pos->list[2].i;
            tb.block = name;
            tb.container = isContainer(name);
            if (const Tag *lt = nbt->get("LootTable"))
                tb.lootTable = normalizeId(lt->s);
            if (name == QLatin1String("minecraft:jigsaw"))
            {
                JigsawInfo j;
                j.x = tb.x;
                j.y = tb.y;
                j.z = tb.z;
                // FrontAndTop, "north_up" (the default state)
                QString o = orientations[(size_t) state->i];
                if (o.isEmpty())
                    o = QStringLiteral("north_up");
                static const char *const dirs[] = {"down", "up", "north", "south", "west", "east"};
                const QString front = o.section(QLatin1Char('_'), 0, 0), top = o.section(QLatin1Char('_'), 1, 1);
                for (int d = 0; d < 6; d++)
                {
                    if (front == QLatin1String(dirs[d]))
                        j.front = d;
                    if (top == QLatin1String(dirs[d]))
                        j.top = d;
                }
                auto str = [&](const char *key, const char *def) {
                    const Tag *t = nbt->get(key);
                    return normalizeId(t ? t->s : QString::fromLatin1(def));
                };
                j.name = str("name", "minecraft:empty");
                j.target = str("target", "minecraft:empty");
                j.pool = str("pool", "minecraft:empty");
                const Tag *joint = nbt->get("joint");
                if (joint)
                    j.rollable = joint->s == QLatin1String("rollable");
                else
                    j.rollable = j.front == DIR_UP || j.front == DIR_DOWN;
                if (const Tag *t = nbt->get("placement_priority"))
                    j.placementPriority = (int) t->i;
                if (const Tag *t = nbt->get("selection_priority"))
                    j.selectionPriority = (int) t->i;
                pal.jigsaws.push_back(j);
            }
            if (name == QLatin1String("minecraft:structure_block"))
            {
                const Tag *mode = nbt->get("mode");
                const Tag *meta = nbt->get("metadata");
                if (mode && mode->s == QLatin1String("DATA"))
                    tb.marker = meta ? meta->s : QString();
                tb.chestMarker = tb.marker.startsWith(QLatin1String("Chest"));
                if (mode && mode->s == QLatin1String("DATA"))
                    pal.markers.push_back(tb);
            }
            pal.blocks.push_back(tb);
        }
        std::stable_sort(pal.blocks.begin(), pal.blocks.end(), order);
        std::stable_sort(pal.jigsaws.begin(), pal.jigsaws.end(), [](const JigsawInfo& a, const JigsawInfo& b) {
            if (a.y != b.y) return a.y < b.y;
            if (a.x != b.x) return a.x < b.x;
            return a.z < b.z;
        });
        std::stable_sort(pal.markers.begin(), pal.markers.end(), order);
        t->palettes.push_back(std::move(pal));
    }
    t->found = true;
    return true;
}

} // namespace loot

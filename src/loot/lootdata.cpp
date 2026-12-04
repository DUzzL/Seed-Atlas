// Loading the game data the loot analysis needs: loot tables, enchantments,
// tags, the structure registry order, End city templates and (client jar
// only) item names and textures.

#include "lootinternal.h"
#include "datapack/dpzip.h"

#include "biomes.h"
#include "../../seedatlas-engine/util.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>

#include <atomic>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSet>

#include <algorithm>
#include <functional>

namespace loot
{

QString normalizeId(const QString& id)
{
    QString s = id.trimmed();
    if (s.startsWith(QLatin1Char('#')))
        return QLatin1Char('#') + normalizeId(s.mid(1));
    return s.contains(QLatin1Char(':')) ? s : QStringLiteral("minecraft:") + s;
}

QString levelText(int level)
{
    static const char *const roman[] = {"I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"};
    if (level >= 1 && level <= 10)
        return QString::fromLatin1(roman[level - 1]);
    return QString::number(level);
}

bool Item::sameKind(const Item& o) const
{
    if (item != o.item || damage != o.damage || stored != o.stored || detail != o.detail ||
        enchants.size() != o.enchants.size())
        return false;
    for (size_t i = 0; i < enchants.size(); i++)
        if (enchants[i].id != o.enchants[i].id || enchants[i].level != o.enchants[i].level)
            return false;
    return true;
}

//==============================================================================
// Files
//==============================================================================

Files::Files() {}
Files::~Files() {}

bool Files::open(const QString& path, QString *error)
{
    QFileInfo fi(path);
    if (fi.isDir())
    {
        folder = fi.absoluteFilePath();
        QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext())
        {
            QString f = it.next();
            index.insert(QDir(folder).relativeFilePath(f), 0);
        }
        return true;
    }
    zip.reset(new dp::ZipReader);
    if (!zip->open(path, error))
        return false;
    auto build = [this]() {
        index.clear();
        const auto& es = zip->entries();
        for (size_t i = 0; i < es.size(); i++)
            if (!es[i].name.endsWith(QLatin1Char('/')))
                index.insert(es[i].name, i);
    };
    build();
    // Mojang's server jar is a bundle with the game jar inside
    bool anyData = false;
    QString inner;
    for (auto it = index.constBegin(); it != index.constEnd(); ++it)
    {
        if (it.key().startsWith(QLatin1String("data/")))
            anyData = true;
        else if (it.key().startsWith(QLatin1String("META-INF/versions/")) &&
            it.key().endsWith(QLatin1String(".jar")))
            inner = it.key();
    }
    if (!anyData && !inner.isEmpty())
    {
        QByteArray data;
        if (!zip->read(index.value(inner), &data, error, 1ull << 30) || !zip->openData(data, error))
            return false;
        build();
    }
    return true;
}

bool Files::has(const QString& name) const
{
    return index.contains(name);
}

QStringList Files::list(const QString& prefix) const
{
    QStringList out;
    for (auto it = index.constBegin(); it != index.constEnd(); ++it)
        if (it.key().startsWith(prefix))
            out.append(it.key());
    out.sort();
    return out;
}

bool Files::read(const QString& name, QByteArray *data) const
{
    auto it = index.constFind(name);
    if (it == index.constEnd())
        return false;
    if (!folder.isEmpty())
    {
        QFile f(folder + QLatin1Char('/') + name);
        if (!f.open(QIODevice::ReadOnly) || f.size() > (64 << 20))
            return false;
        *data = f.readAll();
        return true;
    }
    QMutexLocker lock(&mutex);
    QString err;
    return zip->read(it.value(), data, &err, 64ull << 20);
}

//==============================================================================
// Parsing
//==============================================================================

namespace
{

QJsonValue readJson(const Files& files, const QString& name, bool *ok)
{
    QByteArray data;
    *ok = false;
    if (!files.read(name, &data))
        return QJsonValue();
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError)
        return QJsonValue();
    *ok = true;
    return doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array());
}

// Resolves tags of one registry ("item", "enchantment", "instrument") in the
// game's order: entries in file order, nested tags in place, each element
// once (TagLoader: LinkedHashSet).
class Tags
{
public:
    Tags(const Files& f, const QString& registry) : files(f), dir(registry) {}

    QStringList resolve(const QString& tagId)
    {
        auto it = cache.constFind(tagId);
        if (it != cache.constEnd())
            return it.value();
        QStringList out;
        QSet<QString> seen;
        add(tagId, &out, &seen, 0);
        cache.insert(tagId, out);
        return out;
    }

private:
    const Files& files;
    QString dir;
    QHash<QString, QStringList> cache;

    void add(const QString& tagId, QStringList *out, QSet<QString> *seen, int depth)
    {
        if (depth > 32)
            return;
        int c = tagId.indexOf(QLatin1Char(':'));
        QString ns = tagId.left(c), path = tagId.mid(c + 1);
        bool ok;
        QJsonValue v = readJson(files, QStringLiteral("data/%1/tags/%2/%3.json").arg(ns, dir, path), &ok);
        if (!ok)
            return;
        for (const QJsonValue& e : v.toObject().value(QLatin1String("values")).toArray())
        {
            QString id = e.isObject() ? e.toObject().value(QLatin1String("id")).toString() : e.toString();
            if (id.isEmpty())
                continue;
            id = normalizeId(id);
            if (id.startsWith(QLatin1Char('#')))
                add(id.mid(1), out, seen, depth + 1);
            else if (!seen->contains(id))
            {
                seen->insert(id);
                out->append(id);
            }
        }
    }
};

// A holder set: "#tag", "id" or a list of ids.
QStringList holderSet(const QJsonValue& v, Tags& tags)
{
    QStringList out;
    if (v.isString())
    {
        QString s = normalizeId(v.toString());
        if (s.startsWith(QLatin1Char('#')))
            return tags.resolve(s.mid(1));
        out.append(s);
    }
    else if (v.isArray())
    {
        for (const QJsonValue& e : v.toArray())
            if (e.isString())
                out.append(normalizeId(e.toString()));
    }
    return out;
}

class Parser
{
public:
    Parser(GameData::Private *d, Tags& items, Tags& enchants, Tags& instruments)
        : d(d), itemTags(items), enchantTags(enchants), instrumentTags(instruments) {}

    QStringList pending;    // referenced loot tables

    Num number(const QJsonValue& v)
    {
        Num n;
        if (v.isDouble())
        {
            n.value = (float) v.toDouble();
            return n;
        }
        QJsonObject o = v.toObject();
        QString type = normalizeId(o.value(QLatin1String("type")).toString());
        if (type == QLatin1String("minecraft:constant"))
            n.value = (float) o.value(QLatin1String("value")).toDouble();
        else if (type == QLatin1String("minecraft:uniform") || (o.value(QLatin1String("type")).isUndefined() &&
            o.contains(QLatin1String("min")) && o.contains(QLatin1String("max"))))
        {
            n.kind = Num::UNIFORM;
            n.a = std::make_shared<Num>(number(o.value(QLatin1String("min"))));
            n.b = std::make_shared<Num>(number(o.value(QLatin1String("max"))));
        }
        else if (type == QLatin1String("minecraft:binomial"))
        {
            n.kind = Num::BINOMIAL;
            n.a = std::make_shared<Num>(number(o.value(QLatin1String("n"))));
            n.b = std::make_shared<Num>(number(o.value(QLatin1String("p"))));
        }
        else
        {
            n.kind = Num::BAD;
            n.bad = type.isEmpty() ? QStringLiteral("number") : type;
        }
        return n;
    }

    Cond condition(const QJsonValue& v)
    {
        Cond c;
        if (v.isArray())
        {   // a list is all_of
            c.kind = Cond::ALL_OF;
            for (const QJsonValue& e : v.toArray())
                c.terms.push_back(condition(e));
            return c;
        }
        QJsonObject o = v.toObject();
        QString type = o.value(QLatin1String("condition")).toString();
        if (type.isEmpty())
            type = o.value(QLatin1String("type")).toString();
        type = normalizeId(type);
        if (type == QLatin1String("minecraft:random_chance"))
        {
            c.kind = Cond::CHANCE;
            c.chance = number(o.value(QLatin1String("chance")));
        }
        else if (type == QLatin1String("minecraft:inverted"))
        {
            c.kind = Cond::INVERTED;
            c.terms.push_back(condition(o.value(QLatin1String("term"))));
        }
        else if (type == QLatin1String("minecraft:all_of") || type == QLatin1String("minecraft:any_of"))
        {
            c.kind = type.endsWith(QLatin1String("all_of")) ? Cond::ALL_OF : Cond::ANY_OF;
            for (const QJsonValue& e : o.value(QLatin1String("terms")).toArray())
                c.terms.push_back(condition(e));
        }
        else
        {
            c.kind = Cond::BAD;
            c.bad = type;
        }
        return c;
    }

    std::vector<Cond> conditions(const QJsonObject& o)
    {
        std::vector<Cond> out;
        if (o.contains(QLatin1String("conditions")))
            for (const QJsonValue& e : o.value(QLatin1String("conditions")).toArray())
                out.push_back(condition(e));
        if (o.contains(QLatin1String("condition")) && o.value(QLatin1String("condition")).isObject())
            out.push_back(condition(o.value(QLatin1String("condition"))));
        else if (o.contains(QLatin1String("condition")) && o.value(QLatin1String("condition")).isArray())
            for (const QJsonValue& e : o.value(QLatin1String("condition")).toArray())
                out.push_back(condition(e));
        return out;
    }

    std::vector<int> enchantList(const QJsonValue& v, bool *all)
    {
        std::vector<int> out;
        *all = v.isUndefined() || v.isNull();
        if (*all)
            return out;
        for (const QString& id : holderSet(v, enchantTags))
        {
            int i = d->enchantIndex.value(id, -1);
            if (i >= 0)
                out.push_back(i);
        }
        return out;
    }

    Func function(const QJsonValue& v)
    {
        Func f;
        if (v.isArray())
        {
            f.kind = Func::SEQUENCE;
            for (const QJsonValue& e : v.toArray())
                f.seq.push_back(function(e));
            return f;
        }
        QJsonObject o = v.toObject();
        QString type = o.value(QLatin1String("function")).toString();
        if (type.isEmpty())
            type = o.value(QLatin1String("type")).toString();
        type = normalizeId(type).mid(10);
        f.conds = conditions(o);
        if (type == QLatin1String("set_count"))
        {
            f.kind = Func::SET_COUNT;
            f.num = number(o.value(QLatin1String("count")));
            f.add = o.value(QLatin1String("add")).toBool(false);
        }
        else if (type == QLatin1String("limit_count"))
        {
            f.kind = Func::LIMIT_COUNT;
            QJsonValue lim = o.value(QLatin1String("limit"));
            if (lim.isDouble())
            {
                f.hasMin = f.hasMax = true;
                f.limMin = f.limMax = number(lim);
            }
            else
            {
                QJsonObject l = lim.toObject();
                if ((f.hasMin = l.contains(QLatin1String("min"))))
                    f.limMin = number(l.value(QLatin1String("min")));
                if ((f.hasMax = l.contains(QLatin1String("max"))))
                    f.limMax = number(l.value(QLatin1String("max")));
            }
        }
        else if (type == QLatin1String("enchant_with_levels"))
        {
            f.kind = Func::ENCHANT_WITH_LEVELS;
            f.num = number(o.value(QLatin1String("levels")));
            f.options = enchantList(o.value(QLatin1String("options")), &f.allOptions);
        }
        else if (type == QLatin1String("enchant_randomly"))
        {
            f.kind = Func::ENCHANT_RANDOMLY;
            f.options = enchantList(o.value(QLatin1String("options")), &f.allOptions);
            f.onlyCompatible = o.value(QLatin1String("only_compatible")).toBool(true);
        }
        else if (type == QLatin1String("set_enchantments"))
        {
            f.kind = Func::SET_ENCHANTMENTS;
            f.add = o.value(QLatin1String("add")).toBool(false);
            QJsonObject m = o.value(QLatin1String("enchantments")).toObject();
            for (auto it = m.constBegin(); it != m.constEnd(); ++it)
            {
                int e = d->enchantIndex.value(normalizeId(it.key()), -1);
                if (e >= 0)
                    f.setEnchants.emplace_back(e, number(it.value()));
                else
                    f.kind = Func::BAD, f.text = QStringLiteral("set_enchantments ") + it.key();
            }
        }
        else if (type == QLatin1String("set_damage"))
        {
            f.kind = Func::SET_DAMAGE;
            f.num = number(o.value(QLatin1String("damage")));
            f.add = o.value(QLatin1String("add")).toBool(false);
        }
        else if (type == QLatin1String("set_stew_effect"))
        {
            f.kind = Func::SET_STEW_EFFECT;
            for (const QJsonValue& e : o.value(QLatin1String("effects")).toArray())
            {
                QJsonObject eo = e.toObject();
                f.stewEffects.append(normalizeId(eo.value(QLatin1String("type")).toString()));
                f.stewDurations.push_back(number(eo.value(QLatin1String("duration"))));
            }
        }
        else if (type == QLatin1String("set_ominous_bottle_amplifier"))
        {
            f.kind = Func::SET_OMINOUS;
            f.num = number(o.value(QLatin1String("amplifier")));
        }
        else if (type == QLatin1String("set_instrument"))
        {
            f.kind = Func::SET_INSTRUMENT;
            QStringList opts = holderSet(o.value(QLatin1String("options")), instrumentTags);
            f.choices = opts.size();
            f.stewEffects = opts;   // the names, for the item detail
            f.text = o.value(QLatin1String("options")).toString();
        }
        else if (type == QLatin1String("set_potion"))
        {
            f.kind = Func::SET_POTION;
            f.text = normalizeId(o.value(QLatin1String("id")).toString());
        }
        else if (type == QLatin1String("exploration_map"))
        {
            f.kind = Func::EXPLORATION_MAP;
            f.text = o.value(QLatin1String("destination")).toString(QStringLiteral("#minecraft:on_treasure_maps"));
        }
        else if (type == QLatin1String("filtered"))
        {
            f.kind = Func::FILTERED;
            QJsonObject flt = o.value(QLatin1String("item_filter")).toObject();
            for (auto it = flt.constBegin(); it != flt.constEnd(); ++it)
            {
                if (it.key() == QLatin1String("items"))
                {
                    f.filterAnyItem = false;
                    for (const QString& id : holderSet(it.value(), itemTags))
                        f.filterItems.push_back(d->intern(id));
                }
                else if (it.key() == QLatin1String("predicates") &&
                    it.value().toObject().keys() == QStringList{QStringLiteral("minecraft:map_id")})
                    f.filterMap = true;
                else
                    f.filterBad = true;
            }
            if (o.contains(QLatin1String("on_pass")))
                f.pass.push_back(function(o.value(QLatin1String("on_pass"))));
            if (o.contains(QLatin1String("on_fail")))
                f.fail.push_back(function(o.value(QLatin1String("on_fail"))));
            // 1.21.x: "modifier" is the function for items that pass
            if (o.contains(QLatin1String("modifier")) && !o.contains(QLatin1String("on_pass")))
                f.pass.push_back(function(o.value(QLatin1String("modifier"))));
        }
        else if (type == QLatin1String("discard"))
            f.kind = Func::DISCARD;
        else if (type == QLatin1String("sequence"))
        {
            f.kind = Func::SEQUENCE;
            for (const QJsonValue& e : o.value(QLatin1String("functions")).toArray())
                f.seq.push_back(function(e));
        }
        else if (type == QLatin1String("set_name") || type == QLatin1String("set_lore") ||
            type == QLatin1String("set_components") || type == QLatin1String("set_custom_data") ||
            type == QLatin1String("set_custom_model_data") || type == QLatin1String("toggle_tooltips") ||
            type == QLatin1String("set_book_cover") || type == QLatin1String("set_banner_pattern") ||
            type == QLatin1String("set_fireworks") || type == QLatin1String("set_firework_explosion") ||
            type == QLatin1String("set_written_book_pages") || type == QLatin1String("set_writable_book_pages") ||
            type == QLatin1String("set_attributes") || type == QLatin1String("set_loot_table"))
        {
            // components without randomness (set_attributes with constant amounts only)
            f.kind = Func::NOOP;
            if (type == QLatin1String("set_attributes") || type == QLatin1String("set_fireworks") ||
                type == QLatin1String("set_firework_explosion"))
            {   // these can hold number providers; refuse if any is random
                QByteArray js = QJsonDocument(o).toJson(QJsonDocument::Compact);
                if (js.contains("uniform") || js.contains("binomial"))
                    f.kind = Func::BAD, f.text = type;
            }
        }
        else
        {
            f.kind = Func::BAD;
            f.text = type;
        }
        return f;
    }

    Funcs functions(const QJsonObject& o)
    {
        Funcs out;
        if (o.contains(QLatin1String("functions")))
            for (const QJsonValue& e : o.value(QLatin1String("functions")).toArray())
                out.push_back(function(e));
        if (o.contains(QLatin1String("modifier")))
        {
            QJsonValue m = o.value(QLatin1String("modifier"));
            if (m.isArray())
                for (const QJsonValue& e : m.toArray())
                    out.push_back(function(e));
            else
                out.push_back(function(m));
        }
        return out;
    }

    Entry entry(const QJsonObject& o)
    {
        Entry e;
        QString type = normalizeId(o.value(QLatin1String("type")).toString()).mid(10);
        e.weight = o.value(QLatin1String("weight")).toInt(1);
        e.quality = o.value(QLatin1String("quality")).toInt(0);
        e.conds = conditions(o);
        e.funcs = functions(o);
        if (type == QLatin1String("item"))
        {
            e.kind = Entry::ITEM;
            e.item = d->intern(normalizeId(o.value(QLatin1String("name")).toString()));
        }
        else if (type == QLatin1String("empty"))
            e.kind = Entry::EMPTY;
        else if (type == QLatin1String("tag"))
        {
            e.kind = Entry::TAG;
            e.expand = o.value(QLatin1String("expand")).toBool(false);
            for (const QString& id : itemTags.resolve(normalizeId(o.value(QLatin1String("name")).toString())))
                e.items.push_back(d->intern(id));
        }
        else if (type == QLatin1String("loot_table"))
        {
            e.kind = Entry::TABLE;
            e.expand = o.value(QLatin1String("expand")).toBool(false);
            QJsonValue v = o.value(QLatin1String("value"));
            if (v.isUndefined())
                v = o.value(QLatin1String("name"));
            auto addRef = [&](const QJsonValue& r) {
                if (r.isString())
                {
                    QString id = normalizeId(r.toString());
                    if (id.startsWith(QLatin1Char('#')))
                        e.kind = Entry::BAD, e.bad = QStringLiteral("loot table tag");
                    else
                    {
                        e.tableIds.append(id);
                        pending.append(id);
                    }
                }
                else if (r.isObject())
                {
                    e.inlineTable = std::make_shared<Table>(table(r.toObject(), QString()));
                }
            };
            if (v.isArray())
                for (const QJsonValue& r : v.toArray())
                    addRef(r);
            else
                addRef(v);
        }
        else if (type == QLatin1String("alternatives") || type == QLatin1String("group") ||
            type == QLatin1String("sequence"))
        {
            e.kind = type == QLatin1String("alternatives") ? Entry::ALTERNATIVES :
                type == QLatin1String("group") ? Entry::GROUP : Entry::SEQUENCE;
            for (const QJsonValue& c : o.value(QLatin1String("children")).toArray())
                e.children.push_back(entry(c.toObject()));
        }
        else
        {
            e.kind = Entry::BAD;
            e.bad = type;
        }
        return e;
    }

    Table table(const QJsonObject& o, const QString& id)
    {
        Table t;
        t.id = id;
        for (const QJsonValue& pv : o.value(QLatin1String("pools")).toArray())
        {
            QJsonObject po = pv.toObject();
            Pool p;
            p.rolls = number(po.value(QLatin1String("rolls")));
            if (po.contains(QLatin1String("bonus_rolls")))
                p.bonus = number(po.value(QLatin1String("bonus_rolls")));
            p.conds = conditions(po);
            p.funcs = functions(po);
            for (const QJsonValue& ev : po.value(QLatin1String("entries")).toArray())
                p.entries.push_back(entry(ev.toObject()));
            t.pools.push_back(std::move(p));
        }
        t.funcs = functions(o);
        return t;
    }

private:
    GameData::Private *d;
    Tags& itemTags;
    Tags& enchantTags;
    Tags& instrumentTags;
};

} // namespace

//==============================================================================
// GameData
//==============================================================================

int GameData::Private::intern(const QString& id)
{
    auto it = itemIndex.constFind(id);
    if (it != itemIndex.constEnd())
        return it.value();
    int i = itemIds.size();
    itemIds.append(id);
    itemIndex.insert(id, i);
    itemProps.push_back(codeItemProps(id));
    return i;
}

namespace
{

std::atomic<uint64_t> privateSerials{1};

// Lookups many search threads make at once: each thread keeps what it has
// seen, so only the first lookup of an id takes the shared lock.
template <class V>
struct ThreadCache
{
    uint64_t serial = 0;
    QHash<QString, V> map;
    QHash<QString, V>& of(uint64_t s)
    {
        if (serial != s)
        {
            map.clear();
            serial = s;
        }
        return map;
    }
};

} // namespace

GameData::Private::Private() : serial(privateSerials.fetch_add(1)) {}

QJsonObject GameData::Private::dataJson(const QString& path) const
{
    thread_local ThreadCache<QJsonObject> local;
    QHash<QString, QJsonObject>& mine = local.of(serial);
    auto hit = mine.constFind(path);
    if (hit != mine.constEnd())
        return hit.value();
    const QJsonObject o = dataJsonShared(path);
    mine.insert(path, o);
    return o;
}

QJsonObject GameData::Private::dataJsonShared(const QString& path) const
{
    const QString id = normalizeId(path);
    {
        QMutexLocker lock(&jsonMutex);
        auto it = jsonCache.constFind(id);
        if (it != jsonCache.constEnd())
            return it.value();
    }
    const int colon = id.indexOf(':');
    bool ok;
    const QJsonObject o = readJson(files, QStringLiteral("data/%1/%2.json").arg(id.left(colon), id.mid(colon + 1)), &ok).toObject();
    QMutexLocker lock(&jsonMutex);
    jsonCache.insert(id, o);
    return o;
}

std::shared_ptr<const Template> GameData::Private::templ(const QString& name) const
{
    thread_local ThreadCache<std::shared_ptr<const Template>> local;
    QHash<QString, std::shared_ptr<const Template>>& mine = local.of(serial);
    auto hit = mine.constFind(name);
    if (hit != mine.constEnd())
        return hit.value();
    std::shared_ptr<const Template> t = templShared(name);
    mine.insert(name, t);
    return t;
}

std::shared_ptr<const Template> GameData::Private::templShared(const QString& name) const
{
    QString id = normalizeId(name);
    {
        QMutexLocker lock(&templateMutex);
        auto it = templates.constFind(id);
        if (it != templates.constEnd())
            return it.value();
    }
    const int colon = id.indexOf(':');
    const QString file = QStringLiteral("data/%1/structure/%2.nbt").arg(id.left(colon), id.mid(colon + 1));
    QByteArray data;
    auto t = std::make_shared<Template>();
    QString err;
    std::shared_ptr<const Template> out;
    if (files.read(file, &data) && readTemplate(data, t.get(), &err))
        out = t;
    QMutexLocker lock(&templateMutex);
    templates.insert(id, out);
    return out;
}

GameData::GameData() : d(new Private) {}
GameData::~GameData() {}

int GameData::newestVersion()
{
    // (26.4: measured against servers of its release candidate)
    return MC_26_4;
}

bool GameData::versionSupported(int mc)
{
    return mc >= MC_1_21_1 && mc <= newestVersion();
}

QString GameData::versionRange()
{
    // (the oldest version from versionSupported(), not written by hand)
    return QStringLiteral("%1 to %2").arg(QLatin1String(mc2str(MC_1_21_1)),
        QLatin1String(mc2str(newestVersion())));
}

std::shared_ptr<const GameData> GameData::load(int mc, const QString& path, QString *error)
{
    if (!versionSupported(mc))
    {
        *error = QStringLiteral("The loot analysis is known for Minecraft %1.").arg(versionRange());
        return nullptr;
    }
    std::shared_ptr<GameData> gd(new GameData);
    Private *d = gd->d.get();
    d->mc = mc;
    QString err;
    if (!d->files.open(path, &err))
    {
        *error = QStringLiteral("The game files cannot be read: %1").arg(err);
        return nullptr;
    }
    // 1.21+ names the folder loot_table; older data used loot_tables
    const QString lootDir = QStringLiteral("data/minecraft/loot_table/");
    if (d->files.list(lootDir + QStringLiteral("chests/")).isEmpty())
    {
        *error = QStringLiteral("The game files have no chest loot tables.");
        return nullptr;
    }
    d->assets = d->files.has(QStringLiteral("assets/minecraft/lang/en_us.json"));

    d->bookItem = d->intern(QStringLiteral("minecraft:book"));
    d->enchantedBookItem = d->intern(QStringLiteral("minecraft:enchanted_book"));
    d->stewItem = d->intern(QStringLiteral("minecraft:suspicious_stew"));

    Tags itemTags(d->files, QStringLiteral("item"));
    Tags enchantTags(d->files, QStringLiteral("enchantment"));
    Tags instrumentTags(d->files, QStringLiteral("instrument"));

    // enchantments: the registry in id order
    const QString enchDir = QStringLiteral("data/minecraft/enchantment/");
    QStringList enchFiles = d->files.list(enchDir);
    for (const QString& f : enchFiles)
    {
        if (!f.endsWith(QLatin1String(".json")) || f.mid(enchDir.size()).contains(QLatin1Char('/')))
            continue;
        QString id = QStringLiteral("minecraft:") + f.mid(enchDir.size()).chopped(5);
        d->enchantIndex.insert(id, (int) d->enchants.size());
        EnchantDef e;
        e.id = id;
        d->enchants.push_back(e);
    }
    std::vector<QStringList> exclusive(d->enchants.size());
    for (size_t i = 0; i < d->enchants.size(); i++)
    {
        EnchantDef& e = d->enchants[i];
        bool ok;
        QJsonObject o = readJson(d->files, enchDir + e.id.mid(10) + QStringLiteral(".json"), &ok).toObject();
        e.weight = o.value(QLatin1String("weight")).toInt(1);
        e.maxLevel = o.value(QLatin1String("max_level")).toInt(1);
        QJsonObject mn = o.value(QLatin1String("min_cost")).toObject();
        QJsonObject mx = o.value(QLatin1String("max_cost")).toObject();
        e.minBase = mn.value(QLatin1String("base")).toInt();
        e.minPer = mn.value(QLatin1String("per_level_above_first")).toInt();
        e.maxBase = mx.value(QLatin1String("base")).toInt();
        e.maxPer = mx.value(QLatin1String("per_level_above_first")).toInt();
        for (const QString& it : holderSet(o.value(QLatin1String("supported_items")), itemTags))
            d->intern(it);
        for (const QString& it : holderSet(o.value(QLatin1String("primary_items")), itemTags))
            d->intern(it);
        exclusive[i] = holderSet(o.value(QLatin1String("exclusive_set")), enchantTags);
    }

    // loot tables: every table of structure containers (chests/, and the
    // dispensers/, pots/ and barrels/ of newer versions) and what they refer to
    Parser parser(d, itemTags, enchantTags, instrumentTags);
    QStringList todo;
    for (const char *dir : {"chests/", "dispensers/", "pots/", "barrels/"})
        for (const QString& f : d->files.list(lootDir + QLatin1String(dir)))
            if (f.endsWith(QLatin1String(".json")))
                todo.append(QStringLiteral("minecraft:") + f.mid(lootDir.size()).chopped(5));
    while (!todo.isEmpty())
    {
        QString id = todo.takeFirst();
        if (d->tableIndex.contains(id))
            continue;
        int c = id.indexOf(QLatin1Char(':'));
        bool ok;
        QJsonValue v = readJson(d->files, QStringLiteral("data/%1/loot_table/%2.json").arg(id.left(c), id.mid(c + 1)), &ok);
        if (!ok)
            continue;   // a missing nested table produces nothing, like in the game
        d->tableIndex.insert(id, (int) d->tables.size());
        d->tables.emplace_back(new Table(parser.table(v.toObject(), id)));
        todo.append(parser.pending);
        parser.pending.clear();
    }
    std::function<void(Entry&)> resolve = [&](Entry& e) {
        for (const QString& id : e.tableIds)
        {
            int i = d->tableIndex.value(id, -1);
            if (i >= 0)
                e.tables.push_back(d->tables[(size_t) i].get());
        }
        if (e.inlineTable)
            for (Pool& p : e.inlineTable->pools)
                for (Entry& c : p.entries)
                    resolve(c);
        for (Entry& c : e.children)
            resolve(c);
    };
    for (auto& t : d->tables)
        for (Pool& p : t->pools)
            for (Entry& e : p.entries)
                resolve(e);
    prepareTables(d);

    // the items are known now: membership tables of the enchantments
    const size_t nitems = (size_t) d->itemIds.size();
    for (size_t i = 0; i < d->enchants.size(); i++)
    {
        EnchantDef& e = d->enchants[i];
        bool ok;
        QJsonObject o = readJson(d->files, enchDir + e.id.mid(10) + QStringLiteral(".json"), &ok).toObject();
        e.supported.assign(nitems, 0);
        for (const QString& it : holderSet(o.value(QLatin1String("supported_items")), itemTags))
            e.supported[(size_t) d->itemIndex.value(it)] = 1;
        if (o.contains(QLatin1String("primary_items")))
        {
            e.primary.assign(nitems, 0);
            for (const QString& it : holderSet(o.value(QLatin1String("primary_items")), itemTags))
                e.primary[(size_t) d->itemIndex.value(it)] = 1;
        }
        e.exclusive.assign(d->enchants.size(), 0);
        for (const QString& x : exclusive[i])
        {
            int k = d->enchantIndex.value(x, -1);
            if (k >= 0)
                e.exclusive[(size_t) k] = 1;
        }
    }

    // structures: index within their generation step, registry in id order
    {
        static const char *const steps[] = {
            "raw_generation", "lakes", "local_modifications", "underground_structures",
            "surface_structures", "strongholds", "underground_ores", "underground_decoration",
            "fluid_springs", "vegetal_decoration", "top_layer_modification",
        };
        const QString dir = QStringLiteral("data/minecraft/worldgen/structure/");
        QHash<int, int> count;
        for (const QString& f : d->files.list(dir))
        {
            if (!f.endsWith(QLatin1String(".json")) || f.mid(dir.size()).contains(QLatin1Char('/')))
                continue;
            bool ok;
            QJsonObject o = readJson(d->files, f, &ok).toObject();
            QString step = o.value(QLatin1String("step")).toString();
            int s = -1;
            for (int k = 0; k < 11; k++)
                if (step == QLatin1String(steps[k]))
                    s = k;
            if (s < 0)
                continue;
            QString id = QStringLiteral("minecraft:") + f.mid(dir.size()).chopped(5);
            d->structureFeatures.insert(id, std::make_pair(count[s]++, s));
        }
    }

    if (d->assets)
    {
        bool ok;
        QJsonObject o = readJson(d->files, QStringLiteral("assets/minecraft/lang/en_us.json"), &ok).toObject();
        for (auto it = o.constBegin(); it != o.constEnd(); ++it)
        {
            const QString& k = it.key();
            if (k.startsWith(QLatin1String("item.minecraft.")) || k.startsWith(QLatin1String("block.minecraft.")) ||
                k.startsWith(QLatin1String("enchantment.minecraft.")) ||
                k.startsWith(QLatin1String("effect.minecraft.")))
                d->lang.insert(k, it.value().toString());
        }
    }
    return gd;
}

int GameData::mc() const { return d->mc; }
bool GameData::hasAssets() const { return d->assets; }
int GameData::itemCount() const { return d->itemIds.size(); }
QString GameData::itemId(int item) const { return item >= 0 && item < d->itemIds.size() ? d->itemIds[item] : QString(); }
int GameData::itemIndex(const QString& id) const { return d->itemIndex.value(normalizeId(id), -1); }

int GameData::maxStackSize(int item) const
{
    return item >= 0 && item < (int) d->itemProps.size() ? d->itemProps[(size_t) item].stack : 64;
}

int GameData::maxDamage(int item) const
{
    return item >= 0 && item < (int) d->itemProps.size() ? d->itemProps[(size_t) item].maxDamage : 0;
}

static QString prettyId(const QString& id)
{
    QString path = id.mid(id.indexOf(QLatin1Char(':')) + 1);
    QStringList words = path.split(QLatin1Char('_'), Qt::SkipEmptyParts);
    for (QString& w : words)
        w[0] = w[0].toUpper();
    return words.join(QLatin1Char(' '));
}

QString GameData::itemName(int item) const
{
    QString id = itemId(item);
    QString path = id.mid(id.indexOf(QLatin1Char(':')) + 1);
    auto it = d->lang.constFind(QStringLiteral("item.minecraft.") + path);
    if (it == d->lang.constEnd())
        it = d->lang.constFind(QStringLiteral("block.minecraft.") + path);
    return it != d->lang.constEnd() ? it.value() : prettyId(id);
}

int GameData::enchantmentCount() const { return (int) d->enchants.size(); }

QString GameData::enchantmentId(int id) const
{
    return id >= 0 && id < (int) d->enchants.size() ? d->enchants[(size_t) id].id : QString();
}

QString GameData::enchantmentName(int id) const
{
    QString eid = enchantmentId(id);
    auto it = d->lang.constFind(QStringLiteral("enchantment.minecraft.") + eid.mid(eid.indexOf(QLatin1Char(':')) + 1));
    return it != d->lang.constEnd() ? it.value() : prettyId(eid);
}

int GameData::enchantmentMaxLevel(int id) const
{
    return id >= 0 && id < (int) d->enchants.size() ? d->enchants[(size_t) id].maxLevel : 0;
}

std::vector<int> GameData::lootItems() const
{
    std::vector<char> seen((size_t) d->itemIds.size(), 0);
    std::function<void(const Entry&)> walk = [&](const Entry& e) {
        if (e.kind == Entry::ITEM && e.item >= 0)
            seen[(size_t) e.item] = 1;
        for (int i : e.items)
            seen[(size_t) i] = 1;
        for (const Entry& c : e.children)
            walk(c);
        if (e.inlineTable)
            for (const Pool& p : e.inlineTable->pools)
                for (const Entry& c : p.entries)
                    walk(c);
    };
    for (const auto& t : d->tables)
        for (const Pool& p : t->pools)
            for (const Entry& e : p.entries)
                walk(e);
    // books become enchanted books
    if (d->bookItem >= 0 && seen[(size_t) d->bookItem])
        seen[(size_t) d->enchantedBookItem] = 1;
    std::vector<int> out;
    for (size_t i = 0; i < seen.size(); i++)
        if (seen[i])
            out.push_back((int) i);
    return out;
}

std::vector<int> GameData::tableItems(int table) const
{
    std::vector<int> out;
    if (table < 0 || table >= (int) d->tables.size())
        return out;
    std::vector<char> seen((size_t) d->itemIds.size(), 0);
    std::vector<const Table*> visited;
    std::function<void(const Table&)> walkTable;
    std::function<void(const Entry&)> walk = [&](const Entry& e) {
        if (e.kind == Entry::ITEM && e.item >= 0)
            seen[(size_t) e.item] = 1;
        for (int i : e.items)
            seen[(size_t) i] = 1;
        for (const Entry& c : e.children)
            walk(c);
        for (const Table *t : e.tables)
            walkTable(*t);
        if (e.inlineTable)
            walkTable(*e.inlineTable);
    };
    walkTable = [&](const Table& t) {
        if (std::find(visited.begin(), visited.end(), &t) != visited.end())
            return;
        visited.push_back(&t);
        for (const Pool& p : t.pools)
            for (const Entry& e : p.entries)
                walk(e);
    };
    walkTable(*d->tables[(size_t) table]);
    if (d->bookItem >= 0 && seen[(size_t) d->bookItem])
        seen[(size_t) d->enchantedBookItem] = 1;
    for (size_t i = 0; i < seen.size(); i++)
        if (seen[i])
            out.push_back((int) i);
    return out;
}

int GameData::tableIndex(const QString& id) const { return d->tableIndex.value(normalizeId(id), -1); }

QString GameData::tableId(int table) const
{
    return table >= 0 && table < (int) d->tables.size() ? d->tables[(size_t) table]->id : QString();
}

int GameData::tableCount() const
{
    return (int) d->tables.size();
}

bool GameData::structureFeature(const QString& id, int *index, int *step) const
{
    auto it = d->structureFeatures.constFind(normalizeId(id));
    if (it == d->structureFeatures.constEnd())
        return false;
    *index = it.value().first;
    *step = it.value().second;
    return true;
}

//==============================================================================
// Item textures
//==============================================================================

QImage GameData::itemIcon(int item) const
{
    if (!d->assets || item < 0 || item >= d->itemIds.size())
        return QImage();
    {
        QMutexLocker lock(&d->iconMutex);
        auto it = d->icons.constFind(item);
        if (it != d->icons.constEnd())
            return it.value();
    }
    QImage img = d->loadIcon(item);
    QMutexLocker lock(&d->iconMutex);
    d->icons.insert(item, img);
    return img;
}

namespace
{
QString assetPath(const QString& id, const QString& kind, const QString& ext)
{
    QString n = normalizeId(id);
    int c = n.indexOf(QLatin1Char(':'));
    return QStringLiteral("assets/%1/%2/%3%4").arg(n.left(c), kind, n.mid(c + 1), ext);
}

// the first model id of an item definition (assets/<ns>/items/<id>.json)
QString firstModel(const QJsonValue& v)
{
    if (v.isObject())
    {
        QJsonObject o = v.toObject();
        if (o.value(QLatin1String("type")).toString().endsWith(QLatin1String("model")) &&
            o.value(QLatin1String("model")).isString())
            return o.value(QLatin1String("model")).toString();
        // prefer the fallback of selections
        for (const char *key : {"fallback", "on_false", "model", "cases", "entries", "models"})
        {
            if (o.contains(QLatin1String(key)))
            {
                QString m = firstModel(o.value(QLatin1String(key)));
                if (!m.isEmpty())
                    return m;
            }
        }
        for (auto it = o.constBegin(); it != o.constEnd(); ++it)
        {
            QString m = firstModel(it.value());
            if (!m.isEmpty())
                return m;
        }
    }
    else if (v.isArray())
    {
        for (const QJsonValue& e : v.toArray())
        {
            QString m = firstModel(e);
            if (!m.isEmpty())
                return m;
        }
    }
    return QString();
}
} // namespace

QImage GameData::Private::loadIcon(int item) const
{
    const QString id = itemIds[item];
    QString model;
    bool ok;
    QJsonValue def = readJson(files, assetPath(id, QStringLiteral("items"), QStringLiteral(".json")), &ok);
    if (ok)
        model = firstModel(def.toObject().value(QLatin1String("model")));
    if (model.isEmpty())
        model = QStringLiteral("minecraft:item/") + id.mid(id.indexOf(QLatin1Char(':')) + 1);
    // the textures along the parent chain, the child's first
    QHash<QString, QString> tex;
    QString m = model;
    for (int depth = 0; depth < 8 && !m.isEmpty(); depth++)
    {
        QJsonObject o = readJson(files, assetPath(m, QStringLiteral("models"), QStringLiteral(".json")), &ok).toObject();
        if (!ok)
            break;
        QJsonObject t = o.value(QLatin1String("textures")).toObject();
        for (auto it = t.constBegin(); it != t.constEnd(); ++it)
            if (!tex.contains(it.key()))
                tex.insert(it.key(), it.value().toString());
        m = o.value(QLatin1String("parent")).toString();
        if (m.startsWith(QLatin1String("builtin/")))
            break;
    }
    auto deref = [&](QString v) {
        for (int k = 0; k < 8 && v.startsWith(QLatin1Char('#')); k++)
            v = tex.value(v.mid(1));
        return v;
    };
    QStringList layers;
    for (int k = 0; k < 4; k++)
    {
        QString v = deref(tex.value(QStringLiteral("layer%1").arg(k)));
        if (!v.isEmpty())
            layers.append(v);
    }
    if (layers.isEmpty())
    {
        for (const char *key : {"all", "side", "front", "top", "texture", "cross", "particle"})
        {
            QString v = deref(tex.value(QLatin1String(key)));
            if (!v.isEmpty())
            {
                layers.append(v);
                break;
            }
        }
    }
    bool fallback = layers.isEmpty();
    if (fallback)
    {
        QString path = id.mid(id.indexOf(QLatin1Char(':')) + 1);
        layers << QStringLiteral("minecraft:item/") + path << QStringLiteral("minecraft:block/") + path;
    }
    QImage out(16, 16, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    bool any = false;
    QPainter p(&out);
    for (const QString& l : layers)
    {
        QByteArray png;
        if (!files.read(assetPath(l, QStringLiteral("textures"), QStringLiteral(".png")), &png))
            continue;
        QImage img;
        if (!img.loadFromData(png, "PNG") || img.width() <= 0)
            continue;
        if (img.height() > img.width())     // animation strip: first frame
            img = img.copy(0, 0, img.width(), img.width());
        p.drawImage(QRect(0, 0, 16, 16), img);
        any = true;
        if (fallback)
            break;  // candidates, not layers: the first that exists
    }
    p.end();
    return any ? out : QImage();
}

} // namespace loot

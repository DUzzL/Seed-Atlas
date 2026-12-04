// Evaluation of loot tables, following the game's code step by step (every
// random draw in the same order): LootTable.fill / getRandomItems,
// LootPool.addRandomItems, the entries, conditions and functions, and
// EnchantmentHelper.selectEnchantment.

#include "lootinternal.h"

#include <unordered_map>

#include "rng.h"

#include <cmath>
#include <climits>

namespace loot
{

namespace
{

// LegacyRandomSource (java.util.Random), which RandomSource.create(seed)
// returns for a nonzero LootTableSeed.
struct Rand
{
    uint64_t s;
    explicit Rand(int64_t seed) { ::setSeed(&s, (uint64_t) seed); }
    int nextInt(int n) { return n > 0 ? ::nextInt(&s, n) : 0; }
    float nextFloat() { return ::nextFloat(&s); }
    bool nextBoolean() { return ::next(&s, 1) != 0; }
};

// Mth.nextInt / Mth.nextFloat: no draw if the range is empty
inline int mthNextInt(Rand& r, int lo, int hi) { return lo >= hi ? lo : r.nextInt(hi - lo + 1) + lo; }
inline float mthNextFloat(Rand& r, float lo, float hi) { return lo >= hi ? lo : r.nextFloat() * (hi - lo) + lo; }

// Math.round(float)
inline int javaRound(float f)
{
    if (std::isnan(f))
        return 0;
    double v = std::floor((double) f + 0.5);
    if (v >= (double) INT_MAX) return INT_MAX;
    if (v <= (double) INT_MIN) return INT_MIN;
    return (int) v;
}

inline int floorInt(float f) { return (int) std::floor(f); }

struct Sink
{
    const Funcs *funcs;
    const Sink *next;
    std::vector<Item> *out;     // the end: LootTable.createStackSplitter
};

typedef PoolLeaf Leaf;

class Eval
{
public:
    Eval(const GameData::Private *d, int64_t seed, QStringList *issues)
        : d(d), r(seed), issues(issues) {}

    const GameData::Private *d;
    Rand r;
    QStringList *issues;
    int depth = 0;

    void issue(const QString& s)
    {
        if (issues && !issues->contains(s))
            issues->append(s);
    }

    // number providers (luck is 0 for chests opened by anyone without the
    // luck attribute; the game passes the player's luck, see README)
    int getInt(const Num& n)
    {
        switch (n.kind)
        {
        case Num::CONST: return javaRound(n.value);
        case Num::UNIFORM: { int lo = getInt(*n.a); int hi = getInt(*n.b); return mthNextInt(r, lo, hi); }
        case Num::BINOMIAL:
        {
            int cnt = getInt(*n.a);
            float p = getFloat(*n.b);
            int k = 0;
            for (int i = 0; i < cnt; i++)
                if (r.nextFloat() < p)
                    k++;
            return k;
        }
        default:
            issue(QStringLiteral("number provider %1").arg(n.bad));
            return 0;
        }
    }

    float getFloat(const Num& n)
    {
        switch (n.kind)
        {
        case Num::CONST: return n.value;
        case Num::UNIFORM: { float lo = getFloat(*n.a); float hi = getFloat(*n.b); return mthNextFloat(r, lo, hi); }
        case Num::BINOMIAL: return (float) getInt(n);
        default:
            issue(QStringLiteral("number provider %1").arg(n.bad));
            return 0;
        }
    }

    bool test(const Cond& c)
    {
        switch (c.kind)
        {
        case Cond::TRUE_: return true;
        case Cond::CHANCE: { float p = getFloat(c.chance); return r.nextFloat() < p; }
        case Cond::INVERTED: return !test(c.terms[0]);
        case Cond::ALL_OF:
            for (const Cond& t : c.terms)
                if (!test(t))
                    return false;
            return true;
        case Cond::ANY_OF:
            for (const Cond& t : c.terms)
                if (test(t))
                    return true;
            return false;
        default:
            // needs the world (biome, position, ...): taken as met
            issue(QStringLiteral("condition %1 (taken as met)").arg(c.bad));
            return true;
        }
    }

    bool testAll(const std::vector<Cond>& cs)
    {
        for (const Cond& c : cs)
            if (!test(c))
                return false;
        return true;
    }

    const ItemProps& props(int item) const { return d->itemProps[(size_t) item]; }

    void addEnchant(Item& it, int e, int level)
    {
        for (Enchant& x : it.enchants)
        {
            if (x.id == e)
            {   // ItemEnchantments.Mutable.upgrade
                if (level > x.level)
                    x.level = level;
                return;
            }
        }
        it.enchants.push_back(Enchant{e, level});
    }

    bool isPrimary(const EnchantDef& e, int item) const
    {
        if (!e.supported[(size_t) item])
            return false;
        return e.primary.empty() || e.primary[(size_t) item];
    }

    struct Inst { int e, level; };

    // EnchantmentHelper.enchantItem / selectEnchantment
    void enchantWithLevels(Item& it, int cost, const Func& f)
    {
        const bool isBook = it.item == d->bookItem;
        const int value = props(it.item).enchantable;
        std::vector<Inst> results;
        if (value > 0)
        {
            cost += 1 + r.nextInt(value / 4 + 1) + r.nextInt(value / 4 + 1);
            volatile float a = r.nextFloat();
            volatile float b = r.nextFloat();
            volatile float span = (a + b - 1.0f) * 0.15f;
            volatile float fc = (float) cost * span;
            volatile float sum = (float) cost + fc;
            cost = javaRound(sum);
            if (cost < 1)
                cost = 1;
            // The candidates (EnchantmentHelper.getAvailableEnchantmentResults)
            // depend only on the item, the cost and the options: kept per
            // thread, searches ask for the same ones again and again.
            struct Key
            {
                uint64_t serial; const Func *f; int item, cost;
                bool operator==(const Key& o) const { return serial == o.serial && f == o.f && item == o.item && cost == o.cost; }
            };
            struct KeyHash
            {
                size_t operator()(const Key& k) const
                {
                    return std::hash<uint64_t>()(k.serial * 31 + (uint64_t)(uintptr_t) k.f) ^
                        std::hash<int>()(k.item * 1000 + k.cost);
                }
            };
            thread_local std::unordered_map<Key, std::vector<Inst>, KeyHash> memo;
            if (memo.size() > 100000)
                memo.clear();
            const Key key{d->serial, &f, it.item, cost};
            auto found = memo.find(key);
            if (found == memo.end())
            {
                std::vector<Inst> list;
                auto consider = [&](int ei) {
                    const EnchantDef& e = d->enchants[(size_t) ei];
                    if (!isBook && !isPrimary(e, it.item))
                        return;
                    for (int lvl = e.maxLevel; lvl >= 1; lvl--)
                    {
                        if (cost >= e.minCost(lvl) && cost <= e.maxCost(lvl))
                        {
                            list.push_back(Inst{ei, lvl});
                            break;
                        }
                    }
                };
                if (f.allOptions)
                    for (int ei = 0; ei < (int) d->enchants.size(); ei++)
                        consider(ei);
                else
                    for (int ei : f.options)
                        consider(ei);
                found = memo.emplace(key, std::move(list)).first;
            }
            std::vector<Inst> avail = found->second;
            auto pick = [&]() {
                int total = 0;
                for (const Inst& x : avail)
                    total += d->enchants[(size_t) x.e].weight;
                if (total <= 0)
                    return;
                int sel = r.nextInt(total);
                for (const Inst& x : avail)
                {
                    sel -= d->enchants[(size_t) x.e].weight;
                    if (sel < 0)
                    {
                        results.push_back(x);
                        return;
                    }
                }
            };
            if (!avail.empty())
            {
                pick();
                while (r.nextInt(50) <= cost)
                {
                    if (!results.empty())
                    {   // Enchantment.areCompatible with the last one
                        const int last = results.back().e;
                        const EnchantDef& le = d->enchants[(size_t) last];
                        std::vector<Inst> keep;
                        for (const Inst& x : avail)
                        {
                            const EnchantDef& xe = d->enchants[(size_t) x.e];
                            if (x.e != last && !le.exclusive[(size_t) x.e] && !xe.exclusive[(size_t) last])
                                keep.push_back(x);
                        }
                        avail.swap(keep);
                    }
                    if (avail.empty())
                        break;
                    pick();
                    cost /= 2;
                }
            }
        }
        if (isBook)
        {   // new ItemStack(Items.ENCHANTED_BOOK): one book
            it.item = d->enchantedBookItem;
            it.count = 1;
            it.stored = true;
        }
        for (const Inst& x : results)
            addEnchant(it, x.e, x.level);
    }

    void enchantRandomly(Item& it, const Func& f)
    {
        const bool isBook = it.item == d->bookItem;
        const bool check = !isBook && f.onlyCompatible;
        std::vector<int> list;
        auto consider = [&](int ei) {
            if (!check || d->enchants[(size_t) ei].supported[(size_t) it.item])
                list.push_back(ei);
        };
        if (f.allOptions)
            for (int ei = 0; ei < (int) d->enchants.size(); ei++)
                consider(ei);
        else
            for (int ei : f.options)
                consider(ei);
        if (list.empty())
            return;
        int e = list[(size_t) r.nextInt((int) list.size())];
        int level = mthNextInt(r, 1, d->enchants[(size_t) e].maxLevel);
        if (isBook)
        {
            it.item = d->enchantedBookItem;
            it.count = 1;
            it.stored = true;
        }
        addEnchant(it, e, level);
    }

    static QString pretty(const QString& id)
    {
        QString path = id.mid(id.indexOf(QLatin1Char(':')) + 1);
        QStringList words = path.split(QLatin1Char('_'), Qt::SkipEmptyParts);
        for (QString& w : words)
            w[0] = w[0].toUpper();
        return words.join(QLatin1Char(' '));
    }

    void apply(const Func& f, Item& it)
    {
        if (!testAll(f.conds))
            return;
        switch (f.kind)
        {
        case Func::SET_COUNT:
        {
            int base = f.add ? it.count : 0;
            it.count = base + getInt(f.num);
            break;
        }
        case Func::LIMIT_COUNT:
        {
            int c = it.count;
            if (f.hasMin) { int lo = getInt(f.limMin); if (c < lo) c = lo; }
            if (f.hasMax) { int hi = getInt(f.limMax); if (c > hi) c = hi; }
            it.count = c;
            break;
        }
        case Func::ENCHANT_WITH_LEVELS:
            if (!it.empty())
                enchantWithLevels(it, getInt(f.num), f);
            break;
        case Func::ENCHANT_RANDOMLY:
            if (!it.empty())
                enchantRandomly(it, f);
            break;
        case Func::SET_ENCHANTMENTS:
            if (it.item == d->bookItem)
            {
                it.item = d->enchantedBookItem;
                it.stored = true;
            }
            for (const auto& se : f.setEnchants)
            {
                int cur = 0;
                for (const Enchant& x : it.enchants)
                    if (x.id == se.first)
                        cur = x.level;
                int lvl = (f.add ? cur : 0) + getInt(se.second);
                lvl = lvl < 0 ? 0 : lvl > 255 ? 255 : lvl;
                for (size_t k = 0; k < it.enchants.size(); k++)
                    if (it.enchants[k].id == se.first)
                        it.enchants.erase(it.enchants.begin() + (long) k);
                if (lvl > 0)
                    it.enchants.push_back(Enchant{se.first, lvl});
            }
            break;
        case Func::SET_DAMAGE:
        {
            const int maxDamage = props(it.item).maxDamage;
            if (maxDamage > 0)
            {
                volatile float base = f.add ? 1.0f - (float) it.damage / (float) maxDamage : 0.0f;
                volatile float v = getFloat(f.num) + base;
                float cl = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
                volatile float pct = 1.0f - cl;
                volatile float dmg = pct * (float) maxDamage;
                int dv = floorInt(dmg);
                it.damage = dv < 0 ? 0 : dv > maxDamage ? maxDamage : dv;
            }
            break;
        }
        case Func::SET_STEW_EFFECT:
            if (it.item == d->stewItem && !f.stewEffects.isEmpty())
            {
                int k = r.nextInt(f.stewEffects.size());
                int dur = getInt(f.stewDurations[(size_t) k]);
                Q_UNUSED(dur);
                QString name = d->lang.value(QStringLiteral("effect.minecraft.") +
                    f.stewEffects[k].mid(f.stewEffects[k].indexOf(QLatin1Char(':')) + 1), pretty(f.stewEffects[k]));
                it.detail = it.detail.isEmpty() ? name : it.detail + QStringLiteral(", ") + name;
            }
            break;
        case Func::SET_OMINOUS:
        {
            int a = getInt(f.num);
            a = a < 0 ? 0 : a > 4 ? 4 : a;
            it.detail = QStringLiteral("Bad Omen %1").arg(levelText(a + 1));
            break;
        }
        case Func::SET_INSTRUMENT:
            if (f.choices > 0)
            {
                int k = r.nextInt(f.choices);
                it.detail = k < f.stewEffects.size() ? pretty(f.stewEffects[k]) : QString();
            }
            break;
        case Func::SET_POTION:
            it.detail = pretty(f.text);
            break;
        case Func::EXPLORATION_MAP:
            it.detail = QStringLiteral("Explorer map (%1)").arg(pretty(f.text));
            issue(QStringLiteral("explorer maps need the structure search of the game"));
            break;
        case Func::FILTERED:
        {
            bool pass;
            if (f.filterBad)
            {
                issue(QStringLiteral("item filter (taken as passed)"));
                pass = true;
            }
            else if (f.filterMap)
            {
                issue(QStringLiteral("explorer maps need the structure search of the game"));
                pass = true;
            }
            else
            {
                pass = f.filterAnyItem;
                for (int x : f.filterItems)
                    pass |= x == it.item;
            }
            for (const Func& g : pass ? f.pass : f.fail)
                apply(g, it);
            break;
        }
        case Func::DISCARD:
            it.count = 0;
            break;
        case Func::SEQUENCE:
            for (const Func& g : f.seq)
                apply(g, it);
            break;
        case Func::NOOP:
            break;
        default:
            issue(QStringLiteral("loot function %1").arg(f.text));
            break;
        }
    }

    void deliver(Item it, const Sink *s)
    {
        for (; s; s = s->next)
        {
            if (s->funcs)
                for (const Func& f : *s->funcs)
                    apply(f, it);
            if (s->out)
            {
                const int max = it.item >= 0 ? props(it.item).stack : 64;
                if (it.count < max)
                    s->out->push_back(it);
                else
                {
                    int count = it.count;
                    while (count > 0)
                    {
                        Item c = it;
                        c.count = count < max ? count : max;
                        count -= c.count;
                        s->out->push_back(c);
                    }
                }
                return;
            }
        }
    }

    bool expand(const Entry& e, std::vector<Leaf>& out, const Funcs *const *chain, int nchain)
    {
        if (!testAll(e.conds))
            return false;
        const Funcs *sub[Leaf::MAXCHAIN];
        int nsub = 0;
        if (!e.funcs.empty() && nsub < Leaf::MAXCHAIN)
            sub[nsub++] = &e.funcs;
        for (int k = 0; k < nchain && nsub < Leaf::MAXCHAIN; k++)
            sub[nsub++] = chain[k];
        if (nsub == Leaf::MAXCHAIN)
            issue(QStringLiteral("entries nested too deeply"));
        auto leaf = [&](int element) {
            const int w = e.weight + floorInt((float) e.quality * 0.0f);
            if (w <= 0)
                return;
            Leaf l;
            l.e = &e;
            l.element = element;
            l.weight = w;
            l.nchain = nsub;
            for (int k = 0; k < nsub; k++)
                l.chain[k] = sub[k];
            out.push_back(l);
        };
        switch (e.kind)
        {
        case Entry::ITEM:
        case Entry::EMPTY:
            leaf(-1);
            return true;
        case Entry::TAG:
            if (e.expand)
                for (int k = 0; k < (int) e.items.size(); k++)
                    leaf(k);
            else
                leaf(-1);
            return true;
        case Entry::TABLE:
            if (e.expand)
                for (int k = 0; k < (int) e.tables.size() + (e.inlineTable ? 1 : 0); k++)
                    leaf(k);
            else
                leaf(-1);
            return true;
        case Entry::ALTERNATIVES:
            for (const Entry& c : e.children)
                if (expand(c, out, sub, nsub))
                    return true;
            return false;
        case Entry::GROUP:
            for (const Entry& c : e.children)
                expand(c, out, sub, nsub);
            return true;
        case Entry::SEQUENCE:
            for (const Entry& c : e.children)
                if (!expand(c, out, sub, nsub))
                    return false;
            return true;
        default:
            issue(QStringLiteral("loot entry %1").arg(e.bad));
            return false;
        }
    }

    void create(const Leaf& l, const Sink *sink)
    {
        Sink nodes[Leaf::MAXCHAIN];
        const Sink *head = sink;
        for (int k = l.nchain - 1; k >= 0; k--)
        {
            nodes[k] = Sink{l.chain[k], head, nullptr};
            head = &nodes[k];
        }
        const Entry& e = *l.e;
        switch (e.kind)
        {
        case Entry::ITEM:
        {
            Item it;
            it.item = e.item;
            it.count = 1;
            deliver(it, head);
            break;
        }
        case Entry::TAG:
            for (int k = 0; k < (int) e.items.size(); k++)
            {
                if (l.element >= 0 && k != l.element)
                    continue;
                Item it;
                it.item = e.items[(size_t) k];
                it.count = 1;
                deliver(it, head);
            }
            break;
        case Entry::TABLE:
        {
            int k = 0;
            for (const Table *t : e.tables)
            {
                if (l.element < 0 || k == l.element)
                    table(*t, head);
                k++;
            }
            if (e.inlineTable && (l.element < 0 || k == l.element))
                table(*e.inlineTable, head);
            break;
        }
        default:
            break;
        }
    }

    void pool(const Pool& p, const Sink *sink)
    {
        if (!testAll(p.conds))
            return;
        Sink ps{&p.funcs, sink, nullptr};
        int rolls = getInt(p.rolls);
        rolls += floorInt(getFloat(p.bonus) * 0.0f);
        if (p.fixedLeaves)
        {   // the same draws as below: expanding the entries draws nothing
            for (int i = 0; i < rolls; i++)
            {
                if (p.total == 0 || p.leaves.empty())
                    continue;
                if (p.leaves.size() == 1)
                {
                    create(p.leaves[0], &ps);
                    continue;
                }
                int sel = r.nextInt(p.total);
                for (const Leaf& l : p.leaves)
                {
                    sel -= l.weight;
                    if (sel < 0)
                    {
                        create(l, &ps);
                        break;
                    }
                }
            }
            return;
        }
        std::vector<Leaf> leaves;
        for (int i = 0; i < rolls; i++)
        {
            leaves.clear();
            int total = 0;
            for (const Entry& e : p.entries)
            {
                size_t before = leaves.size();
                expand(e, leaves, nullptr, 0);
                for (size_t k = before; k < leaves.size(); k++)
                    total += leaves[k].weight;
            }
            if (total == 0 || leaves.empty())
                continue;
            if (leaves.size() == 1)
            {
                create(leaves[0], &ps);
                continue;
            }
            int sel = r.nextInt(total);
            for (const Leaf& l : leaves)
            {
                sel -= l.weight;
                if (sel < 0)
                {
                    create(l, &ps);
                    break;
                }
            }
        }
    }

    void table(const Table& t, const Sink *sink)
    {
        if (depth > 32)
        {
            issue(QStringLiteral("loot tables refer to each other"));
            return;
        }
        depth++;
        Sink ts{&t.funcs, sink, nullptr};
        for (const Pool& p : t.pools)
            pool(p, &ts);
        depth--;
    }

    template <class T> void shuffle(std::vector<T>& list)
    {   // Util.shuffle
        for (int i = (int) list.size(); i > 1; i--)
        {
            int j = r.nextInt(i);
            std::swap(list[(size_t) i - 1], list[(size_t) j]);
        }
    }

    // LootTable.shuffleAndSplitItems
    void shuffleAndSplit(std::vector<Item>& result, int available)
    {
        std::vector<Item> keep, splittable;
        for (const Item& it : result)
        {
            if (it.empty())
                continue;
            if (it.count > 1)
                splittable.push_back(it);
            else
                keep.push_back(it);
        }
        result.swap(keep);
        while (available - (int) result.size() - (int) splittable.size() > 0 && !splittable.empty())
        {
            int idx = mthNextInt(r, 0, (int) splittable.size() - 1);
            Item stack = splittable[(size_t) idx];
            splittable.erase(splittable.begin() + idx);
            int remove = mthNextInt(r, 1, stack.count / 2);
            Item copy = stack;
            copy.count = remove < stack.count ? remove : stack.count;
            stack.count -= copy.count;
            if (stack.count > 1 && r.nextBoolean())
                splittable.push_back(stack);
            else
                result.push_back(stack);
            if (copy.count > 1 && r.nextBoolean())
                splittable.push_back(copy);
            else
                result.push_back(copy);
        }
        result.insert(result.end(), splittable.begin(), splittable.end());
        shuffle(result);
    }
};

// Whether expanding the entries of a pool can draw a random number or
// report an issue: only conditions draw, and entries of unknown types report.
bool entriesFixed(const std::vector<Entry>& entries)
{
    for (const Entry& e : entries)
    {
        if (!e.conds.empty() || e.kind == Entry::BAD)
            return false;
        if (!entriesFixed(e.children))
            return false;
    }
    return true;
}

void prepareTable(const GameData::Private *d, Table& t)
{
    for (Pool& p : t.pools)
    {
        for (Entry& e : p.entries)
            if (e.inlineTable)
                prepareTable(d, *e.inlineTable);
        p.fixedLeaves = false;
        p.leaves.clear();
        p.total = 0;
        if (!entriesFixed(p.entries))
            continue;
        // expand once; the random must stay untouched and nothing be reported
        QStringList issues;
        Eval ev(d, 1, &issues);
        const uint64_t before = ev.r.s;
        std::vector<Leaf> leaves;
        int total = 0;
        for (const Entry& e : p.entries)
        {
            size_t first = leaves.size();
            ev.expand(e, leaves, nullptr, 0);
            for (size_t k = first; k < leaves.size(); k++)
                total += leaves[k].weight;
        }
        if (ev.r.s != before || !issues.isEmpty())
            continue;
        p.leaves = std::move(leaves);
        p.total = total;
        p.fixedLeaves = true;
    }
}

} // namespace

void prepareTables(GameData::Private *d)
{
    for (auto& t : d->tables)
        prepareTable(d, *t);
}

void GameData::generate(int table, int64_t seed, std::vector<Item> *items, QStringList *issues) const
{
    items->clear();
    if (table < 0 || table >= (int) d->tables.size())
        return;
    Eval ev(d.get(), seed, issues);
    Sink root{nullptr, nullptr, items};
    ev.table(*d->tables[(size_t) table], &root);
}

void GameData::fill(int table, int64_t seed, std::vector<Item> *contents, QStringList *issues, int slotCount) const
{
    contents->assign((size_t) std::max(1, slotCount), Item());
    if (table < 0 || table >= (int) d->tables.size())
        return;
    Eval ev(d.get(), seed, issues);
    std::vector<Item> items;
    Sink root{nullptr, nullptr, &items};
    ev.table(*d->tables[(size_t) table], &root);
    std::vector<int> free;
    for (int i = 0; i < (int) contents->size(); i++)
        free.push_back(i);
    ev.shuffle(free);
    ev.shuffleAndSplit(items, (int) free.size());
    for (const Item& it : items)
    {
        if (free.empty())
        {
            ev.issue(QStringLiteral("more items than contents (the game drops the rest)"));
            break;
        }
        int slot = free.back();
        free.pop_back();
        (*contents)[(size_t) slot] = it.empty() ? Item() : it;
    }
}

} // namespace loot

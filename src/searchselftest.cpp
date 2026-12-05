// seed-atlas --search-self-test [report]: checks of the Seed Finder's search
// (SearchMaster) without a window, run by app-tests.sh:
//  - the run over the search space from an origin: every search type goes
//    from a random or given origin to the end of its space, wraps and stops at
//    the origin; no seed is left out, none is reported twice in a run without
//    stops, and runs that are stopped and resumed find the same seeds;
//  - the empty cells of the result columns: of the two branches of an OR only
//    the one that met the conditions has a value, a condition under a NOT none.
// (The values against the analysis tools are checked in mcp-test.py, the
// spawn as the center against the search built by hand in app-tests.sh.)

#include "searchselftest.h"

#include "config.h"
#include "search.h"
#include "searchthread.h"
#include "lootview.h"
#include "loot/loot.h"

#include "seedatlas-engine/util.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QRandomGenerator>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <unordered_set>

namespace {

struct Run
{
    std::vector<uint64_t> raw;          // all reported seeds, in order
    std::vector<std::vector<double>> values; // their values (if any)
    bool started = false;
    bool done = false;
    uint64_t resume = 0;                // where the run would continue
    bool hasOrigin = false;
    uint64_t origin = 0;
    uint64_t firstSeed = 0;             // the seed the run started at
    qint64 ms = 0;
};

// Runs a search until it is done, or stops it after @stopMs milliseconds or
// @stopCount results (when >= 0). The position to resume from is the last
// one getProgress() reported while workers ran, as in the Seed Finder.
Run runSearch(const Session& s, qint64 stopMs = -1, qint64 stopCount = -1,
    const QSet<uint64_t>& known = QSet<uint64_t>())
{
    Run r;
    SearchMaster m(nullptr);
    if (!m.set(nullptr, s))
        return r;
    m.knownResults = known; // (the Seed Finder: its result list, with stoponres)
    QEventLoop loop;
    bool finished = false;
    QObject::connect(&m, &SearchMaster::searchResults, &loop,
            [&](QVector<uint64_t> seeds, QVector<double> values) {
        r.raw.insert(r.raw.end(), seeds.begin(), seeds.end());
        const qsizetype n = (qsizetype) m.valuecols.size();
        for (qsizetype i = 0; n && i < seeds.size(); i++)
            r.values.push_back(values.size() == n * seeds.size()
                ? std::vector<double>(values.begin() + i*n, values.begin() + (i+1)*n)
                : std::vector<double>(n, NAN));
        if (stopCount >= 0 && (qint64)r.raw.size() >= stopCount)
            QTimer::singleShot(0, &loop, [&]() { m.stopSearch(); });
    });
    QObject::connect(&m, &SearchMaster::searchFinish, &loop, [&](bool done) {
        if (finished)
            return;
        finished = true;
        r.done = done;
        loop.quit();
    });
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&]() {
        QString st;
        uint64_t prog, end, seed;
        qreal mn, avg, mx;
        if (m.getProgress(&st, &prog, &end, &seed, &mn, &avg, &mx))
            r.resume = seed;
    });
    QElapsedTimer clock;
    clock.start();
    m.startSearch();
    r.started = true;
    r.hasOrigin = m.hasOrigin;
    r.origin = m.origin;
    r.firstSeed = m.startSeed;
    r.resume = m.startSeed;
    poll.start(5);
    if (stopMs >= 0)
        QTimer::singleShot(stopMs, &loop, [&]() { m.stopSearch(); });
    if (!finished)
        loop.exec();
    poll.stop();
    r.ms = clock.elapsed();
    if (r.done)
        r.resume = m.seed;
    return r;
}

// a condition that every seed meets (an OR without branches)
Condition allPass()
{
    Condition c;
    memset(&c, 0, sizeof(c));
    c.version = Condition::VER_CURRENT;
    c.type = F_LOGIC_OR;
    c.save = 1;
    return c;
}

std::vector<Condition> exampleConditions(const QString& name)
{
    std::vector<Condition> cv;
    QFile f(":/examples/" + name + ".txt");
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return cv;
    QTextStream in(&f);
    while (!in.atEnd())
    {
        QString line = in.readLine();
        Condition c;
        if (line.startsWith("#Cond:") && c.readHex(line.mid(6).trimmed()))
            cv.push_back(c);
    }
    return cv;
}

struct Checker
{
    QTextStream& out;
    int fails = 0;
    void check(bool ok, const QString& what)
    {
        out << (ok ? "ok: " : "FAIL: ") << what << "\n";
        out.flush();
        if (!ok)
            fails++;
    }
};

size_t duplicates(const std::vector<uint64_t>& v)
{
    std::unordered_set<uint64_t> seen;
    size_t d = 0;
    for (uint64_t s : v)
        d += !seen.insert(s).second;
    return d;
}

Session baseSession(int mc, int type)
{
    Session s;
    s.wi.mc = mc;
    s.wi.large = false;
    s.wi.amplified = false;
    s.sc.reset();
    s.sc.searchtype = type;
    s.sc.stoponres = false;
    s.sc.threads = configuredThreadCount();
    s.gen48.reset();
    s.gen48.mode = GEN48_NONE;
    return s;
}

// A space that a run can complete: a random origin, without and with stops,
// has to give the same seeds as a run from the start.
void checkComplete(Checker& t, const QString& name, Session s, size_t expect)
{
    s.sc.randomStart = false;
    s.sc.hasOrigin = false;
    s.sc.startseed = 0;
    const Run fixed = runSearch(s);
    std::set<uint64_t> want(fixed.raw.begin(), fixed.raw.end());
    t.check(fixed.done && duplicates(fixed.raw) == 0 && (expect == 0 || want.size() == expect),
        QString("%1: run from the start: done %2, %3 seeds (%4 expected), %5 twice")
            .arg(name).arg(fixed.done).arg(want.size()).arg(expect).arg(duplicates(fixed.raw)));

    for (int k = 0; k < 3; k++)
    {
        Session r = s;
        r.sc.randomStart = true;
        const Run one = runSearch(r);
        std::set<uint64_t> got(one.raw.begin(), one.raw.end());
        t.check(one.done && got == want && duplicates(one.raw) == 0,
            QString("%1: random origin %2: done %3, %4 seeds, %5 twice, same as from the start: %6")
                .arg(name).arg(one.origin).arg(one.done).arg(got.size())
                .arg(duplicates(one.raw)).arg(got == want));
    }

    // stopped a few times and resumed: the same seeds
    Session r = s;
    r.sc.randomStart = true;
    std::set<uint64_t> got;
    int stops = 0, stalls = 0;
    bool done = false;
    qint64 wait = std::max<qint64>(5, fixed.ms / 6);
    const qint64 maxWait = std::max<qint64>(1000, fixed.ms * 2);
    for (int i = 0; i < 40 && !done; i++)
    {
        const Run part = runSearch(r, wait);
        if (!part.started)
            break;
        got.insert(part.raw.begin(), part.raw.end());
        done = part.done;
        stops += !part.done;
        if (!part.done)
        {
            // Worker startup can consume most of a short slice even if the
            // search advances. Grow the next slice, faster after a stall.
            const bool stalled = r.sc.hasOrigin == part.hasOrigin && r.sc.startseed == part.resume;
            stalls += stalled;
            const qint64 increase = stalled ? wait : std::max<qint64>(1, wait / 4);
            wait = std::min(maxWait, wait + increase);
        }
        r.sc.randomStart = false;
        r.sc.hasOrigin = part.hasOrigin;
        r.sc.origin = part.origin;
        r.sc.startseed = part.resume;
    }
    // (a run that was stopped has to resume from a later position at least
    // once; one too fast to be stopped at all checks only the seeds)
    t.check(done && got == want && (stops == 0 || stops > stalls),
        QString("%1: random origin, stopped %2 times and resumed (%3 without progress, "
            "the run from the start took %4 ms): done %5, same seeds: %6")
            .arg(name).arg(stops).arg(stalls).arg(fixed.ms).arg(done).arg(got == want));

    // a session that is done stays done: it tests only its last seed again
    if (done)
    {
        const Run again = runSearch(r);
        t.check(again.done && again.raw.size() <= 1,
            QString("%1: resuming a run that is done: done %2, %3 seeds").arg(name)
                .arg(again.done).arg(again.raw.size()));
    }
}

// A space too large to complete (2^48 or 2^64): from an origin close to its
// end, over the wrap point. @index maps a seed to its place in the run.
// (@slack: how far after the resume position seeds may have been reported: a
// worker that waits to hand in its results can lag far behind the others,
// whose seeds are tested again after the resume)
template <class Index>
void checkWrap(Checker& t, const QString& name, Session s, uint64_t origin, qint64 count,
               Index index, uint64_t slack)
{
    s.sc.randomStart = false;
    s.sc.hasOrigin = true;
    s.sc.origin = origin;
    s.sc.startseed = origin;
    std::set<uint64_t> seeds;
    uint64_t resume = 0;
    bool ok = true;
    size_t dupsFirst = 0;
    for (int part = 0; part < 3; part++)
    {
        const Run r = runSearch(s, -1, count * (part + 1) / 3);
        if (part == 0)
            dupsFirst = duplicates(r.raw);
        ok &= r.started && !r.done;
        seeds.insert(r.raw.begin(), r.raw.end());
        resume = r.resume;
        s.sc.origin = r.origin;
        s.sc.hasOrigin = r.hasOrigin;
        s.sc.startseed = r.resume;
    }
    // every place before the resume position was reported, none far after it
    const uint64_t end = index(resume);
    std::vector<char> have(end + slack + 1, 0);
    uint64_t beyond = 0;
    for (uint64_t x : seeds)
    {
        uint64_t i = index(x);
        if (i < have.size())
            have[i] = 1;
        else if (beyond++ < 3)
            t.out << "  (too far: " << x << " at place " << i << ", resume place " << end << ")\n";
    }
    uint64_t gaps = 0;
    for (uint64_t i = 0; i < end; i++)
        gaps += !have[i];
    t.check(ok && end > 0 && gaps == 0 && beyond == 0 && dupsFirst == 0,
        QString("%1: from %2 over the wrap: %3 places up to the resume position, %4 gaps, "
            "%5 too far, %6 twice in the first run").arg(name).arg(origin).arg(end).arg(gaps)
            .arg(beyond).arg(dupsFirst));
}

} // namespace

int runSearchSelfTest(const QString& reportPath)
{
    QFile file;
    QTextStream out(stdout);
    if (!reportPath.isEmpty())
    {
        file.setFileName(reportPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
            return 2;
        out.setDevice(&file);
    }
    Checker t{out};
    const std::vector<Condition> all = { allPass() };

    // --- the run over the search space ---
    {   // all seeds in order, a range
        Session s = baseSession(MC_1_21_1, SEARCH_INC);
        s.cv = all;
        s.sc.smin = 1000000;
        s.sc.smax = 1000000 + 199999;
        checkComplete(t, "incremental [1000000, 1199999]", s, 200000);
    }
    {   // all seeds in order, a range at the end of the 64-bit space
        Session s = baseSession(MC_1_21_1, SEARCH_INC);
        s.cv = all;
        s.sc.smin = ~(uint64_t)0 - 99999;
        s.sc.smax = ~(uint64_t)0;
        checkComplete(t, "incremental [2^64-100000, 2^64-1]", s, 100000);
    }
    {   // all seeds in order, a 48-bit list
        Session s = baseSession(MC_1_21_1, SEARCH_INC);
        s.cv = all;
        for (uint64_t i = 0; i < 300; i++)
            s.slist.push_back(i * 7919 + 13);
        s.gen48.mode = GEN48_LIST;
        s.gen48.x1 = s.gen48.z1 = s.gen48.x2 = s.gen48.z2 = 0;
        s.sc.smin = (2ULL << 48) | 500;
        s.sc.smax = (900ULL << 48) | 2000000;
        // highs 2..900 of 300 entries, without those below 500 at high 2
        // and those above 2000000 at high 900
        size_t expect = 0;
        for (uint64_t h = 2; h <= 900; h++)
            for (uint64_t l : s.slist)
            {
                uint64_t seed = (h << 48) | l;
                expect += seed >= s.sc.smin && seed <= s.sc.smax;
            }
        checkComplete(t, "incremental with a 48-bit list", s, expect);
    }
    {   // structure seeds first, a 48-bit list
        Session s = baseSession(MC_1_21_1, SEARCH_BLOCKS);
        s.cv = all;
        s.slist = { 5, 77, 123456 };
        s.gen48.mode = GEN48_LIST;
        s.gen48.x1 = s.gen48.z1 = s.gen48.x2 = s.gen48.z2 = 0;
        checkComplete(t, "structure seeds first with a 48-bit list", s, 3 * 65536);
    }
    {   // structure seeds only, a 48-bit list
        Session s = baseSession(MC_1_21_1, SEARCH_48ONLY);
        s.cv = all;
        for (uint64_t i = 0; i < 5000; i++)
            s.slist.push_back(i * 104729 + 1);
        s.gen48.mode = GEN48_LIST;
        s.gen48.x1 = s.gen48.z1 = s.gen48.x2 = s.gen48.z2 = 0;
        checkComplete(t, "structure seeds only with a 48-bit list", s, 5000);
    }
    {   // seeds from a file: no random origin, the list in its order
        Session s = baseSession(MC_1_21_1, SEARCH_LIST);
        s.cv = all;
        for (uint64_t i = 0; i < 20000; i++)
            s.slist.push_back(i * 0x9E3779B97F4A7C15ULL);
        checkComplete(t, "seeds from a file", s, 20000);
    }
    {   // all seeds in order, the whole 64-bit space over the wrap at 2^64
        Session s = baseSession(MC_1_21_1, SEARCH_INC);
        s.cv = all;
        const uint64_t o = ~(uint64_t)0 - 30000;
        checkWrap(t, "incremental, all seeds", s, o, 150000,
            [=](uint64_t x) { return x - o; }, 1024 * 65536);
    }
    {   // structure seeds only, all lower 48 bits over the wrap at 2^48
        Session s = baseSession(MC_1_21_1, SEARCH_48ONLY);
        s.cv = all;
        const uint64_t o = MASK48 - 30000;
        checkWrap(t, "structure seeds only, all", s, o, 150000,
            [=](uint64_t x) { return (x - o) & MASK48; }, 1024 * 65536);
    }
    {   // structure seeds first, all lower 48 bits over the wrap at 2^48
        Session s = baseSession(MC_1_21_1, SEARCH_BLOCKS);
        s.cv = all;
        const uint64_t o = MASK48 - 1;
        checkWrap(t, "structure seeds first, all", s, o, 6 * 65536,
            [=](uint64_t x) { return (((x - o) & MASK48) << 16) | (x >> 48); },
            // (a worker that waits to hand in its results can lag far behind
            // the others: their seeds are tested again after the resume)
            1024 * 65536);
    }
    {   // real searches: a random origin finds the seeds of a run from the
        // start (the examples here give the GPU prefilter no tests; the one
        // that does, biome_diversity_1_18, takes a minute for a range the
        // GPU takes on)
        Session s = baseSession(MC_26_3, SEARCH_INC);
        s.cv = exampleConditions("huge_jungle_1_18");
        s.sc.smin = 0;
        s.sc.smax = 2500000;
        t.check(!s.cv.empty(), "the example huge_jungle_1_18 has conditions");
        checkComplete(t, "incremental, huge jungle", s, 0);
        Session b = baseSession(MC_26_3, SEARCH_INC);
        b.cv = exampleConditions("two_zombie_villages");
        t.check(!b.cv.empty(), "the example two_zombie_villages has conditions");
        b.sc.smin = 5000000;
        b.sc.smax = 5600000;
        checkComplete(t, "incremental, two zombie villages", b, 0);
    }

    // --- the empty cells of the result columns ---
    {   // a ruined portal, from there a village or a buried treasure (OR) and
        // the spawn; counts of the village and of the treasure
        Session s = baseSession(MC_26_3, SEARCH_INC);
        s.cv = exampleConditions("portal_village_or_treasure");
        int vi = -1, ti = -1;
        for (Condition& c : s.cv)
        {
            if (c.type == F_VILLAGE || c.type == F_TREASURE)
                c.setValueChoice(VALUE_COUNT);
        }
        const std::vector<ValueColumn> cols = conditionValueColumns(s.cv);
        for (size_t i = 0; i < cols.size(); i++)
            for (const Condition& c : s.cv)
                if (c.save == cols[i].id)
                    (c.type == F_VILLAGE ? vi : ti) = (int) i;
        s.sc.smax = 10000000;
        const Run r = runSearch(s);
        size_t both = 0, none = 0, village = 0, treasure = 0;
        for (const std::vector<double>& v : r.values)
        {
            const bool hv = vi >= 0 && !std::isnan(v[vi]) && v[vi] >= 1;
            const bool ht = ti >= 0 && !std::isnan(v[ti]) && v[ti] >= 1;
            both += hv && ht;
            none += !hv && !ht;
            village += hv;
            treasure += ht;
        }
        t.check(r.done && cols.size() == 2 && !r.raw.empty() && r.values.size() == r.raw.size()
            && both == 0 && none == 0 && village > 0 && treasure > 0,
            QString("OR: %1 seeds, the village branch counted for %2, the treasure branch for "
                "%3, both %4, neither %5").arg(r.raw.size()).arg(village).arg(treasure)
                .arg(both).arg(none));
    }
    {   // no village within 100 blocks (a NOT) and the nearest desert temple
        Session s = baseSession(MC_1_21_1, SEARCH_INC);
        Condition n = allPass();
        n.type = F_LOGIC_NOT;
        n.save = 1;
        Condition v;
        memset(&v, 0, sizeof(v));
        v.version = Condition::VER_CURRENT;
        v.type = F_VILLAGE;
        v.save = 2;
        v.relative = 1;
        v.count = 1;
        v.rmax = 101;
        v.x1 = v.z1 = -100;
        v.x2 = v.z2 = 100;
        v.setValueChoice(VALUE_COUNT);
        Condition d = v;
        d.type = F_DESERT;
        d.save = 3;
        d.relative = 0;
        d.rmax = 2001;
        d.x1 = d.z1 = -2000;
        d.x2 = d.z2 = 2000;
        d.setValueChoice(VALUE_DISTANCE);
        s.cv = { n, v, d };
        s.sc.smax = 20000;
        const Run r = runSearch(s);
        size_t bad = 0;
        for (const std::vector<double>& x : r.values)
            bad += x.size() != 2 || !std::isnan(x[0]) || std::isnan(x[1]) || x[1] > 2000;
        t.check(r.done && !r.raw.empty() && r.values.size() == r.raw.size() && bad == 0,
            QString("NOT: %1 seeds, %2 with a value under the NOT or without a distance")
                .arg(r.raw.size()).arg(bad));
    }

    // --- a stop on results, resumed: the next result is a new one ---
    {   // A run resumes at the start of the item that held its last result
        // (the Seed Finder keeps the position of its last progress tick, which
        // a quick stop does not reach) and meets that result again; with the
        // results of the list known it goes on to the next one instead of
        // stopping at once (before the fix a resumed session stopped at the
        // same result again and again). One thread, every run from the same
        // position: without the known results each would give the same seed.
        Session s = baseSession(MC_1_21_1, SEARCH_INC);
        s.cv = all;
        s.sc.stoponres = true;
        s.sc.randomStart = false;
        s.sc.threads = 1;
        s.sc.smin = 0;
        s.sc.smax = 9999999;
        s.sc.startseed = 5000;
        QSet<uint64_t> known;
        std::vector<uint64_t> found;
        bool ok = true;
        for (int i = 0; i < 3 && ok; i++)
        {
            const Run r = runSearch(s, -1, -1, known);
            ok = r.started && r.raw.size() == 1 && !known.contains(r.raw[0]);
            if (!ok)
                break;
            found.push_back(r.raw[0]);
            known.insert(r.raw[0]);
        }
        QStringList list;
        for (uint64_t x : found)
            list << QString::number(x);
        t.check(ok && found.size() == 3, QString("stop on results, resumed twice from the same "
            "position: three different results (%1)").arg(list.join(", ")));
    }

    // --- not a search: the version range in the loot tools' messages ---
    {   // every version the loot analysis does not know names the range it knows
        int first = MC_UNDEF, last = MC_UNDEF;
        for (int mc = MC_UNDEF + 1; mc <= MC_NEWEST; mc++)
            if (loot::GameData::versionSupported(mc))
            {
                if (first == MC_UNDEF)
                    first = mc;
                last = mc;
            }
        // (both ends as the version picker names them: "1.21.1", not "1.21")
        const QString range = QString("%1 to %2").arg(mc2str(first), mc2str(last));
        QStringList wrong;
        for (int mc = MC_1_18; mc <= MC_NEWEST; mc++)
        {
            WorldInfo wi;
            wi.reset();
            wi.mc = mc;
            QString why;
            const bool ok = lootWorldSupported(wi, &why);
            if (ok != loot::GameData::versionSupported(mc)
                || (!ok && !why.contains(range)))
                wrong << QString("%1: %2").arg(mc2str(mc), ok ? "supported" : why);
        }
        t.check(last != MC_UNDEF && wrong.isEmpty(), QString("loot: the versions without loot "
            "name %1 (%2)").arg(range, wrong.join("; ")));
    }

    out << (t.fails ? QString("%1 check(s) failed\n").arg(t.fails) : QString("all checks passed\n"));
    out.flush();
    return t.fails ? 1 : 0;
}

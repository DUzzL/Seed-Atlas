#include "search.h"
#include "fortresslayout.h"

#include "config.h"
#include "scripts.h"
#include "seedtables.h"
#include "util.h"

#include "seedatlas-engine/finders.h"
#include "seedatlas-engine/quadbase.h"

#include <QApplication>
#include <QByteArray>
#include <QDebug>
#include <QDir>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <chrono>

#define MULTIPLY_CHAR QChar(0xD7)

QString Condition::summary(bool aligntab) const
{
    const FilterInfo& ft = g_filterinfo.list[type];
    QString s;
    if (meta & Condition::DISABLED)
        s = QString("#%1#").arg(save, 2, 10, QChar('0'));
    else
        s = QString("[%1]").arg(save, 2, 10, QChar('0'));

    if (type == 0)
    {
        s += " " + QApplication::translate("Filter", "Conditions");
        return s;
    }

    QString cnts;
    if (ft.branch == FilterInfo::BR_CLUST)
        cnts += MULTIPLY_CHAR + QString::number(count);
    if (skipref)
        cnts += "*";
    QString txts = "";
    if (text[0])
    {
        QByteArray txta = QByteArray(text, sizeof(text));
        txta.resize(qstrlen(txta));
        txts = QString::fromUtf8(txta); // written as UTF-8 by the quick filters
    }
    else
    {
        txts = QApplication::translate("Filter", ft.name);
        if (type == F_LUA)
        {
            QMap<uint64_t, QString> scripts;
            getScripts(scripts);
            if (scripts.contains(hash))
                txts += ": " + QFileInfo(scripts.value(hash)).baseName();
            else
                txts += ": " + QApplication::translate("Filter", "[script missing]");
        }
        else if (step)
        {
            txts += QString(" 1:%1").arg(step);
        }
    }

    // the tab separated columns are aligned by the list delegate, which works
    // in proportional fonts; the padded variant needs a monospace font
    const QString rel = relative ? QString::asprintf("[%02d]+", relative) : QString();
    if (aligntab)
        s += QString(" %1\t%2\t%3\t").arg(txts, cnts, rel);
    else
        s += QString(" %1%2%3").arg(txts, -26).arg(cnts, -4).arg(rel, -5);

    if (rmax > 0)
    {
        s += QString::asprintf("r<%d", rmax-1);
    }
    else
    {
        if (ft.loc & FilterInfo::LOC_1)
            s += QString::asprintf("(%d,%d)", x1, z1);
        if (ft.loc & FilterInfo::LOC_2)
            s += QString::asprintf(",(%d,%d)", x2, z2);
    }
    return s;
}

bool Condition::versionUpgrade()
{
    if (version == VER_LEGACY)
    {
        uint64_t oceanToFind;
        memcpy(&oceanToFind, &biomeId, sizeof(oceanToFind));
        biomeToFind &= ~((1ULL << ocean) | (1ULL << deep_ocean));
        biomeToFind |= oceanToFind;
        skipref = 0;
        memset(pad0, 0, sizeof(pad0));
        memset(text, 0, sizeof(text));
        memset(pad1, 0, sizeof(pad1));
        hash = 0;
        memset(deps, 0, sizeof(deps));
        biomeId = biomeSize = tol = minmax = para = octave = step = 0;
    }
    if (version < VER_2_4_0)
    {
        varflags = varbiome = varstart = 0;
    }
    if (version < VER_3_4_0)
    {
        if (type == F_CLIMATE_MINMAX)
        {
            switch (minmax)
            {
            case 0: // min(<=) -> min <= x
                minmax = E_LOCATE_MIN | E_TEST_UPPER;
                std::swap(vmin, vmax);
                break;
            case 1: // max(>=) -> x <= max
                minmax = E_LOCATE_MAX | E_TEST_LOWER;
                break;
            case 2: // min(>=) -> x <= min
                minmax = E_LOCATE_MIN | E_TEST_LOWER;
                break;
            case 3: // max(<=) -> max <= x
                minmax = E_LOCATE_MAX | E_TEST_UPPER;
                std::swap(vmin, vmax);
                break;
            }
        }
    }
    if (version < VER_4_0_0)
    {
        const FilterInfo& ft = g_filterinfo.list[type];
        switch (type)
        {
        case F_SPIRAL:          step = 1;    break;
        case F_SPIRAL_4:        step = 4;    type = F_SPIRAL; break;
        case F_SPIRAL_16:       step = 16;   type = F_SPIRAL; break;
        case F_SPIRAL_64:       step = 64;   type = F_SPIRAL; break;
        case F_SPIRAL_256:      step = 256;  type = F_SPIRAL; break;
        case F_SPIRAL_512:      step = 512;  type = F_SPIRAL; break;
        case F_SPIRAL_1024:     step = 1024; type = F_SPIRAL; break;
        case F_BIOME:           step = 1;    break;
        case F_BIOME_4:         step = 4;    type = F_BIOME; break;
        case F_BIOME_16:        step = 16;   type = F_BIOME; break;
        case F_BIOME_64:        step = 64;   type = F_BIOME; break;
        case F_BIOME_256:       step = 256;  type = F_BIOME; break;
        case F_BIOME_NETHER:    step = 1;    break;
        case F_BIOME_NETHER_4:  step = 4;    type = F_BIOME_NETHER; break;
        case F_BIOME_NETHER_16: step = 16;   type = F_BIOME_NETHER; break;
        case F_BIOME_NETHER_64: step = 64;   type = F_BIOME_NETHER; break;
        case F_BIOME_NETHER_256:step = 256;  type = F_BIOME_NETHER; break;
        case F_BIOME_END:       step = 1;    break;
        case F_BIOME_END_4:     step = 4;    type = F_BIOME_END; break;
        case F_BIOME_END_16:    step = 16;   type = F_BIOME_END; break;
        case F_BIOME_END_64:    step = 64;   type = F_BIOME_END; break;
        }
        int mult = step ? step : ft.grid;
        if (mult > 1)
        {
            x1 = x1 * mult;
            z1 = z1 * mult;
            x2 = (x2+1) * mult - 1;
            z2 = (z2+1) * mult - 1;
        }
    }

    version = VER_CURRENT;
    return true;
}

QString Condition::apply(int mc)
{
    int in[256] = {}, inlen = 0, ex[256] = {}, exlen = 0;
    for (int i = 0; i < 64; i++)
    {
        if (biomeToFind & (1ULL << i))
            in[inlen++] = i;
        if (biomeToFindM & (1ULL << i))
            in[inlen++] = i + 128;
        if (biomeToExcl & (1ULL << i))
            ex[exlen++] = i;
        if (biomeToExclM & (1ULL << i))
            ex[exlen++] = i + 128;
    }
    uint32_t bfflags = BF_FORCED_OCEAN;
    if (flags & Condition::FLG_APPROX)
        bfflags |= BF_APPROX;
    if (flags & Condition::FLG_MATCH_ANY)
        setupBiomeFilter(&bf, mc, bfflags, 0, 0, ex, exlen, in, inlen);
    else
        setupBiomeFilter(&bf, mc, bfflags, in, inlen, ex, exlen, 0, 0);
    setBiomeFilterClimateBounds(&bf, mc);

    ncbpara = 0;
    if (type == F_BIOME_SAMPLE)
    {   // a sample counts if its biome is one of the included ones
        uint64_t set[4] = { biomeToFind, 0, biomeToFindM, 0 };
        if (getBiomeClimateBounds(&cb, mc, set))
            ncbpara = selectClimateParas(cb, cbpara);
    }
    return "";
}

int selectClimateParas(const BiomeClimateBounds& cb, int paras[NP_MAX])
{
    // bounds that hardly exclude anything are not worth the extra samples
    const int order[] = {
        NP_TEMPERATURE, NP_HUMIDITY, NP_WEIRDNESS, NP_EROSION, NP_CONTINENTALNESS,
    };
    int n = 0;
    for (int p : order)
        if (cb.lo[p] > -6000 || cb.hi[p] < 6000)
            paras[n++] = p;
    return n;
}

QString Condition::toHex() const
{
    size_t savsize = offsetof(Condition, generated_start);
    return QByteArray((const char*) this, savsize).toHex();
}

bool Condition::readHex(const QString& hex)
{
    const QByteArray encoded = hex.toLatin1();
    const size_t required = offsetof(Condition, count);
    if ((encoded.size() & 1) || (size_t)encoded.size() / 2 < required)
        return false;
    const QByteArray ba = QByteArray::fromHex(encoded);
    if (ba.size() * 2 != encoded.size() || (size_t)ba.size() < required)
        return false;
    size_t minsize = (size_t)ba.size();
    size_t savsize = offsetof(Condition, generated_start);
    if (savsize < minsize)
        minsize = savsize;
    memset(this, 0, sizeof(Condition));
    memcpy(this, ba.data(), minsize);
    bool ok = save >= 0 && save < 100 &&
            type >= 0 && type < FILTER_MAX;
    if (ok)
        ok = versionUpgrade();
    if (ok)
    {   // an area from a file can have its corners in either order, the
        // search expects the lower corner first
        if (x1 > x2)
            std::swap(x1, x2);
        if (z1 > z2)
            std::swap(z1, z2);
    }
    // Session, preset and clipboard data are not limited by the condition
    // editor. The instance count bounds the writes into the fixed position
    // buffers (except for temperatures, where it is a sum of categories) and
    // the biome id indexes the 256-entry biome tables.
    if (ok && (count < 0 || (type != F_TEMPS && count >= MAX_INSTANCES)))
        ok = false;
    if (ok && (biomeId < 0 || biomeId > 255))
        ok = false;
    return ok;
}

ConditionTree::~ConditionTree()
{
}

QString ConditionTree::set(const std::vector<Condition>& cv, int mc)
{
    int cmax = 0;
    for (const Condition& c : cv)
    {
        if (c.meta & Condition::DISABLED)
            continue;
        if (c.save < 1 || c.save > 99 || c.type < 0 || c.type >= FILTER_MAX)
            return QApplication::translate("Filter", "invalid condition data");
        if (c.save > cmax)
            cmax = c.save;
    }
    condvec.clear();
    condvec.resize(cmax + 1);
    references.clear();
    references.resize(cmax + 1);
    for (const Condition& c : cv)
    {
        if (c.meta & Condition::DISABLED)
            continue;
        condvec[c.save] = c;
        QString err = condvec[c.save].apply(mc);
        if (!err.isEmpty())
            return err;
        if (c.relative < 0 || c.relative > cmax)
            return QApplication::translate("Filter", "invalid condition reference");
        references[c.relative].push_back(c.save);
    }
    return "";
}

SearchThreadEnv::SearchThreadEnv()
: condtree()
, mc()
, genflags()
, large()
, seed()
, surfdim(DIM_UNDEF)
, octaves()
, climask()
, climseed()
, climjobs()
, climjob0()
, climpairs()
, climrest()
, climjobsok()
, climrestok()
, noiseparam(-2)
, noiseoct()
, noiseseed()
, noisecnt()
, searchpass(PASS_FAST_48)
, stop()
, l_states()
, rootorder()
, rootstat()
, rootcalls()
, adaptiveorder(true)
, areachecks()
{
    memset(&g, 0, sizeof(g));
    memset(&sn, 0, sizeof(sn));
}

SearchThreadEnv::~SearchThreadEnv()
{
    for (auto& it : l_states)
        lua_close(it.second);
}

QString SearchThreadEnv::init(int mc, uint32_t genflags, const ConditionTree& condtree)
{
    this->condtree = condtree;
    this->mc = mc;
    this->genflags = genflags & (LARGE_BIOMES | AMPLIFIED);
    this->large = (genflags & LARGE_BIOMES) != 0;
    this->seed = 0;
    this->surfdim = DIM_UNDEF;
    this->octaves = 0;
    this->climask = 0;
    this->climjobsok = false;
    this->climrestok = false;
    this->setbounds.clear();
    this->noiseparam = -2;
    setupGenerator(&g, mc, this->genflags);

    // (only searches with Lua conditions look at the scripts folder, which
    // the lookup creates)
    QMap<uint64_t, QString> scripts;
    for (const Condition& c : condtree.condvec)
    {
        if (c.type == F_LUA)
        {
            getScripts(scripts);
            break;
        }
    }
    for (auto& it : l_states)
        lua_close(it.second);
    l_states.clear();

    initRootOrder();
    initAreaChecks();

    for (const Condition& c: condtree.condvec)
    {
        if (c.type != F_LUA)
            continue;
        if (!scripts.contains(c.hash))
            return QApplication::translate("Filter", "missing script for condition %1").arg(c.save);
        QString err;
        lua_State *L = loadScript(scripts.value(c.hash), &err);
        if (!L)
        {
            QString s = QApplication::translate("Filter", "Condition %1:\n").arg(c.save);
            s += err;
            return s;
        }
        auto old = l_states.find(c.hash);
        if (old != l_states.end())
            lua_close(old->second);
        l_states[c.hash] = L;
    }
    return "";
}

void SearchThreadEnv::initRootOrder()
{
    rootorder.clear();
    if (!condtree.references.empty())
        rootorder = condtree.references[0];
    rootstat.assign(condtree.condvec.size(), ChildStat{0, 0, 0, 0});
    rootcalls = 0;
    // a switch for comparisons, the order cannot change the results
    adaptiveorder = qgetenv("SEED_ATLAS_FIXED_ORDER").isEmpty();
}

// The climate gradient of a noise: a bound on how much its value (in the
// units of the climate parameters) changes per quart. 3.75 bounds the
// directional derivative of an improved Perlin octave in the xz-plane per
// unit of its input: the derivative of each of the eight corner terms is at
// most 0.46875 in any direction (fade slope 1.875 times the corner distance
// plus the fade weight times |g|), which getParaRange() assumes as well.
// Octave B samples at 337/331 times the frequency of octave A.
static double climateGradient(const DoublePerlinNoise *dp)
{
    double g = 0;
    for (int i = 0; i < dp->octA.octcnt; i++)
        g += fabs(dp->octA.octaves[i].amplitude) * dp->octA.octaves[i].lacunarity;
    for (int i = 0; i < dp->octB.octcnt; i++)
        g += fabs(dp->octB.octaves[i].amplitude) * dp->octB.octaves[i].lacunarity * (337.0 / 331.0);
    return 10000.0 * dp->amplitude * 3.75 * g;
}

// The largest absolute value of a double Perlin noise.
static double noiseValueBound(const DoublePerlinNoise *dp)
{
    double a = 0;
    for (int i = 0; i < dp->octA.octcnt; i++)
        a += fabs(dp->octA.octaves[i].amplitude);
    for (int i = 0; i < dp->octB.octcnt; i++)
        a += fabs(dp->octB.octaves[i].amplitude);
    return dp->amplitude * PERLIN_VALUE_BOUND * a;
}

void SearchThreadEnv::initAreaChecks()
{
    areachecks.clear();
    areachecks.resize(condtree.condvec.size());
    if (mc < MC_1_18)
        return;

    // The amplitudes and frequencies of the noises do not depend on the seed.
    // The checks use the climate noises and the bounds of the biomes on the
    // five horizontal parameters, which hold for every depth, so they are the
    // same for an Amplified world (only its depth differs).
    std::unique_ptr<BiomeNoise> bn;
    for (size_t id = 0; id < condtree.condvec.size(); id++)
    {
        const Condition& c = condtree.condvec[id];
        if (c.type != F_BIOME || c.step != 4 || (c.flags & Condition::FLG_MATCH_ANY))
            continue;
        uint64_t req[2] = { c.bf.biomeToFind, c.bf.biomeToFindM };
        if ((req[0] | req[1]) == 0)
            continue;
        if (!bn)
        {
            bn.reset(new BiomeNoise);
            setBiomeSeedParts(bn.get(), 0, large, (1U << NP_MAX) - 1);
        }
        AreaCheck& ac = areachecks[id];
        // A 1:4 cell samples the climate at its position plus the shift
        // noise times 4, so the samples stay within this many quarts.
        ac.shift = (int) ceil(4.0 * noiseValueBound(&bn->climate[NP_SHIFT])) + 1;
        for (int k = 0; k < 2; k++)
        {
            for (uint64_t bits = req[k]; bits; bits &= bits - 1)
            {
                uint64_t set[4] = {0, 0, 0, 0};
                set[2*k] = 1ULL << __builtin_ctzll(bits);
                BiomeClimateBounds cb;
                if (!getBiomeClimateBounds(&cb, mc, set))
                    continue; // no bounds: the biome cannot be ruled out
                int paras[NP_MAX];
                int n = selectClimateParas(cb, paras);
                std::vector<AreaBound> bounds;
                for (int i = 0; i < n; i++)
                {
                    int p = paras[i];
                    // The range search samples integer quart positions,
                    // while a shifted position can lie up to sqrt(2)/2 from
                    // the nearest one; the gradient turns that distance into
                    // a value margin. sampleBiomeNoisePara() truncates the
                    // value to an integer after a float conversion, which
                    // the +2 covers.
                    double margin = climateGradient(&bn->climate[p]) * 0.70711 + 2;
                    bounds.push_back({p, cb.lo[p] - margin, cb.hi[p] + margin});
                }
                if (!bounds.empty())
                    ac.biomes.push_back(bounds);
            }
        }
    }
}

// Can every required biome of a 1:4 overworld biome area condition (1.18+)
// occur somewhere in the area? checkForBiomes() only accepts a seed when it
// finds each of them at a cell of the area, and a biome can only occur where
// each of its climate parameters is within its bounds. A range search over
// the area, grown by the largest shift, finds the climate at all integer
// positions there; the margins of the bounds cover the shifted positions
// between them. When that range cannot reach the bounds, the biome does not
// occur and the condition fails, as checkForBiomes() would decide.
bool SearchThreadEnv::areaMayHaveBiomes(int id, int x, int z, int w, int h)
{
    const AreaCheck& ac = areachecks[id];
    for (const std::vector<AreaBound>& bounds : ac.biomes)
    {
        for (const AreaBound& b : bounds)
        {
            init4Climate(1U << b.para);
            double pmin, pmax;
            int err = getParaRangeGoal(&g.bn.climate[b.para], &pmin, &pmax,
                x - ac.shift, z - ac.shift, w + 2*ac.shift, h + 2*ac.shift,
                NULL, NULL, b.lo, b.hi);
            if (err)
                break; // no decision, this biome stays possible
            if (pmin > b.hi || pmax < b.lo)
                return false;
        }
    }
    return true;
}

void SearchThreadEnv::setSeed(uint64_t seed)
{
    // checkForBiomes() reseeds the generator without init4Dim(), so the
    // surface noise cannot rely on the generator state to notice a new seed
    if (seed != this->seed)
        this->surfdim = DIM_UNDEF;
    this->seed = seed;
    this->octaves = 0;
}

void SearchThreadEnv::init4Dim(int dim)
{
    uint64_t mask = (dim == DIM_OVERWORLD ? ~0ULL : MASK48);
    if (dim != g.dim || (seed & mask) != (g.seed & mask))
    {
        if (dim == DIM_OVERWORLD && g.mc >= MC_1_18 && climseed == seed && climjobsok)
        {   // complete the progressively initialized climate noises
            PerlinJob run[sizeof(climjobs) / sizeof(*climjobs)];
            int n = 0;
            for (int p = 0; p < NP_MAX; p++)
            {
                if (climask & (1U << p))
                    continue;
                const DoublePerlinNoise *dp = &g.bn.climate[p];
                int na = dp->octA.octcnt, nb = dp->octB.octcnt;
                int k0 = na == nb ? climpairs[p] : 0;
                for (int k = k0; k < na; k++)
                    run[n++] = climjobs[climjob0[p] + k];
                for (int k = k0; k < nb; k++)
                    run[n++] = climjobs[climjob0[p] + na + k];
            }
            xPerlinInitJobs(run, n);
            g.bn.nptype = -1;
            g.dim = dim;
            g.seed = seed;
            g.sha = getVoronoiSHA(seed);
        }
        else if (dim == DIM_OVERWORLD && g.mc >= MC_1_18 && climask && climseed == seed)
        {   // complete the partially initialized climate noise
            setBiomeSeedParts(&g.bn, seed, large, ((1U << NP_MAX) - 1) & ~climask);
            g.dim = dim;
            g.seed = seed;
            g.sha = getVoronoiSHA(seed);
        }
        else
        {
            applySeed(&g, dim, seed);
        }
        climask = 0;
        climjobsok = false;
        noiseparam = -2;
        this->surfdim = DIM_UNDEF;
    }
    else if (g.mc >= MC_1_15 && seed != g.seed)
    {
        g.sha = getVoronoiSHA(seed);
    }
}

void SearchThreadEnv::init4Noise(int nptype, int octaves)
{
    if (octaves <= 0)
        octaves = INT_MAX;
    if (g.bn.nptype == nptype && this->octaves == octaves)
        return; // already initialized for parameter
    if (seed == g.seed && g.bn.nptype == -1)
        return; // fully initialized biome noise

    int paras[3], npara = 0;
    if (nptype == NP_DEPTH)
    {
        paras[npara++] = NP_CONTINENTALNESS;
        paras[npara++] = NP_EROSION;
        paras[npara++] = NP_WEIRDNESS;
    }
    else
    {
        paras[npara++] = nptype;
    }

    // The octaves of a noise do not depend on how many of them are
    // initialized, so a noise that has more octaves than requested only
    // needs its octave counts limited to match setClimateParaSeed().
    if (noiseparam != nptype || noiseseed != seed || g.bn.nptype != nptype ||
        noiseoct < octaves)
    {
        setClimateParaSeed(&g.bn, seed, large, nptype, octaves == INT_MAX ? -1 : octaves);
        noiseoct = octaves;
        for (int i = 0; i < npara; i++)
        {
            noisecnt[paras[i]][0] = g.bn.climate[paras[i]].octA.octcnt;
            noisecnt[paras[i]][1] = g.bn.climate[paras[i]].octB.octcnt;
        }
        noiseparam = nptype;
        noiseseed = seed;
        climask = 0; // the octave buffer layout differs
        climjobsok = false;
        if (g.dim == DIM_OVERWORLD)
            g.dim = DIM_UNDEF; // and the generator is no longer complete
    }
    for (int i = 0; i < npara; i++)
    {   // as in xDoublePerlinInit() with nmax = octaves
        DoublePerlinNoise *dpn = &g.bn.climate[paras[i]];
        int na = noisecnt[paras[i]][0];
        int nb = noisecnt[paras[i]][1];
        if (octaves != INT_MAX)
        {
            int ma = (octaves + 1) >> 1;
            int mb = octaves - ma;
            if (ma < na) na = ma;
            if (mb < nb) nb = mb;
        }
        dpn->octA.octcnt = na;
        dpn->octB.octcnt = nb;
    }
    this->octaves = octaves;
}

void SearchThreadEnv::init4Climate(uint32_t mask)
{
    if (g.dim == DIM_OVERWORLD && g.seed == seed && g.bn.nptype == -1)
        return; // fully initialized
    if (climseed != seed)
    {
        climask = 0;
        climjobsok = false;
        climseed = seed;
    }
    uint32_t need = mask & ~climask;
    if (!need)
        return;
    // the remaining noises belong to another seed or layout from now on
    if (g.dim == DIM_OVERWORLD)
        g.dim = DIM_UNDEF;
    setBiomeSeedParts(&g.bn, seed, large, need);
    climask |= need;
    noiseparam = -2;
}

bool SearchThreadEnv::climateMayBeIn(int nptype, double px, double pz, int lo, int hi)
{
    bool full = g.dim == DIM_OVERWORLD && g.seed == seed && g.bn.nptype == -1;
    if (!full && !(climseed == seed && (climask & (1U << nptype))))
    {
        if (climseed != seed)
        {
            climask = 0;
            climjobsok = false;
            climseed = seed;
        }
        DoublePerlinNoise *dp = &g.bn.climate[nptype];
        if (!climjobsok)
        {   // the jobs leave the octaves of the noises in climask as they are
            if (g.dim == DIM_OVERWORLD)
                g.dim = DIM_UNDEF;
            setBiomeSeedJobs(&g.bn, seed, large, (1U << NP_MAX) - 1, climjobs);
            for (int i = 0, j = 0; i < NP_MAX; i++)
            {
                climjob0[i] = j;
                climpairs[i] = 0;
                j += g.bn.climate[i].octA.octcnt + g.bn.climate[i].octB.octcnt;
            }
            if (!climrestok)
            {   // the bound in units of the parameter, with a margin for
                // the rounding of the partial sums and of the conversion
                for (int i = 0; i < NP_MAX; i++)
                {
                    const DoublePerlinNoise *d = &g.bn.climate[i];
                    int na = d->octA.octcnt, nb = d->octB.octcnt;
                    const PerlinJob *jb = climjobs + climjob0[i];
                    for (int k = 0; k <= na && k < 10; k++)
                    {
                        double amp = 0;
                        for (int o = k; o < na; o++)
                            amp += fabs(jb[o].amplitude);
                        for (int o = k; o < nb; o++)
                            amp += fabs(jb[na+o].amplitude);
                        climrest[i][k] = 10000.0 * d->amplitude * PERLIN_VALUE_BOUND * amp + 2;
                    }
                }
                climrestok = true;
            }
            climjobsok = true;
            noiseparam = -2;
        }

        // Add one octave pair after the other, until the rest cannot bring
        // the value into the range or all octaves are initialized.
        int na = dp->octA.octcnt;
        if (dp->octB.octcnt != na || na >= 10)
        {   // not a layout this supports: initialize the noise as a whole
            init4Climate(1U << nptype);
        }
        else
        {
            double v = 0;
            int k = 0;
            while (true)
            {
                if (k < climpairs[nptype])
                {
                    v += 10000.0 * sampleDoublePerlinOctaves(dp, k, climpairs[nptype], px, 0, pz);
                    k = climpairs[nptype];
                }
                if (k == na)
                    break;
                double r = climrest[nptype][k];
                if (v - r > hi || v + r < lo)
                    return false;
                PerlinJob *jb = climjobs + climjob0[nptype];
                PerlinJob pair[2] = { jb[k], jb[na+k] };
                xPerlinInitJobs(pair, 2);
                climpairs[nptype] = k + 1;
            }
            climask |= 1U << nptype;
        }
    }
    int64_t v = sampleBiomeNoisePara(&g.bn, nptype, px, pz);
    return v >= lo && v <= hi;
}

bool SearchThreadEnv::climateMayBeAt(const BiomeClimateBounds& cb, const int *paras,
                                     int npara, int x, int z)
{
    if (npara <= 0)
        return true;
    init4Climate(1U << NP_SHIFT);
    double px, pz;
    getBiomeNoisePos(&g.bn, x, z, 0, &px, &pz);
    for (int i = 0; i < npara; i++)
    {
        int p = paras[i];
        if (!climateMayBeIn(p, px, pz, cb.lo[p], cb.hi[p]))
            return false;
    }
    return true;
}

bool SearchThreadEnv::biomesMayBeAt(const uint64_t biomes[4], int x, int z)
{
    std::array<uint64_t, 4> key = { biomes[0], biomes[1], biomes[2], biomes[3] };
    auto it = setbounds.find(key);
    if (it == setbounds.end())
    {
        SetBounds b = {};
        if (getBiomeClimateBounds(&b.cb, mc, biomes))
            b.npara = selectClimateParas(b.cb, b.paras);
        it = setbounds.emplace(key, b).first;
    }
    const SetBounds& b = it->second;
    return climateMayBeAt(b.cb, b.paras, b.npara, x, z);
}

void SearchThreadEnv::prepareSurfaceNoise(int dim)
{
    if (surfdim != dim)
    {
        initSurfaceNoise(&sn, dim, seed);
        surfdim = dim;
    }
}

// The position buffers can exceed the stacksize on some platforms,
// and dynamic heap allocation is too slow. So instead, we assign a
// static memory region on the heap.
static Pos* getPosBuf(uint32_t node)
{
#if DEBUG
    if (node >= 100) return NULL; // fatal
#endif
    thread_local std::vector<Pos> buf(100 * MAX_INSTANCES);
    return &buf[node * MAX_INSTANCES];
}

static
int _testTreeAt(
    Pos                         at,             // relative origin
    SearchThreadEnv           * env,            // thread-local environment
    Pos                       * path,           // output center position(s)
    int                         node
)
{
    const ConditionTree *tree = &env->condtree;
    const Condition& c = tree->condvec[node];
    const std::vector<char>& branches = tree->references[c.save];
    int st, br;
    int rx1, rz1, rx2, rz2;
    Pos pos;
    Pos *inst = getPosBuf(node);
    if (path && env->traceAt)
        env->traceAt[node] = at;

    switch (c.type)
    {
    case F_SPIRAL:

        st = COND_FAILED;
        {   // run a spiral iterator over the rectangle
            int step = c.step ? c.step : 512;
            int x1, z1, x2, z2;
            int64_t rmax; // squared radius, exceeds the int range beyond 46340
            if (c.rmax > 0)
            {
                rmax = c.rmax - 1;
                x1 = at.x - rmax;
                z1 = at.z - rmax;
                x2 = at.x + rmax;
                z2 = at.z + rmax;
                rmax = rmax * rmax + 1;
            }
            else
            {
                rmax = 0;
                x1 = c.x1 + at.x;
                z1 = c.z1 + at.z;
                x2 = c.x2 + at.x;
                z2 = c.z2 + at.z;
            }

            rx1 = floordiv(x1, step);
            rz1 = floordiv(z1, step);
            rx2 = floordiv(x2, step);
            rz2 = floordiv(z2, step);

            int rx = (rx1 + rx2) >> 1;
            int rz = (rz1 + rz2) >> 1;
            int i = 0, dl = 1;
            int dx = 1, dz = 0;
            while (true)
            {
                bool inx = (rx >= rx1 && rx <= rx2);
                bool inz = (rz >= rz1 && rz <= rz2);
                if (!inx && !inz)
                    break;
                if (inx && inz)
                {
                    pos.x = rx * step;
                    pos.z = rz * step;

                    bool inr = true;
                    if (rmax)
                    {
                        int dx = pos.x - at.x;
                        int dz = pos.z - at.z;
                        int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
                        inr = (rsq < rmax);
                    }
                    else if (pos.x < x1 || pos.x > x2 || pos.z < z1 || pos.z > z2)
                    {
                        inr = false;
                    }

                    if (inr)
                    {
                        // children are combined via AND at the current position
                        int sta = COND_OK;
                        for (int b : branches)
                        {
                            int stb = _testTreeAt(pos, env, path, b);
                            if (*env->stop)
                                return COND_FAILED;
                            if (stb < sta)
                                sta = stb;
                            if (sta == COND_FAILED)
                                break;
                        }
                        if (sta == COND_MAYBE_POS_VALID )
                            sta = COND_MAYBE_POS_INVAL; // position moves => invalidate
                        if (sta > st)
                            st = sta;
                        if (path && st >= COND_MAYBE_POS_VALID)
                            path[c.save] = pos;
                        if (st == COND_OK)
                            return COND_OK;
                    }
                }
                rx += dx;
                rz += dz;
                if (++i == dl)
                {
                    i = 0;
                    int tmp = dx;
                    dx = -dz;
                    dz = tmp;
                    if (dz == 0)
                        dl++;
                }
            }
        }
        return st;


    case F_SCALE_TO_NETHER:
        pos.x = at.x / 8;
        pos.z = at.z / 8;
        goto L_scaled_to_dim;
    case F_SCALE_TO_OVERWORLD:
        pos.x = at.x * 8;
        pos.z = at.z * 8;
        goto L_scaled_to_dim;

    L_scaled_to_dim:
        st = COND_OK;
        for (int b : branches)
        {
            int sta = _testTreeAt(pos, env, path, b);
            if (*env->stop)
                return COND_FAILED;
            if (sta < st)
                st = sta;
            if (st == COND_FAILED)
                break;
        }
        if (path && st >= COND_MAYBE_POS_VALID)
            path[c.save] = pos;
        return st;


    case F_LOGIC_OR:
        if (branches.empty())
        {
            if (path)
                path[c.save].x = path[c.save].z = -1;
            return COND_OK; // empty ORs are ignored
        }
        else
        {
            int b_ok = 0;
            st = COND_FAILED;
            for (int b : branches)
            {
                int sta = _testTreeAt(at, env, path, b);
                if (*env->stop)
                    return COND_FAILED;
                if (sta > st)
                    st = sta;
                if (st >= COND_MAYBE_POS_VALID)
                    b_ok = b;
                if (sta == COND_OK && path && env->traceOr)
                    env->traceOr[c.save] = b;
                if (st == COND_OK)
                    break;
            }
            if (path && st >= COND_MAYBE_POS_VALID)
            {
                path[c.save] = at;
                for (int b : branches)
                {   // invalidate the other branches
                    if (b == b_ok)
                        continue;
                    Pos *p = path + tree->condvec[b].save;
                    p->x = p->z = -1;
                }
            }
        }
        return st;


    case F_LOGIC_NOT: //qDebug() << at.x << at.z;
        if (branches.empty())
            return COND_OK;
        st = COND_OK;
        for (int b : branches)
        {
            int sta = _testTreeAt(at, env, path, b);
            if (*env->stop)
                return COND_FAILED;
            if (sta == COND_OK)
                return COND_FAILED;
            if (sta != COND_FAILED)
                st = std::min(st, sta);
        }
        return st;

    case F_LUA:
        st = COND_OK;
        if (lua_State *L = env->l_states[c.hash])
        {
            Pos *buf = path ? path : &inst[0];
            for (int b : branches)
            {
                int sta = _testTreeAt(at, env, buf, b);
                if (*env->stop)
                    return COND_FAILED;
                if (sta < st) {
                    st = sta;
                    if (st == COND_FAILED)
                        return st;
                }
            }
            if (st <= COND_MAYBE_POS_INVAL)
                return st;
            int sta = runCheckScript(L, at, env, env->searchpass, buf, &c);
            if (*env->stop)
                return COND_FAILED;
            if (sta < st)
                st = sta;
        }
        return st;

    default:

        if (branches.empty())
        {   // this is a leaf node => check only for presence of instances
            int icnt = c.count;
            st = testCondAt(at, env, &inst[0], &icnt, &c);
            if (path && st >= COND_MAYBE_POS_VALID)
            {
                if (icnt == 1)
                    path[c.save] = inst[0];
                else if (icnt > 1 && st == COND_OK)
                    path[c.save] = inst[0];
                else
                    path[c.save].x = path[c.save].z = -1;
            }
            return st;
        }

        br = g_filterinfo.list[c.type].branch;

        if (br == FilterInfo::BR_NONE || (br == FilterInfo::BR_CLUST && c.count != 1))
        {   // this condition cannot branch, position of multiple instances
            // will be averaged to a center point
            if (c.type == 0)
            {   // this is the root condition
                st = COND_OK;
                pos = at;
            }
            else
            {
                st = testCondAt(at, env, &inst[0], NULL, &c);
                if (st == COND_FAILED || st == COND_MAYBE_POS_INVAL)
                    return st;
                pos = inst[0]; // center point of instances
            }
            for (char b : branches)
            {
                if (st == COND_FAILED)
                    break;
                int sta = _testTreeAt(pos, env, path, b);
                if (*env->stop)
                    return COND_FAILED;
                if (sta < st)
                    st = sta;
            }
            if (path && st >= COND_MAYBE_POS_VALID)
                path[c.save] = pos;
            return st;
        }
        else
        {   // check each instance individually, splitting the instances into
            // independent subbranches that are combined via OR
            int icnt = MAX_INSTANCES;
            st = testCondAt(at, env, &inst[0], &icnt, &c);
            if (st == COND_FAILED || st == COND_MAYBE_POS_INVAL)
                return st;
            int sta = COND_FAILED;
            int iok = 0;
            for (int i = 0; i < icnt; i++) // OR instance subbranches
            {
                int stb = COND_OK;
                pos = inst[i];
                for (int b : branches) // AND dependent conditions
                {
                    int stc = _testTreeAt(pos, env, path, b);
                    if (*env->stop)
                        return COND_FAILED;
                    // worst branch dictates status for instance
                    if (stc < stb)
                        stb = stc;
                    if (stb == COND_FAILED)
                        break;
                }
                // best instance dictates status
                if (stb > sta) {
                    sta = stb;
                    if (sta >= COND_MAYBE_POS_VALID)
                        iok = i; // save position with ok path
                }
                if (sta >= st)
                    break; // status is as good as we need
            }
            // status cannot be better than it was for this condition
            if (sta < st)
                st = sta;
            if (path && st >= COND_MAYBE_POS_VALID)
                path[c.save] = inst[iok];
            return st;
        }
    }
}

// The expected cost of evaluating the root's children in an order, with the
// measured cost and failure rate of each (the evaluation stops at the first
// failure). Children that were never timed count as free, so that a new
// order tries them early and measures them.
static double expectedOrderCost(const SearchThreadEnv *env, const std::vector<char>& order)
{
    double cost = 0, reach = 1;
    for (char b : order)
    {
        const SearchThreadEnv::ChildStat& cs = env->rootstat[(int)b];
        double c = cs.timed > 0 ? cs.ns / cs.timed : 0;
        double pfail = (cs.fails + 1) / (cs.calls + 2);
        cost += reach * c;
        reach *= 1 - pfail;
    }
    return cost;
}

// Sort the root's children by their measured cost per rejection, which
// minimizes the expected cost for independent tests. The new order is only
// taken when it promises to be clearly cheaper: the measurements of the
// later children are conditional on the earlier ones passing, so small
// differences are noise and swapping on them costs more than it saves.
static void orderRootChildren(SearchThreadEnv *env)
{
    std::vector<char> order = env->rootorder;
    auto key = [env](char b) {
        const SearchThreadEnv::ChildStat& cs = env->rootstat[(int)b];
        double c = cs.timed > 0 ? cs.ns / cs.timed : 0;
        double pfail = (cs.fails + 1) / (cs.calls + 2);
        return c / pfail;
    };
    std::stable_sort(order.begin(), order.end(),
        [&](char a, char b) { return key(a) < key(b); });
    if (order != env->rootorder &&
        expectedOrderCost(env, order) < 0.85 * expectedOrderCost(env, env->rootorder))
    {
        env->rootorder = order;
    }
    for (SearchThreadEnv::ChildStat& cs : env->rootstat)
    {   // older measurements count less, so the order can follow changes
        cs.ns *= 0.5;
        cs.timed *= 0.5;
        cs.calls *= 0.5;
        cs.fails *= 0.5;
    }
}

// The full 64-bit pass at the root, with the children in the measured order.
static int testRootChildren(Pos at, SearchThreadEnv *env)
{
    uint64_t n = env->rootcalls++;
    // time the first calls and then every 16th
    bool timed = n < 256 || (n & 15) == 0;
    int st = COND_OK;
    for (char b : env->rootorder)
    {
        SearchThreadEnv::ChildStat& cs = env->rootstat[(int)b];
        std::chrono::steady_clock::time_point t0;
        if (timed)
            t0 = std::chrono::steady_clock::now();
        int sta = _testTreeAt(at, env, NULL, b);
        if (timed)
        {
            cs.ns += std::chrono::duration<double, std::nano>(
                std::chrono::steady_clock::now() - t0).count();
            cs.timed += 1;
        }
        cs.calls += 1;
        if (*env->stop)
            return COND_FAILED;
        if (sta < st)
            st = sta;
        if (st == COND_FAILED)
        {
            cs.fails += 1;
            break;
        }
    }
    // reorder after 32, 64, ... 4096 calls and then every 4096 calls
    n++;
    if ((n & 4095) == 0 || (n >= 32 && n < 4096 && (n & (n - 1)) == 0))
        orderRootChildren(env);
    return st;
}

// The pass on the tree. The root (id 0) combines its children with AND at
// the origin; in the full 64-bit pass without a path the children receive
// nothing from each other (each is tested at the origin and writes no
// positions), so they can be evaluated in any order.
static int testTreePass(Pos at, SearchThreadEnv *env, int pass, Pos *path)
{
    env->searchpass = pass;
    if (pass == PASS_FULL_64 && !path && env->adaptiveorder &&
        env->rootorder.size() > 1 && env->condtree.condvec[0].type == F_SELECT)
    {
        return testRootChildren(at, env);
    }
    return _testTreeAt(at, env, path, 0);
}

int testTreeAt(
    Pos                         at,             // relative origin
    SearchThreadEnv           * env,            // thread-local environment
    int                         pass,           // search pass
    Pos                       * path            // ok trigger positions
)
{
    if (pass != PASS_FAST_48)
    {   // do a fast check before continuing with slower checks
        int st = testTreePass(at, env, PASS_FAST_48, NULL);
        if (st == COND_FAILED)
            return st;
    }
    return testTreePass(at, env, pass, path);
}

int testTreeAt64Only(Pos at, SearchThreadEnv *env, Pos *path)
{
    return testTreePass(at, env, PASS_FULL_64, path);
}

bool spawnCenteredConditions(const std::vector<Condition>& cv, int mc,
                             std::vector<Condition> *out, QString *err, int *spawnId)
{
    if (mc < g_filterinfo.list[F_SPAWN].mcmin)
    {
        *err = QApplication::translate("Filter", "Minecraft %1 has no fixed world spawn: "
            "search around 0, 0 instead.").arg(mc2str(mc));
        return false;
    }
    bool used[100] = {};
    for (const Condition& c : cv)
        if (c.save >= 0 && c.save < 100)
            used[c.save] = true;
    int id = 99;
    while (id > 0 && used[id])
        id--;
    if (id <= 0)
    {
        *err = QApplication::translate("Filter", "The search around the spawn needs a free "
            "condition ID (1 to 99), but all are in use.");
        return false;
    }
    Condition sp;
    memset(&sp, 0, sizeof(sp));
    sp.version = Condition::VER_CURRENT;
    sp.type = F_SPAWN;
    sp.save = id;
    sp.relative = 0;
    sp.count = 1;
    // (the spawn is always within this area; see getSpawn())
    sp.x1 = sp.z1 = -30000000;
    sp.x2 = sp.z2 = 30000000;
    out->clear();
    out->reserve(cv.size() + 1);
    out->push_back(sp);
    for (Condition c : cv)
    {
        if (c.relative == 0)
            c.relative = id;
        out->push_back(c);
    }
    if (spawnId)
        *spawnId = id;
    return true;
}

bool treeFast48IsPure(const ConditionTree& tree)
{
    for (const Condition& c : tree.condvec)
        if (c.type == F_LUA)
            return false;
    return true;
}


// The quad tables are built once on first use; a function-local static is
// initialized thread-safely, so the lookups in the search hot path need no lock.
static std::map<uint64_t, QuadInfo> buildQHInfo()
{
    std::map<uint64_t, QuadInfo> qh_info;
    {
        StructureConfig sc;
        getStructureConfig(Swamp_Hut, MC_NEWEST, &sc);
        sc.salt = 0; // ignore version dependent salt offsets

        for (const uint64_t *cst = low20QuadHutBarely; *cst; cst++)
        {
            for (uint64_t s = *cst;; s += 0x100000)
            {
                // find a quad-hut for this constellation
                Pos pc;
                if (scanForQuads(sc, 128, s, low20QuadHutBarely, 20, 0, 0, 0, 1, 1, &pc, 1) < 1)
                    continue;
                qreal rad = isQuadBase(sc, s, 160);
                if (rad == 0)
                    continue;

                QuadInfo *qi = &qh_info[*cst];
                qi->rad = rad;
                qi->c = *cst;
                qi->p[0] = getFeaturePos(sc, s, 0, 0);
                qi->p[1] = getFeaturePos(sc, s, 0, 1);
                qi->p[2] = getFeaturePos(sc, s, 1, 0);
                qi->p[3] = getFeaturePos(sc, s, 1, 1);
                qi->afk = getOptimalAfk(qi->p, 7,7,9, &qi->spcnt);
                qi->typ = Swamp_Hut;

                switch (getQuadHutCst(*cst))
                {
                case CST_IDEAL:   qi->flt = F_QH_IDEAL;   break;
                case CST_CLASSIC: qi->flt = F_QH_CLASSIC; break;
                case CST_NORMAL:  qi->flt = F_QH_NORMAL;  break;
                default:          qi->flt = F_QH_BARELY;
                }
                break;
            }
        }
    }
    return qh_info;
}

static const QuadInfo *getQHInfo(uint64_t cst)
{
    static const std::map<uint64_t, QuadInfo> qh_info = buildQHInfo();
    auto it = qh_info.find(cst);
    if (it == qh_info.end())
        return nullptr;
    else
        return &it->second;
}

static std::map<uint64_t, QuadInfo> buildQMInfo()
{
    std::map<uint64_t, QuadInfo> qm_info;
    {
        StructureConfig sc;
        getStructureConfig(Monument, MC_NEWEST, &sc);
        sc.salt = 0;

        for (const uint64_t *s = g_qm_90; *s; s++)
        {
            QuadInfo *qi = &qm_info[*s];
            qi->rad = isQuadBase(sc, *s, 160);
            qi->c = *s;
            qi->p[0] = getLargeStructurePos(sc, *s, 0, 0);
            qi->p[1] = getLargeStructurePos(sc, *s, 0, 1);
            qi->p[2] = getLargeStructurePos(sc, *s, 1, 0);
            qi->p[3] = getLargeStructurePos(sc, *s, 1, 1);
            qi->afk = getOptimalAfk(qi->p, 58,0/*23*/,58, &qi->spcnt);
            qi->afk.x -= 29;
            qi->afk.z -= 29;
            qi->typ = Monument;
        }
    }
    return qm_info;
}

static const QuadInfo *getQMInfo(uint64_t s48)
{
    static const std::map<uint64_t, QuadInfo> qm_info = buildQMInfo();
    auto it = qm_info.find(s48);
    if (it == qm_info.end())
        return nullptr;
    else
        return &it->second;
}


static bool isVariantOk(const Condition *c, SearchThreadEnv *e, int stype, int varbiome, Pos *pos)
{
    StructureVariant sv;

    if (stype == Village)
    {
        if (e->mc < MC_1_10) return true;
        getVariant(&sv, stype, e->mc, e->seed, pos->x, pos->z, varbiome);
        if (c->varflags & Condition::VAR_ABANODONED)
        {
            if ((c->varflags & Condition::VAR_NOT) && sv.abandoned)
                return false;
            if (!(c->varflags & Condition::VAR_NOT) && !sv.abandoned)
                return false;
        }
        if (!(c->varflags & Condition::VAR_WITH_START) || e->mc < MC_1_14) return true;
    }
    else if (stype == Bastion)
    {
        if (e->mc <= MC_1_15) return true;
        getVariant(&sv, stype, e->mc, e->seed, pos->x, pos->z, -1);
        if (!(c->varflags & Condition::VAR_WITH_START)) return true;
    }
    else if (stype == Ruined_Portal || stype == Ruined_Portal_N)
    {
        if (e->mc <= MC_1_15) return true;
        e->init4Dim(stype == Ruined_Portal ? DIM_OVERWORLD : DIM_NETHER);
        varbiome = getBiomeAt(&e->g, 4, (pos->x >> 2) + 2, 0, (pos->z >> 2) + 2);
        getVariant(&sv, stype, e->mc, e->seed, pos->x, pos->z, varbiome);
        if (!(c->varflags & Condition::VAR_WITH_START)) return true;
    }
    else if (stype == Igloo)
    {
        if (!(c->varflags & Condition::VAR_BASEMENT)) return true;
        getVariant(&sv, stype, e->mc, e->seed, pos->x, pos->z, -1);
        return (c->varflags & Condition::VAR_NOT ? !sv.basement : sv.basement);
    }
    else if (stype == End_City)
    {
        const bool forceShip = c->type == F_ENDCITYSHIP;
        const bool forceNoShip = c->type == F_ENDCITY;
        if (!forceShip && !forceNoShip && !(c->varflags & Condition::VAR_ENDSHIP)) return true;
        Piece pieces[END_CITY_PIECES_MAX];
        int i, n = getEndCityPieces(pieces, e->seed, pos->x >> 4, pos->z >> 4);
        bool withship = forceShip || (!(c->varflags & Condition::VAR_NOT) && !forceNoShip);
        for (i = 0; i < n; i++)
            if (pieces[i].type == END_SHIP)
                return withship;
        return !withship;
    }
    else if (stype == Fortress)
    {
        const bool find2x2 = c->varflags & Condition::VAR_DENSE_BB;
        const bool find3x1 = c->varflags & Condition::VAR_FORTRESS_3X1;
        if (!find2x2 && !find3x1) return true;
        enum { FP_MAX = 400 };
        Piece p[FP_MAX];
        const int n = getFortressPieces(p, FP_MAX, e->mc, e->seed,
            pos->x >> 4, pos->z >> 4);
        const FortressLayoutResult layouts = findFortressLayouts(p, n,
            find2x2, find3x1);

        // A 2x2 result wins when both options match. This preserves the exact
        // position yielded by old saved conditions when the new option is also
        // enabled.
        if (find2x2 && layouts.has2x2)
        {
            *pos = layouts.legacy2x2Position;
            return true;
        }
        if (find3x1 && layouts.has3x1)
        {
            for (const FortressLayoutMatch& match : layouts.matches)
            {
                if (match.type == FORTRESS_LAYOUT_3X1)
                {
                    *pos = match.position;
                    return true;
                }
            }
        }
        return false;
    }
    else
    {
        return true;
    }

    // check start piece
    uint64_t idxbits = c->varstart;
    while (idxbits)
    {
        int idx = __builtin_ctzll(idxbits);
        idxbits &= idxbits - 1;
        if ((size_t)idx < sizeof(g_start_pieces) / sizeof(g_start_pieces[0]))
        {
            const StartPiece *sp = g_start_pieces + idx;
            if (sp->stype == stype && sp->start == sv.start)
            {
                if (sp->biome != -1 && sp->biome != sv.biome)
                    continue;
                if (sp->giant != -1 && sp->giant != sv.giant)
                    continue;
                return true;
            }
        }
    }
    return false;
}

static bool intersectLineLine(double ax1, double az1, double ax2, double az2, double bx1, double bz1, double bx2, double bz2)
{
    double ax = ax2 - ax1, az = az2 - az1;
    double bx = bx2 - bx1, bz = bz2 - bz1;
    double adotb = ax * bz - az * bx;
    if (adotb == 0)
        return false; // parallel

    double cx = bx1 - ax1, cz = bz1 - az1;
    double t;
    t = (cx * az - cz * ax) / adotb;
    if (t < 0 || t > 1)
        return false;
    t = (cx * bz - cz * bx) / adotb;
    if (t < 0 || t > 1)
        return false;

    return true;
}

// does the line segment l1->l2 intersect the rectangle r1->r2
static bool intersectRectLine(double rx1, double rz1, double rx2, double rz2, double lx1, double lz1, double lx2, double lz2)
{
    if (lx1 >= rx1 && lx1 <= rx2 && lz1 >= rz1 && lz1 <= rz2) return true;
    if (lx2 >= rx1 && lx2 <= rx2 && lz2 >= rz1 && lz2 <= rz2) return true;
    if (intersectLineLine(lx1, lz1, lx2, lz2, rx1, rz1, rx1, rz2)) return true;
    if (intersectLineLine(lx1, lz1, lx2, lz2, rx1, rz2, rx2, rz2)) return true;
    if (intersectLineLine(lx1, lz1, lx2, lz2, rx2, rz2, rx2, rz1)) return true;
    if (intersectLineLine(lx1, lz1, lx2, lz2, rx2, rz1, rx1, rz1)) return true;
    return false;
}

static bool isInnerRingOk(int mc, uint64_t seed, int x1, int z1, int x2, int z2, int r1, int r2)
{
    StrongholdIter sh;
    Pos p = initFirstStronghold(&sh, mc, seed);

    if (p.x >= x1 && p.x <= x2 && p.z >= z1 && p.z <= z2)
        return true;
    // Do a ray cast analysis, checking if any of the generation angles intersect the area.
    double c, s;
    c = cos(sh.angle + M_PI*2/3);
    s = sin(sh.angle + M_PI*2/3);
    if (intersectRectLine(x1, z1, x2, z2, c*r1, s*r1, c*r2, s*r2))
        return true;
    c = cos(sh.angle + M_PI*4/3);
    s = sin(sh.angle + M_PI*4/3);
    if (intersectRectLine(x1, z1, x2, z2, c*r1, s*r1, c*r2, s*r2))
        return true;

    return false;
}

static int f_confine(void *data, int x, int z, double p)
{
    (void) x; (void) z;
    double *lim = (double*) data;
    return p < lim[0] || p > lim[1];
}

struct track_minmax_t
{
    Pos posmin, posmax;
    double vmin, vmax;
};
static int f_track_minmax(void *data, int x, int z, double p)
{
    track_minmax_t *info = (track_minmax_t *) data;
    if (p < info->vmin)
    {
        info->posmin.x = x;
        info->posmin.z = z;
        info->vmin = p;
    }
    if (p > info->vmax)
    {
        info->posmax.x = x;
        info->posmax.z = z;
        info->vmax = p;
    }
    return 0;
}


// The structures that isViableStructurePos() accepts without a biome check.
static bool structureViableAnywhere(int st, int mc, int dim)
{
    switch (st)
    {
    case Ruined_Portal:
    case Ruined_Portal_N:
        return mc > MC_1_15 && (dim == DIM_OVERWORLD || st == Ruined_Portal_N);
    case Geode:
        return mc > MC_1_16 && dim == DIM_OVERWORLD;
    case Mineshaft:
        return dim == DIM_OVERWORLD;
    default:
        return false;
    }
}

// Can the biome checks of isViableStructurePos() pass? The climate bounds of
// the biomes they need often rule that out with a few octaves of one or two
// climate noises, which spares the initialization of the whole generator.
static bool structureBiomesMayBe(SearchThreadEnv *env, int st, Pos pc)
{
    // villages and outposts accept too many climates for this to pay off
    if (st == Village || st == Outpost)
        return true;
    StructureBiomeCheck checks[5];
    int n = getStructureBiomeChecks(st, env->mc, env->seed, pc.x, pc.z, checks);
    if (n <= 0)
        return true;
    for (int i = 0; i < n; i++)
        if (env->biomesMayBeAt(checks[i].biomes, checks[i].x, checks[i].z))
            return true;
    return false;
}

struct sample_boime_t
{
    const Condition *cond;
    SearchThreadEnv *env;
    Pos at;
    int64_t rmaxsq; // the squared radius can exceed the int range
    int n;
    int64_t xsum;
    int64_t zsum;
    Pos *cent;
    int *imax;
    std::atomic_bool *stop;
};

// Can the biome at a 1:4 position be an included one? The climate bounds of
// the included biomes often rule that out with one or two noises, which are
// then the only ones that need initializing.
static bool biomeMayBeIncluded(sample_boime_t *info, int x, int z)
{
    const Condition *c = info->cond;
    return info->env->climateMayBeAt(c->cb, c->cbpara, c->ncbpara, x, z);
}

static int f_biome_sampler(Generator *g, int scale, int x, int y, int z, void *data)
{
    sample_boime_t *info = (sample_boime_t*) data;
    if (info->stop && *info->stop)
        return -2;
    if (info->rmaxsq)
    {
        int dx = (x * scale) - info->at.x;
        int dz = (z * scale) - info->at.z;
        int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
        if (rsq >= info->rmaxsq)
            return -1;
    }

    if (info->cond->ncbpara && !biomeMayBeIncluded(info, x, z))
        return 0;
    info->env->init4Dim(DIM_OVERWORLD);

    int id = getBiomeAt(g, scale, x, y, z);
    uint64_t incl = 0, excl = 0;
    if (id < 128) {
        incl = info->cond->biomeToFind & (1ULL << id);
        excl = info->cond->biomeToExcl & (1ULL << id);
    } else {
        incl = info->cond->biomeToFindM & (1ULL << (id-128));
        excl = info->cond->biomeToExclM & (1ULL << (id-128));
    }
    if (incl != 0)
    {
        x *= scale;
        z *= scale;
        if (info->imax && info->n < MAX_INSTANCES)
            info->cent[info->n] = Pos{x, z};
        info->xsum += x;
        info->zsum += z;
        info->n++;
        return 1;
    }
    if (excl != 0)
    {
        return 0;
    }
    return 0;
}

static int f_noise_sampler(Generator *g, int scale, int x, int y, int z, void *data)
{
    (void) y;
    sample_boime_t *info = (sample_boime_t*) data;
    if (info->stop && *info->stop)
        return -2;
    if (info->rmaxsq)
    {
        int dx = (x * scale) - info->at.x;
        int dz = (z * scale) - info->at.z;
        int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
        if (rsq >= info->rmaxsq)
            return -1;
    }

    const Condition *cond = info->cond;
    double v = sampleDoublePerlin(&g->bn.climate[cond->para], x, 0, z);
    double vmin = cond->minmax & Condition::E_TEST_LOWER ? cond->vmin : -INFINITY;
    double vmax = cond->minmax & Condition::E_TEST_UPPER ? cond->vmax : +INFINITY;

    v *= 10000;

    bool ok = (v > vmin && v < vmax);
    if (cond->flags & Condition::FLG_INVERT)
        ok = !ok;

    if (ok)
    {
        x *= scale;
        z *= scale;
        if (info->imax && info->n < MAX_INSTANCES)
            info->cent[info->n] = Pos{x, z};
        info->xsum += x;
        info->zsum += z;
        info->n++;
        return 1;
    }
    return 0;
}



/* Tests if a condition is satisfied with 'at' as origin for a search pass.
 * If sufficiently satisfied (check return value) then:
 * when 'imax' is NULL, the center position is written to 'cent[0]'
 * otherwise a maximum number of '*imax' instance positions are stored in 'cent'
 * and '*imax' is overwritten with the number of found instances.
 * ('*imax' should be at most MAX_INSTANCES)
 */
int
testCondAt(
    Pos                         at,             // relative origin
    SearchThreadEnv           * env,            // thread-local environment
    Pos                       * cent,           // output center position(s)
    int                       * imax,           // max instances (NULL for avg)
    const Condition           * cond            // condition to check
    )
{
    int x1, x2, z1, z2;
    int rx1, rx2, rz1, rz2, rx, rz;
    Pos pc;
    StructureConfig sconf;
    int qual, valid;
    int64_t xt, zt;
    int st;
    int i, n, icnt;
    int64_t s, r, rmin, rmax;
    const uint64_t *seeds;
    Pos *p = getPosBuf(0);

    const FilterInfo& finfo = g_filterinfo.list[cond->type];

    if ((st = finfo.stype) > 0)
    {
        if (!getStructureConfig_override(finfo.stype, env->mc, &sconf))
            return COND_FAILED;
    }
    else memset(&sconf, 0, sizeof(sconf)); // never relevant, but clang-analyzer complains

    if (cond->rmax > 0)
    {
        rmax = cond->rmax - 1;
        x1 = at.x - rmax;
        z1 = at.z - rmax;
        x2 = at.x + rmax;
        z2 = at.z + rmax;
        rmax = rmax * rmax + 1;
    }
    else
    {
        rmax = 0;
        x1 = cond->x1 + at.x;
        z1 = cond->z1 + at.z;
        x2 = cond->x2 + at.x;
        z2 = cond->z2 + at.z;
    }

    switch (cond->type)
    {
    case F_SPIRAL:
    case F_SPIRAL_4:
    case F_SPIRAL_16:
    case F_SPIRAL_64:
    case F_SPIRAL_256:
    case F_SPIRAL_512:
    case F_SPIRAL_1024:
    case F_SCALE_TO_NETHER:
    case F_SCALE_TO_OVERWORLD:
    case F_LOGIC_OR:
    case F_LOGIC_NOT:
    case F_LUA:
        // helper conditions should not reach here
        //exit(1);
        return COND_OK;

    case F_QH_IDEAL:
        seeds = low20QuadIdeal;
        goto L_qh_any;
    case F_QH_CLASSIC:
        seeds = low20QuadClassic;
        goto L_qh_any;
    case F_QH_NORMAL:
        seeds = low20QuadHutNormal;
        goto L_qh_any;
    case F_QH_BARELY:
        seeds = low20QuadHutBarely;

L_qh_any:
        rx1 = x1 >> 9;
        rz1 = z1 >> 9;
        rx2 = x2 >> 9;
        rz2 = z2 >> 9;

        n = scanForQuads(
                sconf, 128, (env->seed) & MASK48, seeds, 20, sconf.salt,
                rx1, rz1, rx2 - rx1 + 1, rz2 - rz1 + 1, &p[0], MAX_INSTANCES);
        if (n < 1)
            return COND_FAILED;
        icnt = 0;
        for (i = 0; i < n; i++)
        {
            pc = p[i];
            s = moveStructure(env->seed, -pc.x, -pc.z);

            // find the constellation info
            const QuadInfo *qi = getQHInfo((s + sconf.salt) & 0xfffff);
            if (!qi || qi->flt > cond->type)
                continue;

            pc.x = (pc.x << 9) + qi->afk.x;
            pc.z = (pc.z << 9) + qi->afk.z;

            if (cond->skipref && pc.x == at.x && pc.z == at.z)
                continue;
            if (rmax)
            {
                int dx = pc.x - at.x;
                int dz = pc.z - at.z;
                int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
                if (rsq >= rmax)
                    continue;
            }
            else if (pc.x < x1 || pc.x > x2 || pc.z < z1 || pc.z > z2)
            {
                continue;
            }
            // we don't support finding the center of multiple
            // quad huts, instead we just return the first one
            // (unless we are looking for all instances)
            cent[icnt++] = pc;
            if (imax && icnt >= *imax)
                return COND_OK;
            if (imax == NULL)
                break;
        }
        if (imax)
            *imax = icnt;
        if (icnt > 0)
            return COND_OK;
        return COND_FAILED;

    case F_QM_95:   qual = 58*58*4 * 95 / 100;  goto L_qm_any;
    case F_QM_90:   qual = 58*58*4 * 90 / 100;
L_qm_any:

        rx1 = x1 >> 9;
        rz1 = z1 >> 9;
        rx2 = x2 >> 9;
        rz2 = z2 >> 9;
        // we don't really need to check for more than one instance here
        n = scanForQuads(
                sconf, 160, (env->seed) & MASK48, g_qm_90, 48, sconf.salt,
                rx1, rz1, rx2 - rx1 + 1, rz2 - rz1 + 1, &p[0], 1);
        if (n < 1)
            return COND_FAILED;
        icnt = 0;
        for (i = 0; i < n; i++)
        {
            rx = p[i].x; rz = p[i].z;
            s = moveStructure(env->seed, -rx, -rz);
            if (qmonumentQual(s + sconf.salt) < qual)
                continue;
            // a large custom salt can carry the sum past 48 bits
            const QuadInfo *qi = getQMInfo((s + sconf.salt) & MASK48);
            if (!qi)
                continue;
            pc.x = (rx << 9) + qi->afk.x;
            pc.z = (rz << 9) + qi->afk.z;

            if (cond->skipref && pc.x == at.x && pc.z == at.z)
                continue;
            if (rmax)
            {
                int dx = pc.x - at.x;
                int dz = pc.z - at.z;
                int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
                if (rsq >= rmax)
                    continue;
            }
            else if (pc.x < x1 || pc.x > x2 || pc.z < z1 || pc.z > z2)
            {
                continue;
            }

            cent[icnt++] = pc;
            if (imax && icnt >= *imax)
                return COND_OK;
            if (imax == NULL)
                break;
        }
        if (imax)
            *imax = icnt;
        if (icnt > 0)
            return COND_OK;
        return COND_FAILED;


    case F_DESERT:
    case F_HUT:
    case F_JUNGLE:
    case F_IGLOO:
    case F_MONUMENT:
    case F_VILLAGE:
    case F_OUTPOST:
    case F_MANSION:
    case F_RUINS:
    case F_SHIPWRECK:
    case F_TREASURE:
    case F_WELL:
    case F_PORTAL:
    case F_PORTALN:
    case F_ANCIENT_CITY:
    case F_TRAILS:
    case F_CHAMBERS:
    case F_CAMP:

    case F_FORTRESS:
    case F_BASTION:

    case F_ENDCITY:
    case F_ENDCITYSHIP:
    case F_GATEWAY:

        if (sconf.regionSize == 32)
        {
            rx1 = x1 >> 9;
            rz1 = z1 >> 9;
            rx2 = x2 >> 9;
            rz2 = z2 >> 9;
        }
        else if (sconf.regionSize == 1)
        {
            rx1 = x1 >> 4;
            rz1 = z1 >> 4;
            rx2 = x2 >> 4;
            rz2 = z2 >> 4;
        }
        else
        {
            rx1 = floordiv(x1, sconf.regionSize << 4);
            rz1 = floordiv(z1, sconf.regionSize << 4);
            rx2 = floordiv(x2, sconf.regionSize << 4);
            rz2 = floordiv(z2, sconf.regionSize << 4);
        }

        cent->x = xt = 0;
        cent->z = zt = 0;
        icnt = 0;

        // Note "<="
        for (rz = rz1; rz <= rz2 && !*env->stop; rz++)
        {
            for (rx = rx1; rx <= rx2; rx++)
            {
                if (!getStructurePos(st, env->mc, env->seed, rx+0, rz+0, &pc))
                    continue;
                if (cond->skipref && pc.x == at.x && pc.z == at.z)
                    continue;
                if (rmax)
                {
                    int dx = pc.x - at.x;
                    int dz = pc.z - at.z;
                    int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
                    if (rsq >= rmax)
                        continue;
                }
                else if (pc.x < x1 || pc.x > x2 || pc.z < z1 || pc.z > z2)
                {
                    continue;
                }
                if ((env->searchpass == PASS_FULL_64) ||
                    (env->searchpass == PASS_FULL_48 && !finfo.dep64))
                {
                    if (*env->stop) return COND_FAILED;

                    if (finfo.dim == DIM_OVERWORLD && env->mc >= MC_1_18 &&
                        !structureBiomesMayBe(env, st, pc))
                        continue; // its biome check fails for sure

                    if (st == Village && cond->varflags)
                    {   // we can test for abandoned villages before the
                        // biome checks by trying each suitable biome
                        int vv[] = {
                            plains, desert, savanna, taiga, snowy_tundra,
                            // plains village variant covers meadows
                        };
                        int vn = env->mc <= MC_1_13 ? 1 : sizeof(vv) / sizeof(int);
                        int i;
                        for (i = 0; i < vn; i++)
                            if (isVariantOk(cond, env, st, vv[i], &pc))
                                break;
                        if (i >= vn) // no suitable village variants here
                            continue;
                    }

                    // isViableStructurePos() accepts some structures
                    // anywhere, which needs no generator
                    bool anywhere = !cond->varflags && structureViableAnywhere(st, env->mc, finfo.dim);
                    if (!anywhere)
                        env->init4Dim(finfo.dim);
                    int id = anywhere ? 1 : isViableStructurePos(st, &env->g, pc.x, pc.z, 0);
                    if (!id)
                        continue;
                    if (st == End_City)
                    {
                        env->prepareSurfaceNoise(DIM_END);
                        if (!isViableEndCityTerrain(&env->g, &env->sn, pc.x, pc.z))
                            continue;
                    }
                    if (cond->varflags || cond->type == F_ENDCITY || cond->type == F_ENDCITYSHIP)
                    {
                        if (!isVariantOk(cond, env, st, id, &pc))
                            continue;
                    }
                    if (env->mc >= MC_1_18)
                    {
                        if (activeExtGen().estimateTerrain &&
                            !isViableStructureTerrain(st, &env->g, pc.x, pc.z))
                        {
                            continue;
                        }
                    }
                }

                icnt++;
                if (imax == NULL)
                {
                    xt += pc.x;
                    zt += pc.z;
                }
                else if (*imax)
                {
                    cent[icnt-1] = pc;
                    if (icnt >= *imax)
                        goto L_struct_decide;
                }
                else
                {
                    goto L_struct_decide;
                }
            }
        }
    L_struct_decide:
        if (cond->count <= 0)
        {   // structure exclusion filter
            cent->x = (x1 + x2) >> 1;
            cent->z = (z1 + z2) >> 1;
            if (imax) *imax = 1;
            if (icnt == 0)
                return COND_OK;
            else
            {
                if (env->searchpass == PASS_FULL_64)
                    return COND_FAILED;
                if (env->searchpass == PASS_FULL_48 && !finfo.dep64)
                    return COND_FAILED;
                return COND_MAYBE_POS_VALID;
            }
        }
        else if (icnt >= cond->count)
        {
            if (imax)
            {
                *imax = icnt;
            }
            else
            {
                cent->x = xt / icnt;
                cent->z = zt / icnt;
            }

            if (env->searchpass == PASS_FULL_64)
                return COND_OK;
            if (env->searchpass == PASS_FULL_48 && !finfo.dep64)
                return COND_OK;
            // some non-exhaustive structure clusters do not
            // have known center positions with 48-bit seeds
            if (cond->count != (1+rx2-rx1) * (1+rz2-rz1))
                return COND_MAYBE_POS_INVAL;
            return COND_MAYBE_POS_VALID;
        }
        return COND_FAILED;


    case F_MINESHAFT:

        rx1 = x1 >> 4;
        rz1 = z1 >> 4;
        rx2 = x2 >> 4;
        rz2 = z2 >> 4;

        // getMineshafts() returns the total count, but stores at most nout
        icnt = getMineshafts(env->mc, env->seed, rx1, rz1, rx2, rz2, &p[0], MAX_INSTANCES);
        if (icnt > MAX_INSTANCES)
            icnt = MAX_INSTANCES;

        if (imax && cond->count > 0)
        {   // just check there are at least *inst (== cond->count) instances
            // within the radius, ignoring the origin instance if requested
            int j = 0;
            for (int i = 0; i < icnt && j < *imax; i++)
            {
                if (rmax)
                {
                    int dx = p[i].x - at.x;
                    int dz = p[i].z - at.z;
                    int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
                    if (rsq >= rmax)
                        continue;
                }
                if (cond->skipref && p[i].x == at.x && p[i].z == at.z)
                    continue;
                cent[j++] = p[i];
            }
            *imax = icnt = j;
            if (icnt >= cond->count)
                return COND_OK;
        }
        else
        {   // we need the average position of all instances
            if (icnt < cond->count)
                return COND_FAILED;
            xt = zt = 0;
            int j = 0;
            for (int i = 0; i < icnt; i++)
            {
                if (rmax)
                {   // skip instances outside the radius
                    int dx = p[i].x - at.x;
                    int dz = p[i].z - at.z;
                    int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
                    if (rsq >= rmax)
                        continue;
                }
                if (cond->skipref && p[i].x == at.x && p[i].z == at.z)
                    continue;
                xt += p[i].x;
                zt += p[i].z;
                j++;
            }
            if (cond->count <= 0)
            {
                cent->x = (x1 + x2) >> 1;
                cent->z = (z1 + z2) >> 1;
                if (imax) *imax = 1;
                if (j == 0)
                    return COND_OK;
            }
            else if (j >= cond->count)
            {
                cent->x = xt / j;
                cent->z = zt / j;
                if (imax) *imax = 1;
                return COND_OK;
            }
        }
        return COND_FAILED;


    case F_SPAWN:

        cent->x = cent->z = 0;
        if (env->searchpass != PASS_FULL_64)
            return COND_MAYBE_POS_INVAL;

        if (*env->stop) return COND_FAILED;
        env->init4Dim(DIM_OVERWORLD);
        pc = getSpawn(&env->g);
        if (rmax)
        {
            int dx = pc.x - at.x;
            int dz = pc.z - at.z;
            int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
            if (rsq >= rmax)
                return COND_FAILED;
        }
        else if (pc.x < x1 || pc.x > x2 || pc.z < z1 || pc.z > z2)
        {
            return COND_FAILED;
        }

        if (cond->skipref && pc.x == at.x && pc.z == at.z)
            return COND_FAILED;
        *cent = pc;
        if (imax) *imax = 1;
        return COND_OK;


    case F_FIRST_STRONGHOLD:
        {
            StrongholdIter sh;
            *cent = pc = initFirstStronghold(&sh, env->mc, env->seed);
            if (imax) *imax = 1;
        }
        if (cond->rmax > 0)
        {
            int dx = pc.x - at.x;
            int dz = pc.z - at.z;
            int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
            if (rsq >= rmax) // rmax holds r*r+1, like for the other conditions
                return COND_FAILED;
        }
        else
        {
            if (pc.x < x1 || pc.x > x2 || pc.z < z1 || pc.z > z2)
                return COND_FAILED;
        }
        if (cond->skipref && pc.x == at.x && pc.z == at.z)
            return COND_FAILED;
        return COND_OK;


    case F_STRONGHOLD:

        // the position is rounded to the nearest chunk and then centered on (8,8)
        // for the pre-selection we will subtract this offset
        if (cond->rmax > 0)
        {
            x1 = at.x - cond->rmax - 8;
            z1 = at.z - cond->rmax - 8;
            x2 = at.x + cond->rmax - 8;
            z2 = at.z + cond->rmax - 8;
        }
        else
        {
            x1 = cond->x1 + at.x - 8;
            z1 = cond->z1 + at.z - 8;
            x2 = cond->x2 + at.x - 8;
            z2 = cond->z2 + at.z - 8;
        }
        rx1 = abs(x1); rx2 = abs(x2);
        rz1 = abs(z1); rz2 = abs(z2);
        // lets treat the final (+/-112) blocks as (+/-120) to account for chunk rounding
        if (x1 <= 112+8 && x2 >= -112-8 && z1 <= 112+8 && z2 >= -112-8)
        {
            rmin = 0;
        }
        else
        {
            xt = (rx1 < rx2 ? rx1 : rx2) - 112-8;
            zt = (rz1 < rz2 ? rz1 : rz2) - 112-8;
            rmin = xt*xt + zt*zt;
        }
        xt = (rx1 > rx2 ? rx1 : rx2) + 112+8;
        zt = (rz1 > rz2 ? rz1 : rz2) + 112+8;
        rmax = xt*xt + zt*zt;

        // undo (8,8) offset
        x1 += 8; z1 += 8;
        x2 += 8; z2 += 8;
        cent->x = (x1 + x2) >> 1;
        cent->z = (z1 + z2) >> 1;

        // -MC_1_8 formula:
        // r = 640 + [0,1]*512 (+/-112)
        // MC_1_9+ formula:
        // r = 1408 + 3072*n + 1280*[0,1] (+/-112)

        if (env->mc < MC_1_9)
        {
            if (rmax < 640*640 || rmin > 1152*1152)
                return cond->count == 0 ? COND_OK : COND_FAILED;
            r = 0;
            rmin = 640;
            rmax = 1152;
        }
        else
        {   // check if the area is entirely outside the radii ranges in which strongholds can generate
            if (rmax < 1408*1408)
                return cond->count == 0 ? COND_OK : COND_FAILED;
            rmin = sqrt(rmin);
            rmax = sqrt(rmax);
            r = (rmax - 1408) / 3072;       // maximum relevant ring number
            if (rmax - rmin < 3072-1280)    // area does not span more than one ring
            {
                if (rmin > 1408+1280+3072*r)// area is between rings
                    return cond->count == 0 ? COND_OK : COND_FAILED;
            }
            rmin = 1408;
            rmax = 1408+1280;
        }
        // if we are only looking at the inner ring, we can check if the generation angles are suitable
        if (r == 0 && !isInnerRingOk(env->mc, env->seed, x1-112-8, z1-112-8, x2+112+8, z2+112+8, rmin, rmax))
            return cond->count == 0 ? COND_OK : COND_FAILED;

        // pre-biome-checks complete, the area appears to line up with possible generation positions
        if (env->searchpass != PASS_FULL_64)
        {
            return COND_MAYBE_POS_INVAL;
        }
        else
        {
            if (cond->rmax > 0)
                rmax = (cond->rmax-1) * (int64_t)(cond->rmax-1) + 1;
            else
                rmax = 0;

            StrongholdIter sh;
            initFirstStronghold(&sh, env->mc, env->seed);
            icnt = 0;
            xt = zt = 0;
            // From 1.19.3 on, the biome search of a stronghold has its own
            // random generator and the iterator advances the same without it.
            // A stronghold ends up within 112 blocks of its approximate
            // position (then moved within its chunk to (4,4)), so one whose
            // approximate position is farther than 128 blocks from the area
            // cannot be inside and needs no biome search.
            const bool skipfar = env->mc > MC_1_19_2;
            bool dimready = false;
            while (true)
            {
                bool far = false;
                if (skipfar)
                {
                    const int m = 128;
                    int ax = sh.nextapprox.x, az = sh.nextapprox.z;
                    if (rmax)
                    {   // nearest point of the box around the approximation
                        int64_t dx = 0, dz = 0;
                        if (at.x < ax - m) dx = ax - m - at.x;
                        else if (at.x > ax + m) dx = at.x - (ax + m);
                        if (at.z < az - m) dz = az - m - at.z;
                        else if (at.z > az + m) dz = at.z - (az + m);
                        far = dx*dx + dz*dz >= rmax;
                    }
                    else
                    {
                        far = ax + m < x1 || ax - m > x2 || az + m < z1 || az - m > z2;
                    }
                }
                if (!far && !dimready)
                {
                    env->init4Dim(DIM_OVERWORLD);
                    dimready = true;
                }
                if (nextStronghold(&sh, far ? NULL : &env->g) <= 0)
                    break;
                if (*env->stop)
                    break;
                bool inside;
                if (far)
                {
                    if (sh.ringnum > r)
                        break;
                    continue;
                }
                if (rmax)
                {
                    int dx = sh.pos.x - at.x;
                    int dz = sh.pos.z - at.z;
                    int64_t rsq = dx*(int64_t)dx + dz*(int64_t)dz;
                    inside = (rsq < rmax);
                }
                else
                {
                    inside = (sh.pos.x >= x1 && sh.pos.x <= x2 &&
                              sh.pos.z >= z1 && sh.pos.z <= z2);
                }
                if (cond->skipref && sh.pos.x == at.x && sh.pos.z == at.z)
                    inside = false;
                if (inside)
                {
                    if (cond->count == 0)
                    {   // exclude
                        return COND_FAILED;
                    }
                    else if (imax)
                    {
                        cent[icnt] = sh.pos;
                        icnt++;
                        if (icnt >= *imax)
                            return COND_OK;
                    }
                    else
                    {
                        xt += sh.pos.x;
                        zt += sh.pos.z;
                        icnt++;
                    }
                }
                if (sh.ringnum > r)
                    break;
            }
            if (cond->count == 0)
            {   // exclusion
                if (imax) *imax = 1;
                return COND_OK;
            }
            else if (imax)
            {
                *imax = icnt;
            }
            else if (icnt)
            {
                cent->x = xt / icnt;
                cent->z = zt / icnt;
            }
            if (icnt >= cond->count)
                return COND_OK;
        }
        return COND_FAILED;


    case F_SLIME:

        rx1 = x1 >> 4;
        rz1 = z1 >> 4;
        rx2 = x2 >> 4;
        rz2 = z2 >> 4;

        icnt = 0;
        xt = zt = 0;
        for (int rz = rz1; rz <= rz2; rz++)
        {
            for (int rx = rx1; rx <= rx2; rx++)
            {
                if (isSlimeChunk(env->seed, rx, rz))
                {
                    if (cond->skipref && rx == at.x >> 4 && rz == at.z >> 4)
                        continue;
                    if (cond->count == 0)
                    {
                        return COND_FAILED;
                    }
                    else if (imax)
                    {
                        cent[icnt].x = rx << 4;
                        cent[icnt].z = rz << 4;
                        icnt++;
                        if (icnt >= *imax)
                            return COND_OK;
                    }
                    else
                    {
                        xt += rx;
                        zt += rz;
                        icnt++;
                    }
                }
            }
        }
        if (cond->count == 0)
        {   // exclusion filter
            cent->x = (x1 + x2) >> 1;
            cent->z = (z1 + z2) >> 1;
            if (imax) *imax = 1;
            return COND_OK;
        }
        else if (imax)
        {
            *imax = icnt;
        }
        else if (icnt)
        {
            cent->x = (xt << 4) / icnt + 8;
            cent->z = (zt << 4) / icnt + 8;
        }
        if (icnt >= cond->count)
            return COND_OK;
        return COND_FAILED;


    case F_BIOME_SAMPLE:
    case F_NOISE_SAMPLE:

        if (env->searchpass != PASS_FULL_64)
            return COND_MAYBE_POS_INVAL;
        if (cond->confidence <= 0 || cond->confidence >= 1)
            return COND_FAILED;
        if (cond->converage <= 0 || cond->converage > 1)
            return COND_FAILED;
        if (cond->type == F_NOISE_SAMPLE && (env->mc <= MC_1_17 || cond->para >= NP_MAX))
            return COND_FAILED;

        s = 2;
        rx1 = x1 >> s;
        rz1 = z1 >> s;
        rx2 = x2 >> s;
        rz2 = z2 >> s;
        {
            int w = rx2 - rx1 + 1;
            int h = rz2 - rz1 + 1;
            Range r = {1<<s, rx1, rz1, w, h, s == 0 ? cond->y : cond->y >> 2, 1};
            sample_boime_t sample;
            sample.cond = cond;
            sample.at = at;
            sample.rmaxsq = rmax;
            sample.n = 0;
            sample.xsum = 0;
            sample.zsum = 0;
            sample.imax = imax;
            sample.cent = cent;
            sample.stop = env->stop;
            sample.env = env;

            uint64_t rng;
            setSeed(&rng, env->seed);

            int (*f)(Generator *, int, int, int, int, void *);

            if (cond->type == F_NOISE_SAMPLE)
            {
                env->init4Noise(cond->para, cond->octave);
                f = f_noise_sampler;
            }
            else
            {   // the sampler initializes the noises that it needs
                if (!cond->ncbpara)
                    env->init4Dim(DIM_OVERWORLD);
                f = f_biome_sampler;
            }
            int ok = monteCarloBiomes(&env->g, r, &rng, cond->converage, cond->confidence, f, &sample);
            if (imax && cond->count == 1)
            {   // the sampler stores at most MAX_INSTANCES positions
                *imax = std::min({sample.n, *imax, MAX_INSTANCES});
            }
            else if (sample.n)
            {
                cent->x = sample.xsum / sample.n + 2;
                cent->z = sample.zsum / sample.n + 2;
                if (imax) *imax = 1;
            }
            else
            {
                *cent = at;
                if (imax) *imax = 1;
            }
            return ok == 1 ? COND_OK : COND_FAILED;
        }
        return COND_FAILED;


    case F_BIOME_4_RIVER:
    case F_BIOME_256_OTEMP:

        if (env->mc > MC_1_17)
            return COND_FAILED;

        s = cond->type == F_BIOME_4_RIVER ? 2 : 8;
        rx1 = x1 >> s;
        rz1 = z1 >> s;
        rx2 = x2 >> s;
        rz2 = z2 >> s;
        cent->x = (x1 + x2) >> 1;
        cent->z = (z1 + z2) >> 1;
        if (imax) *imax = 1;
        if (env->searchpass == PASS_FAST_48)
            return COND_MAYBE_POS_VALID;
        if (env->searchpass == PASS_FULL_48)
        {
            if (env->mc < MC_1_13 || cond->type != F_BIOME_256_OTEMP)
                return COND_MAYBE_POS_VALID;
        }
        valid = COND_FAILED;
        if (rx2 >= rx1 && rz2 >= rz1 && !*env->stop)
        {
            int w = rx2-rx1+1;
            int h = rz2-rz1+1;
            //env->init4Dim(0); // seed gets applied by checkForBiomesAtLayer
            Layer *entry;
            if (cond->type == F_BIOME_4_RIVER)
                entry = &env->g.ls.layers[L_RIVER_4];
            else
                entry = &env->g.ls.layers[L_OCEAN_TEMP_256];
            if (checkForBiomesAtLayer(&env->g.ls, entry,
                NULL, env->seed, rx1, rz1, w, h, &cond->bf) > 0)
            {
                valid = COND_OK;
            }
        }
        return valid;


    case F_TEMPS:
        if (env->mc > MC_1_17)
            return COND_FAILED;
        rx1 = x1 >> 10;
        rz1 = z1 >> 10;
        rx2 = x2 >> 10;
        rz2 = z2 >> 10;
        cent->x = (x1 + x2) >> 1;
        cent->z = (z1 + z2) >> 1;
        if (imax) *imax = 1;
        if (env->searchpass != PASS_FULL_64)
            return COND_MAYBE_POS_VALID;
        env->init4Dim(DIM_OVERWORLD);
        if (checkForTemps(&env->g.ls, env->seed, rx1, rz1, rx2-rx1+1, rz2-rz1+1, cond->temps))
            return COND_OK;
        return COND_FAILED;


    case F_BIOME:
    case F_BIOME_NETHER:
    case F_BIOME_END:

        switch (cond->step)
        {
        case 1:   s = 0; break;
        case 4:   s = 2; break;
        case 16:  s = 4; break;
        case 64:  s = 6; break;
        case 256: s = 8; break;
        default: return COND_FAILED;
        }

        rx1 = x1 >> s;
        rz1 = z1 >> s;
        rx2 = x2 >> s;
        rz2 = z2 >> s;
        cent->x = (x1 + x2) >> 1;
        cent->z = (z1 + z2) >> 1;
        if (imax) *imax = 1;
        if (env->searchpass == PASS_FAST_48)
            return COND_MAYBE_POS_VALID;
        // the Nether and End require only the 48-bit seed
        // (except voronoi uses the full 64-bits)
        if (env->searchpass != PASS_FULL_64 && (finfo.dep64 || s == 0))
            return COND_MAYBE_POS_VALID;
        else
        {
            int w = rx2 - rx1 + 1;
            int h = rz2 - rz1 + 1;
            int y = (s == 0 ? cond->y : cond->y >> 2);
            Range r = {1<<s, rx1, rz1, w, h, y, 1};
            if (s == 2 && finfo.dim == DIM_OVERWORLD && env->mc >= MC_1_18 &&
                cond->save >= 0 && cond->save < (int)env->areachecks.size() &&
                !env->areachecks[cond->save].biomes.empty() &&
                !env->areaMayHaveBiomes(cond->save, rx1, rz1, w, h))
            {
                return COND_FAILED;
            }
            valid = checkForBiomes(&env->g, NULL, r, finfo.dim, env->seed,
                &cond->bf, (volatile char*)env->stop) > 0;
        }
        return valid ? COND_OK : COND_FAILED;


    case F_BIOME_CENTER:
    case F_BIOME_CENTER_256:
        if (env->searchpass == PASS_FULL_64)
        {
            s = cond->type == F_BIOME_CENTER ? 2 : 8;
            rx1 = x1 >> s;
            rz1 = z1 >> s;
            rx2 = x2 >> s;
            rz2 = z2 >> s;
            int w = rx2 - rx1 + 1;
            int h = rz2 - rz1 + 1;
            Range r = {1<<s, rx1, rz1, w, h, cond->y >> 2, 1};
            env->init4Dim(DIM_OVERWORLD);

            if (cond->count <= 0)
            {   // exclusion
                icnt = getBiomeCenters(
                    cent, NULL, 1, &env->g, r, cond->biomeId, cond->biomeSize, cond->tol,
                    (volatile char*)env->stop
                );
                if (icnt == 0)
                {
                    cent->x = (x1 + x2) >> 1;
                    cent->z = (z1 + z2) >> 1;
                    if (imax) *imax = 1;
                    return COND_OK;
                }
            }
            else if (imax)
            {   // collect up to *imax instances (all of them when each instance
                // is checked individually), plus one if the origin is skipped
                int nmax = std::min(*imax + (cond->skipref ? 1 : 0), MAX_INSTANCES);
                icnt = getBiomeCenters(
                    &p[0], NULL, nmax, &env->g, r, cond->biomeId, cond->biomeSize, cond->tol,
                    (volatile char*)env->stop
                );
                int j = 0;
                for (int i = 0; i < icnt && j < *imax; i++)
                {
                    if (cond->skipref && p[i].x == at.x && p[i].z == at.z)
                        continue; // remove origin instance
                    cent[j++] = p[i];
                }
                *imax = icnt = j;
                if (icnt >= cond->count)
                    return COND_OK;
            }
            else
            {   // we need the average position of all instances
                icnt = getBiomeCenters(
                    &p[0], NULL, MAX_INSTANCES, &env->g, r, cond->biomeId, cond->biomeSize, cond->tol,
                    (volatile char*)env->stop
                );
                xt = zt = 0;
                int j = 0;
                for (int i = 0; i < icnt; i++)
                {
                    if (cond->skipref && p[i].x == at.x && p[i].z == at.z)
                        continue;
                    xt += p[i].x;
                    zt += p[i].z;
                    j++;
                }
                if (j >= cond->count)
                {
                    cent->x = xt / j + (1 << s) / 2;
                    cent->z = zt / j + (1 << s) / 2;
                    return COND_OK;
                }
            }
            return COND_FAILED;
        }
        return COND_MAYBE_POS_INVAL;

    case F_CLIMATE_MINMAX:
        if (env->mc <= MC_1_17 || cond->para >= NP_MAX)
            return COND_FAILED;
        rx1 = x1 >> 2;
        rz1 = z1 >> 2;
        rx2 = x2 >> 2;
        rz2 = z2 >> 2;
        if (env->searchpass != PASS_FULL_64)
            return COND_MAYBE_POS_INVAL;
        {
            track_minmax_t info = {at, at, +INFINITY, -INFINITY};
            int w = rx2 - rx1 + 1;
            int h = rz2 - rz1 + 1;
            env->init4Noise(cond->para, cond->octave);
            double para[2] = {+INFINITY, -INFINITY};
            double *p_min = (cond->minmax & Condition::E_LOCATE_MIN) ? para+0 : nullptr;
            double *p_max = (cond->minmax & Condition::E_LOCATE_MAX) ? para+1 : nullptr;
            getParaRange(&env->g.bn.climate[cond->para], p_min, p_max,
                    rx1, rz1, w, h, &info, f_track_minmax);
            double vmin = cond->minmax & Condition::E_TEST_LOWER ? cond->vmin : -INFINITY;
            double vmax = cond->minmax & Condition::E_TEST_UPPER ? cond->vmax : +INFINITY;
            double evalmin = p_min ? info.vmin : info.vmax;
            double evalmax = p_max ? info.vmax : info.vmin;
            if (cond->flags & Condition::FLG_INVERT)
            {
                if (evalmin > vmin && evalmax < vmax)
                    return COND_FAILED;
            }
            else
            {
                if (evalmin < vmin || evalmax > vmax)
                    return COND_FAILED;
            }
            *cent = at;
            if (imax) *imax = 1;
            if (cond->minmax & Condition::E_LOCATE_MIN)
            {
                cent->x = info.posmin.x << 2;
                cent->z = info.posmin.z << 2;
            }
            else if (cond->minmax & Condition::E_LOCATE_MAX)
            {
                cent->x = info.posmax.x << 2;
                cent->z = info.posmax.z << 2;
            }
            return COND_OK;
        }

    case F_CLIMATE_NOISE:
        if (env->mc <= MC_1_17)
            return COND_FAILED;
        rx1 = x1 >> 2;
        rz1 = z1 >> 2;
        rx2 = x2 >> 2;
        rz2 = z2 >> 2;
        cent->x = (x1 + x2) >> 1;
        cent->z = (z1 + z2) >> 1;
        if (imax) *imax = 1;
        if (env->searchpass != PASS_FULL_64)
            return COND_MAYBE_POS_VALID;
        else
        {
            int w = rx2 - rx1 + 1;
            int h = rz2 - rz1 + 1;
            //int y = cond->y >> 2;
            int order[] = { // use this order for performance
                NP_TEMPERATURE,
                NP_HUMIDITY,
                NP_WEIRDNESS,
                NP_EROSION,
                NP_CONTINENTALNESS,
            };
            valid = 1;
            for (uint j = 0; j < sizeof(order)/sizeof(int); j++)
            {
                int i = order[j];
                if (cond->limok[i][0] == INT_MIN && cond->limok[i][1] == INT_MAX &&
                    cond->limex[i][0] == INT_MIN && cond->limex[i][1] == INT_MAX)
                {
                    continue;
                }
                double pmin, pmax;
                double bounds[] = {
                    (double)cond->limex[i][0],
                    (double)cond->limex[i][1],
                };
                // only this climate noise is needed (initialized on demand)
                env->init4Climate(1U << i);
                int err;
                if (cond->limex[i][0] == INT_MIN && cond->limex[i][1] == INT_MAX)
                {   // only the required range matters: the search can stop as
                    // soon as the bounds are known to overlap it
                    err = getParaRangeGoal(&env->g.bn.climate[i], &pmin, &pmax,
                        rx1, rz1, w, h, (void*)bounds, f_confine,
                        cond->limok[i][0], cond->limok[i][1]);
                }
                else
                {
                    err = getParaRange(&env->g.bn.climate[i], &pmin, &pmax,
                        rx1, rz1, w, h, (void*)bounds, f_confine);
                }
                if (err)
                {
                    valid = 0;
                    break;
                }
                int lmin, lmax;
                lmin = cond->limok[i][0];
                lmax = cond->limok[i][1];
                if (pmin > lmax || pmax < lmin)
                {   // outside required limits
                    valid = 0;
                    break;
                }
                lmin = cond->limex[i][0];
                lmax = cond->limex[i][1];
                if (pmin < lmin || pmax > lmax)
                {   // ouside exclusion limits
                    valid = 0;
                    break;
                }
            }
        }
        return valid ? COND_OK : COND_FAILED;


    case F_HEIGHT:
        rx1 = x1 >> 2;
        rz1 = z1 >> 2;
        cent->x = x1;
        cent->z = z1;
        if (imax) *imax = 1;
        if (env->searchpass != PASS_FULL_64)
            return COND_MAYBE_POS_VALID;
        env->init4Dim(DIM_OVERWORLD);
        env->prepareSurfaceNoise(DIM_OVERWORLD);
        {
            int ymin = cond->limok[NP_DEPTH][0];
            int ymax = cond->limok[NP_DEPTH][1];
            float y;
            mapApproxHeight(&y, nullptr, &env->g, &env->sn, rx1, rz1, 1, 1);
            if (cond->flags & Condition::FLG_IN_RANGE)
                valid = y >= ymin && y <= ymax;
            else
                valid = y <= ymin || y >= ymax;
        }
        return valid ? COND_OK : COND_FAILED;

    default:
        break;
    }

    return COND_MAYBE_POS_INVAL;
}


static QVector<Pos> scanAllQuadCandidates(const StructureConfig& sconf,
        int radius, uint64_t seed, const uint64_t *lowBits, int lowBitN,
        int rx, int rz, int rw, int rh, const volatile char *abort)
{
    struct ScanArea { int x, z, w, h; };
    QVector<Pos> found;
    if (rw < 0 || rh < 0)
        return found;

    std::vector<ScanArea> pending = {{rx, rz, rw, rh}};
    std::vector<Pos> buffer(1000);
    while (!pending.empty() && !(abort && *abort))
    {
        const ScanArea area = pending.back();
        pending.pop_back();
        const int count = scanForQuadsCancelable(sconf, radius, seed & MASK48,
            lowBits, lowBitN, sconf.salt, area.x, area.z, area.w, area.h,
            buffer.data(), int(buffer.size()), abort);
        if (abort && *abort)
            break;
        if (count == int(buffer.size()))
        {
            // A full buffer is ambiguous: it may be exactly full or truncated.
            // Split into disjoint inclusive ranges and rescan both halves.
            if (area.w >= area.h && area.w > 0)
            {
                const int first = (area.w + 1) / 2;
                pending.push_back({area.x + first, area.z,
                    area.w - first, area.h});
                pending.push_back({area.x, area.z, first - 1, area.h});
                continue;
            }
            if (area.h > 0)
            {
                const int first = (area.h + 1) / 2;
                pending.push_back({area.x, area.z + first,
                    area.w, area.h - first});
                pending.push_back({area.x, area.z, area.w, first - 1});
                continue;
            }

            // A single region normally has at most one candidate. Keep the
            // routine complete even if a future low-bit table changes that.
            if (buffer.size() <= size_t(INT_MAX / 2))
            {
                buffer.resize(buffer.size() * 2);
                pending.push_back(area);
                continue;
            }
        }
        found.reserve(found.size() + count);
        for (int i = 0; i < count; i++)
            found.push_back(buffer[i]);
    }
    return found;
}


void findQuadStructsInRegions(int styp, Generator *g, QVector<QuadInfo> *out,
        int rx, int rz, int rw, int rh, const volatile char *abort)
{
    StructureConfig sconf;
    if (!getStructureConfig_override(styp, g->mc, &sconf))
        return;

    if (styp == Swamp_Hut)
    {
        const QVector<Pos> qlist = scanAllQuadCandidates(sconf, 128, g->seed,
            low20QuadHutBarely, 20, rx, rz, rw, rh, abort);

        for (Pos qr : qlist)
        {
            if (abort && *abort)
                break;
            Pos qs[4];
            getStructurePos(styp, g->mc, g->seed, qr.x+0, qr.z+0, qs+0);
            getStructurePos(styp, g->mc, g->seed, qr.x+0, qr.z+1, qs+1);
            getStructurePos(styp, g->mc, g->seed, qr.x+1, qr.z+0, qs+2);
            getStructurePos(styp, g->mc, g->seed, qr.x+1, qr.z+1, qs+3);
            // Keep the analysis definition identical to the quad-base
            // conditions used by seed finding: these are four sufficiently
            // close structure attempts, independent of biome viability.
            QuadInfo qinfo;
            for (int j = 0; j < 4; j++)
                qinfo.p[j] = qs[j];
            qinfo.c = (moveStructure(g->seed, -qr.x, -qr.z) + sconf.salt) & 0xfffff;
            switch (getQuadHutCst(qinfo.c))
            {
            case CST_IDEAL:   qinfo.flt = F_QH_IDEAL; break;
            case CST_CLASSIC: qinfo.flt = F_QH_CLASSIC; break;
            case CST_NORMAL:  qinfo.flt = F_QH_NORMAL; break;
            default:          qinfo.flt = F_QH_BARELY; break;
            }
            qinfo.typ = styp;
            qinfo.afk = getOptimalAfk(qs, 7,7,9, &qinfo.spcnt);
            qinfo.rad = isQuadBase(sconf, moveStructure(g->seed,-qr.x,-qr.z), 160);
            out->push_back(qinfo);
        }
    }
    else if (styp == Monument)
    {
        const QVector<Pos> qlist = scanAllQuadCandidates(sconf, 160, g->seed,
            g_qm_90, 48, rx, rz, rw, rh, abort);

        for (Pos qr : qlist)
        {
            if (abort && *abort)
                break;
            Pos qs[4];
            getStructurePos(styp, g->mc, g->seed, qr.x+0, qr.z+0, qs+0);
            getStructurePos(styp, g->mc, g->seed, qr.x+0, qr.z+1, qs+1);
            getStructurePos(styp, g->mc, g->seed, qr.x+1, qr.z+0, qs+2);
            getStructurePos(styp, g->mc, g->seed, qr.x+1, qr.z+1, qs+3);
            QuadInfo qinfo;
            for (int j = 0; j < 4; j++)
                qinfo.p[j] = qs[j];
            qinfo.c = (moveStructure(g->seed, -qr.x, -qr.z) + sconf.salt) & MASK48;
            qinfo.flt = qmonumentQual(qinfo.c) >= 58*58*4*95/100
                ? F_QM_95 : F_QM_90;
            qinfo.typ = styp;
            qinfo.afk = getOptimalAfk(qs, 58,0/*23*/,58, &qinfo.spcnt);
            qinfo.afk.x -= 29;
            qinfo.afk.z -= 29;
            qinfo.rad = isQuadBase(sconf, moveStructure(g->seed,-qr.x,-qr.z), 160);
            out->push_back(qinfo);
        }
    }

}

void findQuadStructs(int styp, Generator *g, QVector<QuadInfo> *out)
{
    const int r = 30000000 / 512;
    findQuadStructsInRegions(styp, g, out, -r, -r, 2*r, 2*r);
}


//==============================================================================
// Values of the result columns
//==============================================================================

int Condition::valueChoice() const
{
    int v = (uint8_t) deps[0];
    return v < VALUE_MAX ? v : VALUE_AUTO;
}

void Condition::setValueChoice(int choice)
{
    deps[0] = (int8_t)(choice >= 0 && choice < VALUE_MAX ? choice : VALUE_AUTO);
}

static bool conditionHasInstances(const Condition& c)
{
    const FilterInfo& fi = g_filterinfo.list[c.type];
    if (fi.cat == CAT_STRUCT)
        return true;
    switch (c.type)
    {
    case F_SLIME:
    case F_BIOME_CENTER:
    case F_BIOME_CENTER_256:
    case F_QH_IDEAL:
    case F_QH_CLASSIC:
    case F_QH_NORMAL:
    case F_QH_BARELY:
        return true;
    }
    return false;
}

int conditionValueKinds(const Condition& c)
{
    if (c.type <= F_SELECT || c.type >= FILTER_MAX)
        return 0;
    int k = 0;
    // (an exclusion, count 0, has no instances to count or measure)
    if (conditionHasInstances(c) && c.count >= 1)
        k |= (1 << VALUE_COUNT) | (1 << VALUE_DISTANCE);
    if (c.type == F_SPAWN || c.type == F_FIRST_STRONGHOLD || c.type == F_QM_95 || c.type == F_QM_90)
        k |= 1 << VALUE_DISTANCE;
    if ((c.type == F_BIOME || c.type == F_BIOME_NETHER || c.type == F_BIOME_END ||
         c.type == F_BIOME_SAMPLE) && (c.biomeToFind || c.biomeToFindM))
        k |= 1 << VALUE_COVERAGE;
    return k;
}

int conditionValueKind(const Condition& c)
{
    int choice = c.valueChoice();
    int kinds = conditionValueKinds(c);
    if (choice == VALUE_AUTO)
        return (kinds & (1 << VALUE_COUNT)) && c.count >= 2 ? VALUE_COUNT : VALUE_NONE;
    if (choice == VALUE_NONE || !(kinds & (1 << choice)))
        return VALUE_NONE;
    return choice;
}

std::vector<ValueColumn> conditionValueColumns(const std::vector<Condition>& cv)
{
    std::vector<ValueColumn> cols;
    for (const Condition& c : cv)
    {
        if (c.meta & Condition::DISABLED)
            continue;
        int kind = conditionValueKind(c);
        if (kind != VALUE_NONE)
            cols.push_back(ValueColumn{ c.save, kind });
    }
    return cols;
}

QString valueKindName(int kind)
{
    switch (kind)
    {
    case VALUE_COUNT:       return QApplication::translate("Filter", "count");
    case VALUE_DISTANCE:    return QApplication::translate("Filter", "nearest");
    case VALUE_COVERAGE:    return QApplication::translate("Filter", "cover %");
    }
    return QString();
}

QString valueColumnTitle(const ValueColumn& col)
{
    return QString("[%1] %2").arg(col.id, 2, 10, QChar('0')).arg(valueKindName(col.kind));
}

// The share of the area of a biome condition at @at that is in its included
// biomes, in percent: every cell at the scale of the condition (1:4 for biome
// samples), within the radius where there is one, counted as the Biomes tool
// counts them; areas of more than 1024 cells are sampled on a regular grid of
// at most 1024 of them.
static double areaCoverage(SearchThreadEnv *env, const Condition *c, Pos at)
{
    const FilterInfo& fi = g_filterinfo.list[c->type];
    int scale = c->type == F_BIOME_SAMPLE ? 4 : c->step;
    int s;
    switch (scale)
    {
    case 1:   s = 0; break;
    case 4:   s = 2; break;
    case 16:  s = 4; break;
    case 64:  s = 6; break;
    case 256: s = 8; break;
    default: return NAN;
    }
    int x1, z1, x2, z2;
    int64_t rmaxsq = 0;
    if (c->rmax > 0)
    {
        int64_t r = c->rmax - 1;
        x1 = at.x - r;
        z1 = at.z - r;
        x2 = at.x + r;
        z2 = at.z + r;
        rmaxsq = r * r + 1;
    }
    else
    {
        x1 = c->x1 + at.x;
        z1 = c->z1 + at.z;
        x2 = c->x2 + at.x;
        z2 = c->z2 + at.z;
    }
    int rx1 = x1 >> s, rz1 = z1 >> s, rx2 = x2 >> s, rz2 = z2 >> s;
    int64_t w = (int64_t)rx2 - rx1 + 1, h = (int64_t)rz2 - rz1 + 1;
    if (w <= 0 || h <= 0)
        return NAN;
    // (each sample is a full biome lookup, for every matching seed)
    // (a side narrower than the grid keeps one row of samples, in its middle)
    int stride = 1;
    while (std::max<int64_t>(1, w / stride) * std::max<int64_t>(1, h / stride) > 1024)
        stride *= 2;
    const int64_t i0 = w > stride / 2 ? stride / 2 : (w - 1) / 2;
    const int64_t j0 = h > stride / 2 ? stride / 2 : (h - 1) / 2;
    int y = s == 0 ? c->y : c->y >> 2;
    env->init4Dim(fi.dim);
    const bool exactNoise = fi.dim == DIM_OVERWORLD && env->mc >= MC_1_18 && scale > 4;
    const int q = scale / 4;
    int64_t n = 0, in = 0;
    for (int64_t j = j0; j < h; j += stride)
    {
        for (int64_t i = i0; i < w; i += stride)
        {
            int x = rx1 + (int)i, z = rz1 + (int)j;
            if (rmaxsq)
            {   // as the biome sampler: the cell's corner within the radius
                int64_t dx = (int64_t)x * scale - at.x;
                int64_t dz = (int64_t)z * scale - at.z;
                if (dx*dx + dz*dz >= rmaxsq)
                    continue;
            }
            if (*env->stop)
                return NAN;
            // (from 1:16 on, 1.18+ samples the exact biome at the middle of the
            // cell, as the Biomes tool counts: the generator's path there is a
            // faster approximation)
            int id = exactNoise
                ? sampleBiomeNoise(&env->g.bn, NULL, x*q + q/2, y, z*q + q/2, NULL, 0)
                : getBiomeAt(&env->g, scale, x, y, z);
            bool inc = id >= 0 && (id < 128 ? (c->biomeToFind >> id) & 1
                                            : (c->biomeToFindM >> (id - 128)) & 1);
            n++;
            in += inc;
        }
    }
    return n ? 100.0 * in / n : NAN;
}

bool testTreeValues(Pos at, SearchThreadEnv *env, const std::vector<ValueColumn>& cols,
                    double *out)
{
    for (size_t i = 0; i < cols.size(); i++)
        out[i] = NAN;
    const ConditionTree& tree = env->condtree;
    const int n = (int) tree.condvec.size();
    std::vector<Pos> path(std::max(n, 100));
    std::vector<Pos> trace(std::max(n, 100), Pos{0, 0});
    std::vector<int> orchoice(std::max(n, 100), -1);
    env->traceAt = trace.data();
    env->traceOr = orchoice.data();
    int st = testTreeAt(at, env, PASS_FULL_64, path.data());
    env->traceAt = nullptr;
    env->traceOr = nullptr;
    if (st != COND_OK || *env->stop)
        return false;

    // the conditions on the path that met the tree
    std::vector<int> onpath(n, -1); // -1: not known yet
    std::function<bool(int)> isOn = [&](int id) -> bool {
        if (id <= 0)
            return true;
        if (id >= n)
            return false;
        if (onpath[id] >= 0)
            return onpath[id];
        const Condition& c = tree.condvec[id];
        bool on = false;
        int p = c.relative;
        if (p >= 0 && p < n && isOn(p))
        {
            const Condition& pc = tree.condvec[p];
            if (pc.type == F_LOGIC_NOT)
                on = false;
            else if (pc.type == F_LOGIC_OR)
                on = orchoice[p] == id;
            else
                on = true;
        }
        onpath[id] = on;
        return on;
    };

    std::vector<Pos> inst(MAX_INSTANCES);
    env->searchpass = PASS_FULL_64;
    for (size_t i = 0; i < cols.size(); i++)
    {
        const int id = cols[i].id;
        if (id <= 0 || id >= n || !isOn(id))
            continue;
        const Condition *c = &tree.condvec[id];
        const Pos a = trace[id];
        if (cols[i].kind == VALUE_COVERAGE)
        {
            out[i] = areaCoverage(env, c, a);
            continue;
        }
        int imax = MAX_INSTANCES;
        if (testCondAt(a, env, inst.data(), &imax, c) != COND_OK)
            continue;
        if (cols[i].kind == VALUE_COUNT)
        {
            out[i] = imax;
        }
        else if (cols[i].kind == VALUE_DISTANCE)
        {
            // (a slime chunk is stored by its corner, measured from its middle)
            const int off = c->type == F_SLIME ? 8 : 0;
            int64_t best = -1;
            for (int j = 0; j < std::max(imax, 1); j++)
            {
                int64_t dx = (int64_t)inst[j].x + off - a.x;
                int64_t dz = (int64_t)inst[j].z + off - a.z;
                int64_t d = dx*dx + dz*dz;
                if (best < 0 || d < best)
                    best = d;
            }
            if (best >= 0)
                out[i] = std::round(std::sqrt((double)best));
        }
    }
    return !*env->stop;
}

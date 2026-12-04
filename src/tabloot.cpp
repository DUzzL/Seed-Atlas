#include "tabloot.h"

#include "appactivity.h"
#include "config.h"
#include "lootinventory.h"
#include "lootview.h"
#include "vanilladata.h"
#include "widgets.h"
#include "seedatlas-engine/finders.h"
#include "seedatlas-engine/strongholds.h"
#include "seedatlas-engine/util.h"
#include "seedatlas-engine/biomenoise.h"
#include "datapack/dpworld.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QSplitter>
#include <QProgressBar>
#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QTimer>
#include <QToolButton>
#include <QStyle>
#include <QMenu>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <unordered_map>

using loot::Chest;
using loot::GameData;
using loot::Item;
using loot::StructureLoot;

void fitLabelHeight(QLabel *label);     // tabportals.cpp

//==============================================================================
// Game data
//==============================================================================

std::shared_ptr<const GameData> lootGameData(int mc, const QString& path, QString *error)
{
    static std::mutex mutex;
    static std::map<std::pair<int, QString>, std::pair<QDateTime, std::shared_ptr<const GameData>>> cache;
    const QFileInfo fi(path);
    const QDateTime stamp = fi.lastModified();
    const auto key = std::make_pair(mc, fi.absoluteFilePath());
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = cache.find(key);
        if (it != cache.end() && it->second.first == stamp)
            return it->second.second;
    }
    QString err;
    std::shared_ptr<const GameData> gd = GameData::load(mc, path, &err);
    if (!gd)
    {
        if (error)
            *error = err;
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex);
    cache[key] = std::make_pair(stamp, gd);
    return gd;
}

loot::TerrainFn lootTerrain(const WorldInfo& wi, const QString& path, bool *exact, loot::SolidFn *solid)
{
    if (solid)
        *solid = loot::SolidFn();
    static std::mutex mutex;
    static std::map<std::tuple<int, QString, QString>, std::shared_ptr<const dp::World>> worlds;
    const QString preset = wi.amplified ? QStringLiteral("minecraft:amplified")
        : wi.large ? QStringLiteral("minecraft:large_biomes") : QStringLiteral("minecraft:normal");
    std::shared_ptr<const dp::World> world;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto key = std::make_tuple(wi.mc, QFileInfo(path).absoluteFilePath(), preset);
        auto it = worlds.find(key);
        if (it != worlds.end())
            world = it->second;
        else if (!path.isEmpty())
        {
            dp::Request req;
            req.mc = wi.mc;
            req.vanillaPath = path;
            req.preset = preset;
            dp::Report report;
            world = dp::World::load(req, &report);
            worlds[key] = world;
        }
    }
    const int dim = world ? world->dimension(QStringLiteral("minecraft:overworld")) : -1;
    if (dim >= 0)
    {
        auto sampler = std::make_shared<dp::Sampler>(world, dim, wi.seed);
        if (sampler->valid() && sampler->hasTerrain())
        {
            *exact = true;
            if (solid)
                *solid = [sampler](int x, int y, int z) { return sampler->solidAt(x, y, z); };
            // a structure asks for the same columns again and again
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
    }
    // the engine: the terrain without aquifers, water up to the sea level
    *exact = false;
    auto g = std::make_shared<Generator>();
    setupGenerator(g.get(), wi.mc, wi.genFlags());
    applySeed(g.get(), DIM_OVERWORLD, wi.seed);
    const uint64_t seed = wi.seed;
    return [g, seed](int x, int z) {
        return std::max(63, getTerrainHeightAt(&g->bn, getThreadTerrainNoise(seed), x, z));
    };
}

namespace {

QString lootSeedText(uint64_t seed)
{
    return QString::number(qint64(seed));
}

// A rough worth of an item, to pick what the structure list mentions.
int worth(const GameData& gd, const Item& it)
{
    static const std::map<QString, int> table = {
        {"minecraft:enchanted_golden_apple", 600}, {"minecraft:netherite_ingot", 300},
        {"minecraft:netherite_scrap", 120}, {"minecraft:diamond_horse_armor", 60},
        {"minecraft:diamond", 40}, {"minecraft:emerald", 20}, {"minecraft:golden_apple", 20},
        {"minecraft:golden_horse_armor", 15}, {"minecraft:saddle", 10}, {"minecraft:name_tag", 10},
        {"minecraft:gold_ingot", 4}, {"minecraft:iron_ingot", 2}, {"minecraft:ender_pearl", 3},
    };
    const QString id = gd.itemId(it.item);
    int w = 1;
    auto f = table.find(id);
    if (f != table.end())
        w = f->second;
    else if (id.endsWith("_smithing_template") || id.startsWith("minecraft:music_disc"))
        w = 30;
    w += 12 * int(it.enchants.size()) * int(it.enchants.size());
    if (id.startsWith("minecraft:diamond_") && !it.enchants.empty())
        w += 30;
    return w * std::max(1, it.count);
}

QString notableText(const GameData& gd, const StructureLoot& s)
{
    std::vector<Item> totals = s.totals();
    std::stable_sort(totals.begin(), totals.end(), [&](const Item& a, const Item& b) {
        return worth(gd, a) > worth(gd, b);
    });
    QStringList parts;
    for (size_t i = 0; i < totals.size() && i < 3; i++)
    {
        const Item& it = totals[i];
        if (!it.enchants.empty())
            parts.append(TabLoot::tr("%1 with %n enchantment(s)", "", int(it.enchants.size()))
                .arg(gd.itemName(it.item)));
        else
            parts.append(LootInventory::itemText(gd, it, true));
    }
    return parts.join(", ");
}

// the most valuable item of a structure, -1 if it has none
int bestItemOf(const GameData& gd, const StructureLoot& s)
{
    int best = -1, bestWorth = 0;
    for (const Item& it : s.totals())
    {
        const int w = worth(gd, it);
        if (w > bestWorth)
        {
            bestWorth = w;
            best = it.item;
        }
    }
    return best;
}

QTableWidget *makeTable(QWidget *parent, const QStringList& headers)
{
    QTableWidget *t = new QTableWidget(0, headers.size(), parent);
    t->setHorizontalHeaderLabels(headers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->verticalHeader()->hide();
    t->horizontalHeader()->setStretchLastSection(true);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    t->setWordWrap(false);
    return t;
}

QTableWidgetItem *cell(const QString& text, const QString& tip = QString())
{
    QTableWidgetItem *it = new QTableWidgetItem(text);
    if (!tip.isEmpty())
        it->setToolTip(tip);
    return it;
}

} // namespace

//==============================================================================
// Analysis
//==============================================================================

void AnalysisLoot::run()
{
    BusyActivity busy;
    rows.clear();
    error.clear();
    QString err;
    gd = lootGameData(wi.mc, dataPath, &err);
    if (!gd)
    {
        error = err;
        return;
    }
    bool terrainExact = false;
    loot::TerrainFn terrain;
    loot::SolidFn solid;
    for (const Pin& pin : pinned)
    {
        if (stop)
            return;
        if (!terrain && (pin.kind == loot::STRUCT_VILLAGE || pin.kind == loot::STRUCT_OUTPOST ||
                pin.kind == loot::STRUCT_ABANDONED_CAMP || pin.kind == loot::STRUCT_MINESHAFT))
            terrain = lootTerrain(wi, dataPath, &terrainExact, &solid);
        StructureLoot s;
        loot::structureLoot(*gd, wi.seed, wi.genFlags(), pin.kind, pin.x, pin.z, &s, terrain, terrainExact, nullptr, true,
            pin.kind == loot::STRUCT_MINESHAFT ? solid : loot::SolidFn());
        if (pin.kind == loot::STRUCT_STRONGHOLD)
        {   // its number in the order the game places them
            Generator g;
            setupGenerator(&g, wi.mc, wi.genFlags());
            applySeed(&g, DIM_OVERWORLD, wi.seed);
            StrongholdIter it;
            initFirstStronghold(&it, wi.mc, wi.seed);
            for (int i = 0; i < 128 && !stop; i++)
            {
                const int more = nextStronghold(&it, &g);
                if (it.pos.x == pin.x && it.pos.z == pin.z)
                {
                    s.index = i;
                    break;
                }
                if (more <= 0)
                    break;
            }
        }
        rows.push_back(std::move(s));
    }
    const auto isPinned = [this](int kind, int x, int z) {
        for (const Pin& pin : pinned)
            if (pin.kind == kind && pin.x == x && pin.z == z)
                return true;
        return false;
    };
    for (int kind : kinds)
    {
        if (stop)
            return;
        if (kind == loot::STRUCT_STRONGHOLD)
        {   // in the order the game places them, as long as one can still be in the area
            Generator g;
            setupGenerator(&g, wi.mc, wi.genFlags());
            applySeed(&g, DIM_OVERWORLD, wi.seed);
            StrongholdIter it;
            initFirstStronghold(&it, wi.mc, wi.seed);
            const double reach = area.maxDistance() + 2000;
            for (int i = 0; i < 128 && !stop; i++)
            {
                if (double(it.nextapprox.x) * it.nextapprox.x + double(it.nextapprox.z) * it.nextapprox.z >
                    reach * reach && i > 0)
                    break;
                const int more = nextStronghold(&it, &g);
                if (area.contains(it.pos.x, it.pos.z) && !isPinned(loot::STRUCT_STRONGHOLD, it.pos.x, it.pos.z))
                {
                    StructureLoot s;
                    if (loot::structureLoot(*gd, wi.seed, wi.genFlags(), kind, it.pos.x, it.pos.z, &s))
                    {
                        s.index = i;
                        rows.push_back(std::move(s));
                    }
                }
                if (more <= 0)
                    break;
            }
            continue;
        }
        const int stype = loot::structureTypeOfKind(kind);
        StructureConfig sc;
        if (stype < 0 || !loot::kindSupported(kind) || !getStructureConfig_override(stype, wi.mc, &sc))
            continue;
        if ((kind == loot::STRUCT_VILLAGE || kind == loot::STRUCT_OUTPOST || kind == loot::STRUCT_ABANDONED_CAMP ||
             kind == loot::STRUCT_MINESHAFT) && !terrain)
            terrain = lootTerrain(wi, dataPath, &terrainExact, &solid);
        int bx0, bz0, bx1, bz1;
        area.bounds(&bx0, &bz0, &bx1, &bz1);
        const int reg = sc.regionSize * 16;
        std::vector<StructureLoot> found;
        for (int rx = floordiv(bx0, reg) - 1; rx <= floordiv(bx1, reg) + 1 && !stop; rx++)
        {
            for (int rz = floordiv(bz0, reg) - 1; rz <= floordiv(bz1, reg) + 1 && !stop; rz++)
            {
                Pos p;
                if (!getStructurePos(stype, wi.mc, wi.seed, rx, rz, &p))
                    continue;
                if (!area.contains(p.x, p.z) || isPinned(kind, p.x, p.z))
                    continue;
                StructureLoot s;
                if (!loot::structureLoot(*gd, wi.seed, wi.genFlags(), kind, p.x, p.z, &s, terrain, terrainExact,
                        nullptr, true, kind == loot::STRUCT_MINESHAFT ? solid : loot::SolidFn()))
                    continue;   // it does not generate there
                if (!s.chests.empty())  // an igloo without a basement, an End city without a tower ...
                    found.push_back(std::move(s));
            }
        }
        std::stable_sort(found.begin(), found.end(), [](const StructureLoot& a, const StructureLoot& b) {
            return double(a.x) * a.x + double(a.z) * a.z < double(b.x) * b.x + double(b.z) * b.z;
        });
        for (StructureLoot& s : found)
            rows.push_back(std::move(s));
    }
}

//==============================================================================
// Search
//==============================================================================

LootSearch::~LootSearch()
{
    stop();
}

void LootSearch::start(std::shared_ptr<const GameData> data, const LootSearchSettings& s, uint64_t first, bool resume)
{
    stop();
    const int threads = std::max(1, QThread::idealThreadCount());
    busy.reset(new BusyActivity);
    if (resume && runner && data == gd)
    {
        runner->resume(threads);
        return;
    }
    gd = std::move(data);
    loot::SearchSpec spec;
    spec.mc = s.mc;
    spec.genFlags = s.genFlags;
    spec.kind = s.kind;
    spec.item = s.item;
    spec.minCount = s.minCount;
    spec.wholeStructure = s.wholeStructure;
    spec.radius = s.endRadius;
    spec.strongholdCount = s.strongholdCount;
    // the terrain of a seed for the structures that follow it
    const LootSearchSettings world = s;
    loot::TerrainSource terrain = [world](uint64_t seed, bool *exact, loot::SolidFn *solid) {
        WorldInfo w;
        w.mc = world.mc;
        w.seed = seed;
        w.large = world.large;
        w.amplified = world.amplified;
        return lootTerrain(w, world.dataPath, exact, solid);
    };
    runner.reset();
    finder.reset(new loot::SeedSearch(gd, spec, terrain));
    runner.reset(new loot::SearchRunner(*finder));
    runner->start(loot::searchIndexOf(first), threads, MAX_LOOT_HITS);
}

void LootSearch::stop()
{
    if (runner)
        runner->stop();
    busy.reset();
}

std::vector<LootHit> LootSearch::takeHits(uint64_t *found)
{
    std::vector<LootHit> out;
    *found = 0;
    if (!runner)
        return out;
    for (const loot::SearchHit& h : runner->takeHits(found))
        out.push_back(LootHit{h.seed, h.kind, h.x, h.z, h.value, h.exact});
    return out;
}

//==============================================================================
// The tool
//==============================================================================

TabLoot::TabLoot(MainWindow *parent)
    : QWidget(parent), parent(parent), analysis(this), search(this)
{
    setProperty("railIcon", "chest");
    QVBoxLayout *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    labelNotice = new QLabel(this);
    labelNotice->setWordWrap(true);
    labelNotice->setContentsMargins(0, 0, 0, 6);
    labelNotice->setObjectName("labelNotice");
    labelNotice->hide();
    outer->addWidget(labelNotice);

    // where the loot tables come from
    boxGameData = new QWidget(this);
    QVBoxLayout *gl = new QVBoxLayout(boxGameData);
    gl->setContentsMargins(0, 0, 0, 6);
    labelGameData = new QLabel(boxGameData);
    labelGameData->setWordWrap(true);
    labelGameData->setObjectName("labelDescription");
    gl->addWidget(labelGameData);
    QHBoxLayout *gb = new QHBoxLayout;
    pushChoose = new QPushButton(tr("Choose game file..."), boxGameData);
    pushChoose->setObjectName("pushLootChoose");
    pushDownload = new QPushButton(tr("Download from Mojang..."), boxGameData);
    pushDownload->setObjectName("pushLootDownload");
    gb->addWidget(pushChoose);
    gb->addWidget(pushDownload);
    gb->addStretch(1);
    gl->addLayout(gb);
    boxGameData->hide();
    outer->addWidget(boxGameData);

    pages = new QTabWidget(this);
    pages->setObjectName("lootPages");
    pages->setDocumentMode(true);
    outer->addWidget(pages, 1);

    const auto withInfo = [this](QWidget *w, const QString& info) {
        QWidget *box = new QWidget(this);
        QHBoxLayout *row = new QHBoxLayout(box);
        row->setContentsMargins(0, 0, 0, 0);
        row->addWidget(w, 1);
        row->addWidget(createInfoButton(box, tr("Help: Loot"), info));
        return box;
    };
    const QString exactInfo = tr("The containers are computed from the seed as the game generates the "
        "structures; containers marked \"estimate\" may differ in the game. Exact: End cities, temples, "
        "igloos, buried treasure, ocean shipwrecks, warm ocean ruins, Nether fortresses, "
        "bastions, woodland mansions, pillager outposts, trial chambers, abandoned camps, and ancient cities "
        "except where a sculk patch comes first in the chunk; ruined portals take the variant of the biome "
        "(about 1 in 20 can be another one). Estimates: strongholds (caves cut their walls, about 3 to 4 "
        "in 5 match), beached shipwrecks since 26.1, cold ocean ruins (three layers), villages (decorations "
        "come first; in 26.3 the terrain is only approximated). Mineshafts are only a rough guess. Heights of "
        "structures on the terrain are approximate. Chests show the contents of the first opening; a player "
        "with the Luck effect can get other items. In 26.3 about 1 in 300 strongholds is placed slightly "
        "differently by the game than computed here, so confirm a stronghold in the game.");

    // --- analysis of the shown seed -----------------------------------------
    analysisPage = new QWidget(this);
    QVBoxLayout *al = new QVBoxLayout(analysisPage);
    QLabel *intro = new QLabel(tr("Choose a dimension, an area and the structures, then pick one below to see "
        "its chests. Or right click any structure on the map and choose Show loot."), analysisPage);
    intro->setWordWrap(true);
    intro->setObjectName("labelDescription");
    al->addWidget(withInfo(intro, exactInfo));
    QGridLayout *ag = new QGridLayout;
    ag->setVerticalSpacing(6);
    int arow = 0;
    ag->addWidget(new QLabel(tr("Dimension:"), analysisPage), arow, 0);
    comboDim = new QComboBox(analysisPage);
    comboDim->setObjectName("comboLootDim");
    comboDim->addItem(tr("Overworld"), int(DIM_OVERWORLD));
    comboDim->addItem(tr("Nether"), int(DIM_NETHER));
    comboDim->addItem(tr("End"), int(DIM_END));
    ag->addWidget(comboDim, arow++, 1);
    ag->addWidget(new QLabel(tr("Area:"), analysisPage), arow, 0);
    comboArea = new QComboBox(analysisPage);
    comboArea->setObjectName("comboLootArea");
    comboArea->addItem(tr("Within a radius of 0, 0"));
    comboArea->addItem(tr("A region"));
    ag->addWidget(comboArea, arow++, 1);
    // radius
    rowRadius = new QWidget(analysisPage);
    QHBoxLayout *rr = new QHBoxLayout(rowRadius);
    rr->setContentsMargins(0, 0, 0, 0);
    spinRadius = new QSpinBox(rowRadius);
    spinRadius->setObjectName("spinLootRadius");
    spinRadius->setRange(100, 30000);
    spinRadius->setSingleStep(250);
    spinRadius->setValue(1500);
    spinRadius->setSuffix(tr(" blocks"));
    spinRadius->setToolTip(tr("Structures whose start is at most this far from (0, 0) of the dimension. Every "
        "structure needs its layout computed; large areas take a while."));
    rr->addWidget(spinRadius, 1);
    ag->addWidget(rowRadius, arow++, 1);
    // region
    rowRegion = new QWidget(analysisPage);
    QGridLayout *rg = new QGridLayout(rowRegion);
    rg->setContentsMargins(0, 0, 0, 0);
    rg->setHorizontalSpacing(4);
    auto coord = [&](const char *name, int value) {
        QSpinBox *sb = new QSpinBox(rowRegion);
        sb->setObjectName(name);
        sb->setRange(-30000000, 30000000);
        sb->setSingleStep(100);
        sb->setValue(value);
        return sb;
    };
    spinX0 = coord("spinLootX0", -1000);
    spinZ0 = coord("spinLootZ0", -1000);
    spinX1 = coord("spinLootX1", 1000);
    spinZ1 = coord("spinLootZ1", 1000);
    rg->addWidget(new QLabel(tr("from X"), rowRegion), 0, 0);
    rg->addWidget(spinX0, 0, 1);
    rg->addWidget(new QLabel(tr("Z"), rowRegion), 0, 2);
    rg->addWidget(spinZ0, 0, 3);
    rg->addWidget(new QLabel(tr("to X"), rowRegion), 1, 0);
    rg->addWidget(spinX1, 1, 1);
    rg->addWidget(new QLabel(tr("Z"), rowRegion), 1, 2);
    rg->addWidget(spinZ1, 1, 3);
    QPushButton *pushVisible = new QPushButton(tr("Visible map area"), rowRegion);
    pushVisible->setObjectName("pushLootVisible");
    pushVisible->setToolTip(tr("Takes the area the map shows now."));
    rg->addWidget(pushVisible, 2, 1, 1, 3, Qt::AlignLeft);
    rg->setColumnStretch(1, 1);
    rg->setColumnStretch(3, 1);
    ag->addWidget(rowRegion, arow++, 1);
    // types of the dimension
    ag->addWidget(new QLabel(tr("Structures:"), analysisPage), arow, 0);
    comboKinds = new CheckableComboBox(analysisPage);
    comboKinds->setObjectName("comboLootKinds");
    comboKinds->setPlaceholder(tr("None"));
    // the whole list with "All" and "None" at its end, without scrolling
    comboKinds->setMaxVisibleItems(24);
    comboKinds->setSummary([](const QStringList& names, int all) {
        if (names.size() == all && all > 1)
            return tr("All %1 types").arg(all);
        if (names.isEmpty())
            return tr("None");
        if (names.size() <= 2)
            return names.join(QStringLiteral(", "));
        return tr("%1 of %2 types").arg(names.size()).arg(all);
    });
    connect(comboKinds, &CheckableComboBox::selectionChanged, this, &TabLoot::onKindsChanged);
    connect(comboKinds, &CheckableComboBox::actionTriggered, this, [this](int all) {
        QVector<int> kinds;
        if (all)
            for (int i = 0; i < comboKinds->count(); i++)
            {
                const QVariant kind = comboKinds->itemData(i);   // (none for "All", "None")
                if (kind.isValid() && !lootKindRough(kind.toInt()))
                    kinds.append(kind.toInt());
            }
        comboKinds->setCheckedData(kinds);
        kindsOfDim[currentDim()] = chosenKinds();
    });
    ag->addWidget(comboKinds, arow++, 1);
    ag->setColumnStretch(1, 1);
    al->addLayout(ag);
    connect(comboArea, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { updateAreaRows(); });
    connect(comboDim, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { buildKindsMenu(); });
    connect(pushVisible, &QPushButton::clicked, this, [this]() {
        int x0, z0, x1, z1;
        this->parent->getMapView()->getVisible(&x0, &z0, &x1, &z1);
        spinX0->setValue(x0);
        spinZ0->setValue(z0);
        spinX1->setValue(x1);
        spinZ1->setValue(z1);
    });
    buildKindsMenu();
    updateAreaRows();

    // run: right under the options
    QHBoxLayout *aa = new QHBoxLayout;
    labelAnalysis = new QLabel(analysisPage);
    labelAnalysis->setObjectName("labelStatus");
    labelAnalysis->setWordWrap(true);
    labelAnalysis->setTextInteractionFlags(Qt::TextSelectableByMouse);
    aa->addWidget(labelAnalysis, 1);
    progressAnalysis = new QProgressBar(analysisPage);
    progressAnalysis->setRange(0, 0);
    progressAnalysis->setMaximumWidth(90);
    progressAnalysis->setTextVisible(false);
    progressAnalysis->hide();
    aa->addWidget(progressAnalysis);
    pushStopAnalysis = new QPushButton(tr("Stop"), analysisPage);
    pushStopAnalysis->setObjectName("pushLootStop");
    pushStopAnalysis->hide();
    aa->addWidget(pushStopAnalysis);
    pushAnalyze = new QPushButton(tr("Analyze"), analysisPage);
    pushAnalyze->setObjectName("pushLootAnalyze");
    pushAnalyze->setProperty("primary", true);
    aa->addWidget(pushAnalyze);
    al->addLayout(aa);

    // the structures over the chests of the selected one
    splitLoot = new QSplitter(Qt::Vertical, analysisPage);
    splitLoot->setObjectName("splitLoot");
    splitLoot->setChildrenCollapsible(false);
    QWidget *listBox = new QWidget(splitLoot);
    QVBoxLayout *ll = new QVBoxLayout(listBox);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->setSpacing(2);
    tableStructures = makeTable(listBox, {tr("Structure"), tr("Position"), tr("Chests"), tr("Best loot")});
    tableStructures->setObjectName("tableLootStructures");
    setEmptyHint(tableStructures, tr("No structures listed yet. Press Analyze."));
    tableStructures->setMinimumHeight(110);
    tableStructures->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    tableStructures->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 8);
    tableStructures->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    tableStructures->setContextMenuPolicy(Qt::CustomContextMenu);
    // the numbers fit their contents, the loot takes the rest (elided, in full in the tooltip)
    tableStructures->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tableStructures->setTextElideMode(Qt::ElideRight);
    tableStructures->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    tableStructures->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    tableStructures->horizontalHeader()->setMinimumSectionSize(40);
    ll->addWidget(tableStructures, 1);
    QLabel *legend = new QLabel(QStringLiteral("<span style='color:%1'>≈</span> ").arg(lootEstimateColor(this).name()) +
        tr("estimate: the game may put other items there"), listBox);
    legend->setToolTip(tr("Some structures cannot be computed exactly from the seed (caves, terrain, the order "
        "in which the game generates chunks). Hover the chest count of a row for the reason, or select it."));
    legend->setObjectName("labelDescription");
    ll->addWidget(legend);
    splitLoot->addWidget(listBox);
    structureView = new LootStructureView(splitLoot);
    splitLoot->addWidget(structureView);
    splitLoot->setHandleWidth(9);
    splitLoot->setStyleSheet(QStringLiteral("QSplitter#splitLoot::handle:vertical { image: none; "
        "border-top: 1px solid palette(mid); border-bottom: 1px solid palette(mid); margin: 3px 120px; }"));
    splitLoot->setSizes({230, 520});
    al->addWidget(splitLoot, 1);
    connect(structureView, &LootStructureView::showOnMapRequested, this, [this](int kind, int x, int z) {
        if (analysisValid)
            this->parent->showStructureOnMap(analysedWorld, kind, x, z);
    });
    connect(structureView, &LootStructureView::openWindowRequested, this, [this](int kind, int x, int z) {
        if (analysisValid)
            this->parent->showStructureLoot(analysedWorld, kind, x, z);
    });
    connect(pushStopAnalysis, &QPushButton::clicked, this, [this]() {
        analysisAgain = false;
        analysis.stop = true;
    });
    connect(tableStructures, &QWidget::customContextMenuRequested, this, &TabLoot::onStructureMenu);
    pages->addTab(analysisPage, tr("This seed"));

    // --- seed search ---------------------------------------------------------
    QWidget *searchPage = new QWidget(this);
    QVBoxLayout *sl = new QVBoxLayout(searchPage);
    QGridLayout *sg = new QGridLayout;
    int row = 0;
    sg->addWidget(new QLabel(tr("Structure:"), searchPage), row, 0);
    comboKind = new QComboBox(searchPage);
    comboKind->setObjectName("comboLootKind");
    comboKind->addItem(tr("End cities"), int(loot::STRUCT_END_CITY));
    comboKind->addItem(tr("Strongholds"), int(loot::STRUCT_STRONGHOLD));
    for (int k = 0; k < loot::STRUCT_KIND_COUNT; k++)
        if (k != loot::STRUCT_END_CITY && k != loot::STRUCT_STRONGHOLD && loot::kindSupported(k))
            comboKind->addItem(lootKindText(k), k);
    sg->addWidget(comboKind, row++, 1);
    sg->addWidget(new QLabel(tr("Item:"), searchPage), row, 0);
    comboItem = new QComboBox(searchPage);
    comboItem->setObjectName("comboLootItem");
    sg->addWidget(withInfo(comboItem, tr("The item to look for. \"Most enchantments on one item\" "
        "counts the enchantments of the best enchanted item or book instead.")), row++, 1);
    sg->addWidget(new QLabel(tr("At least:"), searchPage), row, 0);
    QWidget *countRow = new QWidget(searchPage);
    QHBoxLayout *cr = new QHBoxLayout(countRow);
    cr->setContentsMargins(0, 0, 0, 0);
    spinMinCount = new QSpinBox(countRow);
    spinMinCount->setObjectName("spinLootMinCount");
    spinMinCount->setRange(1, 10000);
    spinMinCount->setValue(20);
    comboScope = new QComboBox(countRow);
    comboScope->setObjectName("comboLootScope");
    comboScope->addItem(tr("in one chest"));
    comboScope->addItem(tr("in the whole structure"));
    cr->addWidget(spinMinCount);
    cr->addWidget(comboScope, 1);
    sg->addWidget(countRow, row++, 1);
    sg->addWidget(new QLabel(tr("Where:"), searchPage), row, 0);
    QWidget *whereRow = new QWidget(searchPage);
    QHBoxLayout *wr = new QHBoxLayout(whereRow);
    wr->setContentsMargins(0, 0, 0, 0);
    spinSearchRadius = new QSpinBox(whereRow);
    spinSearchRadius->setObjectName("spinLootSearchRadius");
    spinSearchRadius->setRange(100, 30000);
    spinSearchRadius->setSingleStep(500);
    spinSearchRadius->setValue(1500);
    spinSearchRadius->setPrefix(tr("within "));
    spinSearchRadius->setSuffix(tr(" blocks of 0, 0"));
    spinSearchStrongholds = new QSpinBox(whereRow);
    spinSearchStrongholds->setObjectName("spinLootSearchStrongholds");
    spinSearchStrongholds->setRange(1, 128);
    spinSearchStrongholds->setValue(3);
    spinSearchStrongholds->setPrefix(tr("first "));
    spinSearchStrongholds->setSuffix(tr(" strongholds"));
    wr->addWidget(spinSearchRadius, 1);
    wr->addWidget(spinSearchStrongholds, 1);
    sg->addWidget(withInfo(whereRow, tr("End cities: the cities within this distance of the "
        "center of the End. Strongholds: the first ones in the order the game places them. More "
        "structures per seed find more, but each seed takes longer.")), row++, 1);
    sg->addWidget(new QLabel(tr("Start seed:"), searchPage), row, 0);
    lineStart = new QLineEdit("0", searchPage);
    lineStart->setObjectName("lineLootStart");
    sg->addWidget(lineStart, row++, 1);
    checkRandom = new QCheckBox(tr("Random start"), searchPage);
    checkRandom->setObjectName("checkLootRandom");
    checkRandom->setChecked(true);
    sg->addWidget(withInfo(checkRandom, tr("A new search starts at a random seed. A stopped search "
        "continues where it stopped as long as its settings stay the same. The 65536 seeds that differ only "
        "in their upper 16 bits share the positions and layouts of most structures, so they are searched "
        "one after another: from a start seed S on, S + 2^48, S + 2 * 2^48 and so on, then S + 1. Hits "
        "often come in such groups, with the same positions.")), row++, 0, 1, 2);
    sg->setColumnStretch(1, 1);
    sl->addLayout(sg);
    tableHits = makeTable(searchPage, {tr("Seed"), tr("Structure"), tr("Position"), tr("Found")});
    tableHits->setObjectName("tableLootHits");
    setEmptyHint(tableHits, tr("No matching seeds yet. Start the search."));
    sl->addWidget(tableHits, 1);
    labelSearch = new QLabel(searchPage);
    labelSearch->setObjectName("labelSearchStatus");
    labelSearch->setWordWrap(true);
    labelSearch->setTextInteractionFlags(Qt::TextSelectableByMouse);
    sl->addWidget(labelSearch);
    QHBoxLayout *sa = new QHBoxLayout;
    pushReset = new QPushButton(tr("Reset"), searchPage);
    pushReset->setObjectName("pushLootReset");
    pushReset->setToolTip(tr("Forget where this search stopped and clear its results."));
    pushSearch = new QPushButton(tr("Start"), searchPage);
    pushSearch->setObjectName("pushLootSearch");
    pushSearch->setProperty("primary", true);
    sa->addWidget(pushReset);
    sa->addStretch(1);
    sa->addWidget(pushSearch);
    sl->addLayout(sa);
    pages->addTab(searchPage, tr("Search"));

    searchTimer = new QTimer(this);
    searchTimer->setInterval(300);

    connect(pushAnalyze, &QPushButton::clicked, this, &TabLoot::onAnalyzeClicked);
    connect(&analysis, &QThread::finished, this, &TabLoot::onAnalysisFinished);
    connect(tableStructures, &QTableWidget::itemSelectionChanged, this, &TabLoot::onStructureSelected);
    connect(tableStructures, &QTableWidget::itemActivated, this, &TabLoot::onStructureActivated);
    connect(pushSearch, &QPushButton::clicked, this, &TabLoot::onSearchClicked);
    connect(pushReset, &QPushButton::clicked, this, &TabLoot::onResetClicked);
    connect(searchTimer, &QTimer::timeout, this, &TabLoot::onSearchTimer);
    connect(tableHits, &QTableWidget::itemActivated, this, [this]() {
        // a hit opens in a window; loading its seed on the map is in the menu
        const QList<QTableWidgetItem*> sel = tableHits->selectedItems();
        if (sel.isEmpty())
            return;
        const LootHit h = hits[size_t(sel.first()->row())];
        this->parent->showStructureLoot(searchWorld(h.seed), h.kind, h.x, h.z);
    });
    tableHits->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tableHits, &QWidget::customContextMenuRequested, this, &TabLoot::onHitMenu);
    tableHits->installEventFilter(this);
    tableStructures->installEventFilter(this);
    connect(checkRandom, &QCheckBox::toggled, this, [this]() { updateSearchStatus(); });
    auto itemMode = [this]() {
        const bool enchants = comboItem->currentData().toString().isEmpty();
        comboScope->setVisible(!enchants);
        spinMinCount->setSuffix(enchants ? tr(" enchantments") : QString());
    };
    connect(comboItem, QOverload<int>::of(&QComboBox::currentIndexChanged), this, itemMode);

    connect(pushChoose, &QPushButton::clicked, this, &TabLoot::onChooseGameFile);
    connect(pushDownload, &QPushButton::clicked, this, &TabLoot::onDownloadGameFile);
    connect(comboKind, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &TabLoot::updateItemChoices);
    connect(comboKind, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        const int kind = comboKind->currentData().toInt();
        spinSearchRadius->setVisible(kind != loot::STRUCT_STRONGHOLD);
        spinSearchStrongholds->setVisible(kind == loot::STRUCT_STRONGHOLD);
        spinSearchRadius->setPrefix(tr("within "));
        spinSearchRadius->setSuffix(tr(" blocks of 0, 0"));
    });
    connect(pages, &QTabWidget::currentChanged, this, [this](int) { updateItemChoices(); });
    spinSearchStrongholds->setVisible(false);
    if (parent->vanillaData)
    {
        connect(parent->vanillaData, &VanillaData::changed, this, &TabLoot::refresh);
        connect(parent->vanillaData, &VanillaData::finished, this, [this](int mc, bool ok, const QString& error) {
            // kept: refresh() writes the notice again
            downloadError = ok ? QString() : error;
            downloadErrorMc = mc;
            refresh();
        });
        connect(parent->vanillaData, &VanillaData::progress, this, [this](int, qint64 received, qint64 total) {
            labelGameData->setText(total > 0
                ? tr("Downloading the game file... %1%").arg(int(100 * received / total))
                : tr("Downloading the game file..."));
        });
    }
}

int TabLoot::currentDim() const
{
    return comboDim->currentData().toInt();
}

LootArea TabLoot::currentArea() const
{
    LootArea a;
    a.circle = comboArea->currentIndex() == 0;
    a.radius = spinRadius->value();
    a.x0 = spinX0->value();
    a.z0 = spinZ0->value();
    a.x1 = spinX1->value();
    a.z1 = spinZ1->value();
    return a;
}

std::vector<int> TabLoot::chosenKinds() const
{
    std::vector<int> out;
    for (int k : comboKinds->checkedData())
        out.push_back(k);
    return out;
}

// the kinds of the chosen dimension, checked as last chosen there
void TabLoot::buildKindsMenu()
{
    const int dim = currentDim();
    QSignalBlocker block(comboKinds);
    comboKinds->clear();
    auto chosen = kindsOfDim.find(dim);
    QVector<int> checked;
    for (int k = 0; k < loot::STRUCT_KIND_COUNT; k++)
    {
        if (!loot::kindSupported(k) || lootKindDim(k) != dim)
            continue;
        comboKinds->addItem(lootKindRough(k) ? tr("%1 (rough estimate)").arg(lootKindText(k))
                                             : lootKindText(k), k);
        comboKinds->setItemData(comboKinds->count() - 1, Qt::Unchecked, Qt::CheckStateRole);
        if (chosen != kindsOfDim.end()
            ? std::find(chosen->second.begin(), chosen->second.end(), k) != chosen->second.end()
            : !lootKindRough(k))
            checked.append(k);
    }
    if (comboKinds->count() > 1)
    {
        comboKinds->insertSeparator(comboKinds->count());
        comboKinds->addActionItem(tr("All"), 1);
        comboKinds->addActionItem(tr("None"), 0);
    }
    comboKinds->setCheckedData(checked);
    kindsOfDim[dim] = chosenKinds();
}

// a kind was checked or unchecked in the list: rough kinds only after the
// warning was confirmed
void TabLoot::onKindsChanged()
{
    const int dim = currentDim();
    const std::vector<int> now = chosenKinds();
    const std::vector<int> before = kindsOfDim[dim];
    kindsOfDim[dim] = now;
    std::vector<int> rough;
    for (int k : now)
        if (lootKindRough(k) && std::find(before.begin(), before.end(), k) == before.end())
            rough.push_back(k);
    if (rough.empty())
        return;
    // the warning is a modal dialog: close the list (past its guard against
    // the delayed close of the opening click) and ask once the click is done
    comboKinds->StyledComboBox::hidePopup();
    QTimer::singleShot(0, this, [this, dim, rough]() {
        if (currentDim() != dim)
            return;
        QVector<int> keep = comboKinds->checkedData();
        for (int k : rough)
            if (!lootConfirmRough(this, k))
                keep.removeAll(k);
        comboKinds->setCheckedData(keep);
        kindsOfDim[dim] = chosenKinds();
    });
}

void TabLoot::updateAreaRows()
{
    const bool circle = comboArea->currentIndex() == 0;
    rowRadius->setVisible(circle);
    rowRegion->setVisible(!circle);
}

TabLoot::~TabLoot()
{
    search.stop();
    analysis.stop = true;
    analysis.wait();
}

QString TabLoot::gameDataPath(int mc) const
{
    if (!parent->vanillaData)
        return QString();
    return parent->vanillaData->find(mc).path;
}

bool TabLoot::contextSupported(QString *reason) const
{
    WorldInfo wi;
    parent->getSeed(&wi, false);
    if (wi.datapack())
    {   // the window explains this above the tool (MainWindow::updateDatapackNotice)
        if (reason)
            reason->clear();
        return false;
    }
    if (!GameData::versionSupported(wi.mc))
    {
        if (reason)
            *reason = tr("The loot of structure chests is known for Minecraft %1. "
                "Choose one of these versions to use this tool.").arg(GameData::versionRange());
        return false;
    }
    return true;
}

void TabLoot::updateGameDataNotice()
{
    WorldInfo wi;
    parent->getSeed(&wi, false);
    const bool supported = contextSupported(nullptr);
    const QString path = supported ? gameDataPath(wi.mc) : QString();
    const bool missing = supported && path.isEmpty();
    boxGameData->setVisible(missing || (gd && !gd->hasAssets() && supported));
    pushChoose->setVisible(missing);
    pushDownload->setVisible(missing && VanillaData::canDownload() && VanillaData::dataInGameFiles(wi.mc));
    if (missing)
    {
        if (!parent->vanillaData || !parent->vanillaData->busy())
        {
            QString text = tr("The loot tables are part of the game, not of Seed Atlas. "
                "Choose the game's jar file of Minecraft %1, or download it from Mojang.")
                .arg(VanillaData::gameVersion(wi.mc));
            if (downloadErrorMc == wi.mc && !downloadError.isEmpty())
                text += QStringLiteral("\n\n") + tr("The download failed: %1").arg(downloadError);
            labelGameData->setText(text);
        }
    }
    else if (gd && !gd->hasAssets())
        labelGameData->setText(tr("The game file has no item pictures (only the client jar of the "
            "game has them), so items are shown with letters."));
    pushAnalyze->setEnabled(supported && !missing && !analysis.isRunning());
}

void TabLoot::refresh()
{
    QString reason;
    const bool ok = contextSupported(&reason);
    labelNotice->setText(reason);
    labelNotice->setVisible(!reason.isEmpty());
    analysisPage->setEnabled(ok);
    updateGameDataNotice();
    updateSearchStatus();
    if (!ok)
    {
        analysis.stop = true;
        analysisAgain = false;
        analysisValid = false;
        structures.clear();
        tableStructures->setRowCount(0);
        showStructure(-1);
        labelAnalysis->clear();
        return;
    }
    WorldInfo wi;
    parent->getSeed(&wi, false);
    const bool same = analysisValid && wi.seed == analysedWorld.seed && wi.mc == analysedWorld.mc
        && wi.worldType() == analysedWorld.worldType();
    if (!same && isVisible() && !gameDataPath(wi.mc).isEmpty())
        startAnalysis();
    else if (!same)
    {   // results of another world are not shown for this one
        analysisValid = false;
        structures.clear();
        tableStructures->setRowCount(0);
        showStructure(-1);
        labelAnalysis->clear();
    }
    if (pages->currentIndex() == 1)
        updateItemChoices();
}

void TabLoot::onAnalyzeClicked()
{
    startAnalysis();
}

void TabLoot::startAnalysis()
{
    if (!contextSupported(nullptr))
        return;
    if (analysis.isRunning())
    {
        analysis.stop = true;
        analysisAgain = true;
        return;
    }
    analysisAgain = false;
    parent->getSeed(&analysis.wi, false);
    analysis.dataPath = gameDataPath(analysis.wi.mc);
    if (analysis.dataPath.isEmpty())
    {
        updateGameDataNotice();
        return;
    }
    analysis.dim = currentDim();
    analysis.area = currentArea();
    analysis.kinds = chosenKinds();
    const WorldInfo& w = analysis.wi;
    if (pinnedWorld.seed != w.seed || pinnedWorld.mc != w.mc || pinnedWorld.worldType() != w.worldType())
        pinned.clear();
    analysis.pinned = pinned;
    analysis.stop = false;
    analysisValid = false;
    labelAnalysis->setText(tr("Analyzing..."));
    pushAnalyze->setEnabled(false);
    progressAnalysis->show();
    pushStopAnalysis->show();
    analysis.start();
}

void TabLoot::onAnalysisFinished()
{
    pushAnalyze->setEnabled(true);
    progressAnalysis->hide();
    pushStopAnalysis->hide();
    if (analysis.stop && !analysisAgain)
        labelAnalysis->setText(tr("Stopped."));
    if (analysisAgain || analysis.stop)
    {
        if (analysisAgain)
            startAnalysis();
        return;
    }
    if (!analysis.error.isEmpty())
    {
        labelAnalysis->setText(analysis.error);
        return;
    }
    gd = analysis.gd;
    analysedWorld = analysis.wi;
    analysisValid = true;
    structures = std::move(analysis.rows);
    analysis.rows.clear();
    updateGameDataNotice();

    structureView->setSeedText(lootSeedText(analysedWorld.seed));
    tableStructures->setSortingEnabled(false);
    tableStructures->setRowCount(0);
    int chests = 0;
    for (int i = 0; i < int(structures.size()); i++)
    {
        const StructureLoot& s = structures[size_t(i)];
        chests += int(s.chests.size());
        tableStructures->insertRow(i);
        QString name = lootKindText(s.kind);
        if (s.kind == loot::STRUCT_STRONGHOLD && s.index >= 0)
            name += QStringLiteral(" %1").arg(s.index + 1);
        else if (s.ship)
            name += tr(" + ship");
        QTableWidgetItem *first = cell(name);
        first->setData(Qt::UserRole, i);    // the index into structures (the table sorts)
        first->setData(Qt::UserRole + 1, s.kind);
        tableStructures->setItem(i, 0, first);
        tableStructures->setItem(i, 1, cell(QStringLiteral("%1, %2").arg(s.x).arg(s.z),
            tr("%1 blocks from 0, 0").arg(std::lround(std::sqrt(double(s.x) * s.x + double(s.z) * s.z)))));
        int estimates = 0;
        QString reason;
        for (const Chest& c : s.chests)
        {
            estimates += !c.exact;
            if (!c.exact && reason.isEmpty())
                reason = c.note;
        }
        QTableWidgetItem *count = cell(estimates ? QStringLiteral("≈ %1").arg(s.chests.size())
                                                 : QString::number(s.chests.size()),
            estimates ? tr("%1 of %2 chests are estimates. %3").arg(estimates).arg(s.chests.size()).arg(reason)
                      : tr("Exact: the chests follow from the seed."));
        if (estimates)
            count->setForeground(lootEstimateColor(this));
        tableStructures->setItem(i, 2, count);
        QString best = s.error.isEmpty() ? notableText(*gd, s) : s.error;
        const bool none = best.isEmpty();
        if (none)
            best = s.chests.empty() ? tr("— no chests") : tr("— empty");
        QTableWidgetItem *bestItem = cell(best, none ? QString() : best);
        if (none)
            bestItem->setForeground(palette().color(QPalette::PlaceholderText));
        const int bi = s.error.isEmpty() ? bestItemOf(*gd, s) : -1;
        if (bi >= 0)
        {
            const QImage icon = gd->itemIcon(bi);
            if (!icon.isNull())
                bestItem->setIcon(QIcon(QPixmap::fromImage(icon)));
        }
        tableStructures->setItem(i, 3, bestItem);
    }
    // sortable by a click on a header; first in the order of the analysis
    tableStructures->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    tableStructures->setSortingEnabled(true);
    int select = -1;
    for (int r = 0; r < tableStructures->rowCount(); r++)
    {
        const StructureLoot& s = structures[size_t(structureIndex(r))];
        if (selectAfterAnalysis >= 0 && s.x == selectX && s.z == selectZ && s.kind == selectAfterAnalysis)
            select = r;
    }
    selectAfterAnalysis = -1;
    labelAnalysis->setText(tr("Seed %1 (%2): %3 structures, %4 chests.")
        .arg(lootSeedText(analysedWorld.seed)).arg(worldText(analysedWorld.mc, analysedWorld.worldType()))
        .arg(structures.size()).arg(chests));
    if (!structures.empty())
        tableStructures->selectRow(select >= 0 ? select : 0);
    else
        showStructure(-1);
}

int TabLoot::structureIndex(int row) const
{
    const QTableWidgetItem *it = tableStructures->item(row, 0);
    return it ? it->data(Qt::UserRole).toInt() : -1;
}

void TabLoot::onStructureSelected()
{
    const QList<QTableWidgetItem*> sel = tableStructures->selectedItems();
    showStructure(sel.isEmpty() ? -1 : structureIndex(sel.first()->row()));
}

void TabLoot::onStructureMenu(const QPoint& pos)
{
    const QTableWidgetItem *it = tableStructures->itemAt(pos);
    if (!it || !analysisValid)
        return;
    const int index = structureIndex(it->row());
    if (index < 0 || index >= int(structures.size()))
        return;
    const StructureLoot s = structures[size_t(index)];
    const WorldInfo world = analysedWorld;
    QMenu menu(this);
    menu.addAction(tr("Open loot window"), this, [this, s, world]() {
        parent->showStructureLoot(world, s.kind, s.x, s.z);
    });
    menu.addAction(tr("Show on map"), this, [this, s, world]() {
        parent->showStructureOnMap(world, s.kind, s.x, s.z);
    });
    menu.addSeparator();
    menu.addAction(tr("Copy position"), this, [s]() {
        QGuiApplication::clipboard()->setText(QStringLiteral("%1 %2").arg(s.x).arg(s.z));
    });
    menu.addAction(tr("Copy /tp command"), this, [s]() {
        const QString y = s.y ? QString::number(s.y) : QStringLiteral("~");
        QGuiApplication::clipboard()->setText(QStringLiteral("/tp @p %1 %2 %3").arg(s.x).arg(y).arg(s.z));
    });
    menu.addAction(tr("Copy seed"), this, [world]() {
        QGuiApplication::clipboard()->setText(lootSeedText(world.seed));
    });
    menu.addAction(tr("Copy rows"), QKeySequence::Copy, this, [this]() { copyRows(tableStructures); });
    menu.exec(tableStructures->viewport()->mapToGlobal(pos));
}

void TabLoot::copyRows(QTableWidget *table)
{
    QStringList lines;
    QList<int> rows;
    for (const QTableWidgetItem *it : table->selectedItems())
        if (!rows.contains(it->row()))
            rows.append(it->row());
    std::sort(rows.begin(), rows.end());
    for (int r : rows)
    {
        QStringList cells;
        for (int c = 0; c < table->columnCount(); c++)
            cells.append(table->item(r, c) ? table->item(r, c)->text() : QString());
        lines.append(cells.join('\t'));
    }
    if (!lines.isEmpty())
        QGuiApplication::clipboard()->setText(lines.join('\n') + '\n');
}

bool TabLoot::eventFilter(QObject *o, QEvent *e)
{
    if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->matches(QKeySequence::Copy))
    {
        if (o == tableStructures || o == tableHits)
        {
            copyRows(static_cast<QTableWidget*>(o));
            return true;
        }
    }
    return QWidget::eventFilter(o, e);
}

void TabLoot::showStructure(int row)
{
    if (row < 0 || row >= int(structures.size()) || !gd)
    {
        structureView->setStructure(nullptr, nullptr);
        return;
    }
    const StructureLoot& s = structures[size_t(row)];
    structureView->setStructure(gd, &s);
    if (parent->getDim() == lootKindDim(s.kind))
        parent->getMapView()->setView(s.x + 0.5, s.z + 0.5);
}

void TabLoot::openStructure(const WorldInfo& world, int kind, int x, int z)
{
    // the analysis lists the structures of its dimension
    comboDim->setCurrentIndex(std::max(0, comboDim->findData(lootKindDim(kind))));
    WorldInfo wi;
    parent->getSeed(&wi, false);
    const int dim = lootKindDim(kind);
    if (wi.seed != world.seed || wi.mc != world.mc || wi.worldType() != world.worldType() ||
        parent->getDim() != dim)
    {
        wi.seed = world.seed;
        wi.mc = world.mc;
        wi.large = world.large;
        wi.amplified = world.amplified;
        parent->getMapView()->deleteWorld();
    }
    if (pinnedWorld.seed != wi.seed || pinnedWorld.mc != wi.mc || pinnedWorld.worldType() != wi.worldType())
        pinned.clear();
    pinnedWorld = wi;
    bool have = false;
    for (const AnalysisLoot::Pin& p : pinned)
        have |= p.kind == kind && p.x == x && p.z == z;
    if (!have)
        pinned.insert(pinned.begin(), AnalysisLoot::Pin{kind, x, z});
    selectAfterAnalysis = kind;
    selectX = x;
    selectZ = z;
    parent->getMapView()->setView(x + 0.5, z + 0.5);
    parent->setSeed(wi, dim);
    Shape circle = { Shape::CIRCLE, dim, 24, Pos{x, z}, Pos{x, z} };
    parent->getMapView()->setShapes({circle});
    pages->setCurrentIndex(0);
    startAnalysis();
}

void TabLoot::onStructureActivated()
{
    const QList<QTableWidgetItem*> sel = tableStructures->selectedItems();
    if (sel.isEmpty() || !analysisValid)
        return;
    const int index = structureIndex(sel.first()->row());
    if (index < 0 || index >= int(structures.size()))
        return;
    const StructureLoot& s = structures[size_t(index)];
    parent->showStructureOnMap(analysedWorld, s.kind, s.x, s.z);
}

//------------------------------------------------------------------------------
// search

void TabLoot::updateItemChoices()
{
    WorldInfo wi;
    parent->getSeed(&wi, false);
    if (!contextSupported(nullptr))
        return;
    const QString path = gameDataPath(wi.mc);
    if (path.isEmpty())
        return;
    std::shared_ptr<const GameData> data = (gd && gd->mc() == wi.mc) ? gd : lootGameData(wi.mc, path, nullptr);
    if (!data)
        return;
    const int kind = comboKind->currentData().toInt();
    if (data == itemsOf && comboItem->property("kind").toInt() == kind && comboItem->count() > 0)
        return;
    const QString keep = comboItem->count() ? comboItem->currentData().toString()
                                            : comboItem->property("pending").toString();
    std::vector<int> items;
    const QStringList tables = loot::kindTables(*data, kind);
    for (const QString& t : tables)
        for (int i : data->tableItems(data->tableIndex(t)))
            if (std::find(items.begin(), items.end(), i) == items.end())
                items.push_back(i);
    std::sort(items.begin(), items.end(), [&](int a, int b) {
        return data->itemName(a).localeAwareCompare(data->itemName(b)) < 0;
    });
    comboItem->blockSignals(true);
    comboItem->clear();
    comboItem->addItem(tr("Most enchantments on one item"), QString());
    for (int i : items)
    {
        QImage icon = data->itemIcon(i);
        if (!icon.isNull())
            comboItem->addItem(QIcon(QPixmap::fromImage(icon.scaled(32, 32))), data->itemName(i), data->itemId(i));
        else
            comboItem->addItem(data->itemName(i), data->itemId(i));
    }
    int idx = comboItem->findData(keep);
    if (idx < 0)
        idx = comboItem->findData(kind == loot::STRUCT_STRONGHOLD ? QStringLiteral("minecraft:ender_pearl")
                                                                  : QStringLiteral("minecraft:diamond"));
    comboItem->setCurrentIndex(std::max(0, idx));
    comboItem->setProperty("kind", kind);
    comboItem->blockSignals(false);
    // "most enchantments": a number of enchantments, not of items
    const bool enchants = comboItem->currentData().toString().isEmpty();
    comboScope->setVisible(!enchants);
    spinMinCount->setSuffix(enchants ? tr(" enchantments") : QString());
    itemsOf = data;
}

LootSearchSettings TabLoot::currentSettings() const
{
    WorldInfo wi;
    parent->getSeed(&wi, false);
    LootSearchSettings s;
    s.mc = wi.mc;
    s.genFlags = wi.genFlags();
    s.kind = comboKind->currentData().toInt();
    s.item = itemsOf ? itemsOf->itemIndex(comboItem->currentData().toString()) : -1;
    if (comboItem->currentData().toString().isEmpty())
        s.item = -1;
    s.minCount = spinMinCount->value();
    s.wholeStructure = comboScope->currentIndex() == 1;
    s.large = wi.large;
    s.amplified = wi.amplified;
    s.endRadius = spinSearchRadius->value();
    s.strongholdCount = spinSearchStrongholds->value();
    s.dataPath = gameDataPath(wi.mc);
    return s;
}

static bool sameSearch(const LootSearchSettings& a, const LootSearchSettings& b)
{
    return a.mc == b.mc && a.genFlags == b.genFlags && a.kind == b.kind && a.item == b.item &&
        a.minCount == b.minCount && a.wholeStructure == b.wholeStructure &&
        a.endRadius == b.endRadius && a.strongholdCount == b.strongholdCount;
}

void TabLoot::onSearchClicked()
{
    if (search.running())
    {
        search.stop();
        searchNext = search.next();
        searchTimer->stop();
        onSearchTimer();
        updateSearchStatus();
        return;
    }
    if (!contextSupported(nullptr))
        return;
    if (!lootConfirmRough(this, comboKind->currentData().toInt()))
        return;
    updateItemChoices();
    if (!itemsOf)
    {
        labelSearch->setText(tr("The search needs the game file, see above."));
        return;
    }
    LootSearchSettings s = currentSettings();
    uint64_t first;
    const bool resume = searchValid && sameSearch(s, searchSettings);
    if (resume)
        first = searchNext;
    else
    {
        hits.clear();
        hitCount = 0;
        tableHits->setRowCount(0);
        bool ok = false;
        QString t = lineStart->text().trimmed();
        if (t.startsWith("0x", Qt::CaseInsensitive))
            first = t.mid(2).toULongLong(&ok, 16);
        else
        {   // seeds from 2^63 up are often written unsigned
            first = uint64_t(t.toLongLong(&ok));
            if (!ok)
                first = t.toULongLong(&ok);
        }
        if (checkRandom->isChecked() || !ok)   // the first seed of a family
            first = loot::searchSeedAt(QRandomGenerator::global()->generate64() & ~uint64_t(loot::SEARCH_FAMILY - 1));
    }
    searchSettings = s;
    searchValid = true;
    runStart = first;
    runClock.start();
    search.start(itemsOf, s, first, resume);
    searchTimer->start();
    updateSearchStatus();
}

void TabLoot::onResetClicked()
{
    search.stop();
    searchTimer->stop();
    searchValid = false;
    hits.clear();
    hitCount = 0;
    tableHits->setRowCount(0);
    updateSearchStatus();
}


void TabLoot::showHits()
{
    tableHits->setRowCount(0);
    tableHits->setRowCount(int(hits.size()));
    for (int r = 0; r < int(hits.size()); r++)
    {
        const LootHit& h = hits[size_t(r)];
        tableHits->setItem(r, 0, cell(lootSeedText(h.seed)));
        tableHits->setItem(r, 1, cell(lootKindText(h.kind)));
        tableHits->setItem(r, 2, cell(QStringLiteral("%1, %2").arg(h.x).arg(h.z)));
        QString found = searchSettings.item < 0
            ? tr("%n enchantment(s)", "", h.value)
            : QStringLiteral("%1 %2").arg(h.value).arg(itemsOf ? itemsOf->itemName(searchSettings.item) : QString());
        if (!h.exact)
            found += QStringLiteral(" (") + tr("estimate") + QStringLiteral(")");
        tableHits->setItem(r, 3, cell(found, h.exact ? QString()
            : tr("Stronghold chests are estimates: caves can change their loot.")));
    }
}

void TabLoot::onSearchTimer()
{
    uint64_t found = 0;
    std::vector<LootHit> got = search.takeHits(&found);
    hitCount += found;
    if (!got.empty())
    {
        hits.insert(hits.end(), got.begin(), got.end());
        std::stable_sort(hits.begin(), hits.end(), [](const LootHit& a, const LootHit& b) {
            return a.value > b.value;
        });
        if (hits.size() > MAX_LOOT_HITS)
            hits.resize(MAX_LOOT_HITS);
        showHits();
    }
    if (search.running())
        searchNext = search.next();
    updateSearchStatus();
}

void TabLoot::updateSearchStatus()
{
    const bool running = search.running();
    pushSearch->setText(running ? tr("Stop") : (searchValid ? tr("Continue") : tr("Start")));
    pushReset->setEnabled(!running && searchValid);
    const bool ok = contextSupported(nullptr);
    pushSearch->setEnabled(ok || running);
    for (QWidget *w : std::initializer_list<QWidget*>{comboKind, comboItem, spinMinCount, comboScope,
         spinSearchRadius, spinSearchStrongholds, lineStart, checkRandom})
        w->setEnabled(!running && ok);
    lineStart->setEnabled(!running && ok && !checkRandom->isChecked());
    if (!searchValid)
    {
        labelSearch->setText(tr("Searches seeds for structures whose chests hold at least the "
            "given number of an item."));
        return;
    }
    const uint64_t checked = search.checked();
    QString text = hitCount > hits.size()
        ? tr("%1 hits, the best %2 listed.").arg(QLocale().toString(qulonglong(hitCount))).arg(hits.size())
        : hitCount == 1 ? tr("1 hit.") : tr("%1 hits.").arg(QLocale().toString(qulonglong(hitCount)));
    if (running)
    {
        const double s = runClock.nsecsElapsed() / 1e9;
        const double rate = s > 0 ? checked / s : 0;
        text += QStringLiteral(" ") + tr("%1 seeds checked, %2 per second.")
            .arg(QLocale().toString(qulonglong(checked))).arg(QLocale().toString(rate, 'f', 0));
    }
    else
    {   // the seed shortened, in full in the tooltip
        const QString seed = lootSeedText(searchNext);
        const QString shortSeed = seed.size() > 12 ? seed.left(5) + QStringLiteral("…") + seed.right(4) : seed;
        text += QStringLiteral(" ") + tr("Paused, continues at seed %1.").arg(shortSeed);
        labelSearch->setToolTip(tr("Continues at seed %1").arg(seed));
    }
    labelSearch->setText(text);
}

WorldInfo TabLoot::searchWorld(uint64_t seed) const
{
    WorldInfo wi;
    parent->getSeed(&wi, false);
    wi.seed = seed;
    wi.mc = searchSettings.mc;
    wi.large = searchSettings.large;
    wi.amplified = searchSettings.amplified;
    return wi;
}

void TabLoot::onHitMenu(const QPoint& pos)
{
    const QTableWidgetItem *it = tableHits->itemAt(pos);
    if (!it || it->row() >= int(hits.size()))
        return;
    tableHits->selectRow(it->row());
    const LootHit h = hits[size_t(it->row())];
    QMenu menu(this);
    menu.addAction(tr("Open loot window"), this, [this, h]() {
        parent->showStructureLoot(searchWorld(h.seed), h.kind, h.x, h.z);
    });
    menu.addAction(tr("Load seed on the map"), this, &TabLoot::onHitActivated);
    menu.addSeparator();
    menu.addAction(tr("Copy seed"), this, [h]() { QGuiApplication::clipboard()->setText(lootSeedText(h.seed)); });
    menu.addAction(tr("Copy position"), this, [h]() {
        QGuiApplication::clipboard()->setText(QStringLiteral("%1 %2").arg(h.x).arg(h.z));
    });
    menu.addAction(tr("Copy rows"), QKeySequence::Copy, this, [this]() { copyRows(tableHits); });
    menu.exec(tableHits->viewport()->mapToGlobal(pos));
}

void TabLoot::onHitActivated()
{   // "Load seed on the map": the hit first in the analysis of its world
    const QList<QTableWidgetItem*> sel = tableHits->selectedItems();
    if (sel.isEmpty())
        return;
    const LootHit h = hits[size_t(sel.first()->row())];
    openStructure(searchWorld(h.seed), h.kind, h.x, h.z);
}

//------------------------------------------------------------------------------
// game files

void TabLoot::onChooseGameFile()
{
    WorldInfo wi;
    parent->getSeed(&wi, false);
    const QString file = QFileDialog::getOpenFileName(this, tr("Game file of Minecraft %1")
        .arg(VanillaData::gameVersion(wi.mc)), QDir::homePath(), tr("Game files (*.jar *.zip)"));
    if (file.isEmpty() || !parent->vanillaData)
        return;
    QString error;
    if (!parent->vanillaData->choose(wi.mc, file, &error))
        QMessageBox::warning(this, tr("Game file"), error);
    refresh();
}

void TabLoot::onDownloadGameFile()
{
    WorldInfo wi;
    parent->getSeed(&wi, false);
    VanillaData *vanilla = parent->vanillaData;
    if (!vanilla || vanilla->busy())
        return;
    const QString version = VanillaData::gameVersion(wi.mc);
    QMessageBox box(QMessageBox::Question, tr("Download game data"),
        tr("The loot tables of Minecraft %1 are part of the game and not of Seed Atlas.").arg(version),
        QMessageBox::NoButton, this);
    box.setObjectName("vanillaConsent");
    box.setInformativeText(tr("Download the game file of Minecraft %1 from Mojang now?\n\n"
        "From: Mojang's servers (piston-meta.mojang.com for the version list, "
        "piston-data.mojang.com for the file)\n"
        "Size: 22 to 43 MB depending on the version (newer ones are larger), shown "
            "exactly once the download starts\n"
        "Saved in: %2\n\n"
        "Nothing is sent to Mojang before you agree. The file is only read on this computer.")
        .arg(version, QDir::toNativeSeparators(VanillaData::cacheDir())));
    QPushButton *yes = box.addButton(tr("Download"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(yes);
    box.exec();
    if (box.clickedButton() != yes)
        return;
    downloadError.clear();
    labelGameData->setText(tr("Downloading the game file..."));
    vanilla->fetchInfo(wi.mc);
}

//------------------------------------------------------------------------------
// settings

void TabLoot::save(QSettings& settings)
{
    settings.setValue("loot/splitter", splitLoot->saveState());
    settings.setValue("loot/dim", currentDim());
    settings.setValue("loot/areaRegion", comboArea->currentIndex() == 1);
    settings.setValue("loot/radius", spinRadius->value());
    settings.setValue("loot/region", QStringLiteral("%1,%2,%3,%4").arg(spinX0->value()).arg(spinZ0->value())
        .arg(spinX1->value()).arg(spinZ1->value()));
    kindsOfDim[currentDim()] = chosenKinds();
    for (const auto& dk : kindsOfDim)
    {
        QStringList kinds;
        for (int k : dk.second)
            kinds.append(QString::number(k));
        settings.setValue(QStringLiteral("loot/kinds%1").arg(dk.first + 1), kinds.join(','));
    }
    settings.setValue("loot/searchKind", comboKind->currentData().toInt());
    settings.setValue("loot/searchItem", comboItem->count() ? comboItem->currentData().toString()
                                                            : comboItem->property("pending").toString());
    settings.setValue("loot/minCount", spinMinCount->value());
    settings.setValue("loot/wholeStructure", comboScope->currentIndex() == 1);
    settings.setValue("loot/searchRadius", spinSearchRadius->value());
    settings.setValue("loot/searchStrongholds", spinSearchStrongholds->value());
    settings.setValue("loot/random", checkRandom->isChecked());
    settings.setValue("loot/start", lineStart->text());
}

void TabLoot::load(QSettings& settings)
{
    loaded = true;
    if (settings.contains("loot/splitter"))
        splitLoot->restoreState(settings.value("loot/splitter").toByteArray());
    for (int dim : {DIM_OVERWORLD, DIM_NETHER, DIM_END})
    {
        const QString key = QStringLiteral("loot/kinds%1").arg(dim + 1);
        if (!settings.contains(key))
            continue;
        std::vector<int> kinds;
        for (const QString& k : settings.value(key).toString().split(',', Qt::SkipEmptyParts))
            kinds.push_back(k.toInt());
        kindsOfDim[dim] = kinds;
    }
    comboDim->setCurrentIndex(std::max(0, comboDim->findData(settings.value("loot/dim", int(DIM_OVERWORLD)).toInt())));
    buildKindsMenu();
    comboArea->setCurrentIndex(settings.value("loot/areaRegion", false).toBool() ? 1 : 0);
    spinRadius->setValue(settings.value("loot/radius", 1500).toInt());
    const QStringList region = settings.value("loot/region").toString().split(',');
    if (region.size() == 4)
    {
        spinX0->setValue(region[0].toInt());
        spinZ0->setValue(region[1].toInt());
        spinX1->setValue(region[2].toInt());
        spinZ1->setValue(region[3].toInt());
    }
    updateAreaRows();
    int kind = comboKind->findData(settings.value("loot/searchKind", int(loot::STRUCT_END_CITY)).toInt());
    comboKind->setCurrentIndex(std::max(0, kind));
    comboItem->setProperty("pending", settings.value("loot/searchItem", "minecraft:diamond").toString());
    spinMinCount->setValue(settings.value("loot/minCount", 20).toInt());
    comboScope->setCurrentIndex(settings.value("loot/wholeStructure", false).toBool() ? 1 : 0);
    spinSearchRadius->setValue(settings.value("loot/searchRadius", 1500).toInt());
    spinSearchStrongholds->setValue(settings.value("loot/searchStrongholds", 3).toInt());
    checkRandom->setChecked(settings.value("loot/random", true).toBool());
    lineStart->setText(settings.value("loot/start", "0").toString());
    // the world may have changed while another tool was in front (version notice, results)
    refresh();
}

void TabLoot::stopWork()
{
    analysis.stop = true;
    analysisAgain = false;
    if (search.running())
    {
        search.stop();
        searchNext = search.next();
        searchTimer->stop();
        onSearchTimer();
    }
    updateSearchStatus();
}

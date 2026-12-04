#ifndef TABLOOT_H
#define TABLOOT_H

// The "Loot" tool: what the chests of End cities and strongholds contain
// (analysis of the shown seed, drawn like a Minecraft inventory) and a seed
// search for chests with much of an item. Minecraft 1.21 and newer; the loot
// tables come from the game files (VanillaData), see src/loot.

#include "appactivity.h"
#include "mainwindow.h"
#include "loot/loot.h"
#include "loot/lootsearch.h"

#include <QElapsedTimer>
#include <QThread>

#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class LootInventory;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QTabWidget;
class QTableWidget;
class QVBoxLayout;

// The game data of a version, loaded once and shared (thread safe).
std::shared_ptr<const loot::GameData> lootGameData(int mc, const QString& path, QString *error);
// The world surface heights for structures that follow the terrain: exact
// from the vanilla data of the game file where the datapack generator has
// the terrain of the version (*exact), else the engine's approximation.
// The function belongs to one thread.
// @solid (nullable) receives the terrain fill where the exact terrain is known.
loot::TerrainFn lootTerrain(const WorldInfo& wi, const QString& path, bool *exact, loot::SolidFn *solid = nullptr);

// Where the analysis looks: a radius around (0, 0) or a region (blocks,
// both corners included) of one dimension.
struct LootArea
{
    bool circle = true;
    int radius = 1000;
    int x0 = -500, z0 = -500, x1 = 500, z1 = 500;
    bool contains(int x, int z) const
    {
        if (circle)
            return double(x) * x + double(z) * z <= double(radius) * radius;
        return x >= std::min(x0, x1) && x <= std::max(x0, x1) && z >= std::min(z0, z1) && z <= std::max(z0, z1);
    }
    void bounds(int *bx0, int *bz0, int *bx1, int *bz1) const
    {
        if (circle)
        {
            *bx0 = *bz0 = -radius;
            *bx1 = *bz1 = radius;
            return;
        }
        *bx0 = std::min(x0, x1);
        *bz0 = std::min(z0, z1);
        *bx1 = std::max(x0, x1);
        *bz1 = std::max(z0, z1);
    }
    // the farthest point from (0, 0)
    double maxDistance() const
    {
        int a, b, c, d;
        bounds(&a, &b, &c, &d);
        const double mx = std::max(std::abs(double(a)), std::abs(double(c)));
        const double mz = std::max(std::abs(double(b)), std::abs(double(d)));
        return std::sqrt(mx * mx + mz * mz);
    }
};

// The loot of the structures of the chosen kinds in an area of one seed.
class AnalysisLoot : public QThread
{
    Q_OBJECT
public:
    explicit AnalysisLoot(QObject *parent = nullptr) : QThread(parent), stop(false) {}
    void run() override;

    WorldInfo wi;
    QString dataPath;
    int dim = 0;                // DIM_OVERWORLD, DIM_NETHER, DIM_END
    LootArea area;
    std::vector<int> kinds;     // loot::StructureKind, of that dimension
    // structures picked elsewhere ("Show loot", "Open in Loot tab"), listed first
    struct Pin { int kind, x, z; };
    std::vector<Pin> pinned;
    std::atomic_bool stop;

    // results
    std::shared_ptr<const loot::GameData> gd;
    std::vector<loot::StructureLoot> rows;
    QString error;
};

// What the search looks for.
struct LootSearchSettings
{
    int mc = 0;
    bool large = false, amplified = false;  // world type (stronghold positions)
    uint32_t genFlags = 0;
    int kind = loot::STRUCT_END_CITY;
    int item = -1;              // GameData item; -1: most enchantments on one item
    int minCount = 1;
    bool wholeStructure = false;    // count over all chests of a structure
    int endRadius = 1000;       // End cities and the other kinds: distance of (0, 0)
    int strongholdCount = 3;
    QString dataPath;           // the game file (terrain heights of villages)
};

struct LootHit
{
    uint64_t seed = 0;
    int kind = 0;
    int x = 0, z = 0;
    int value = 0;
    bool exact = true;
};

// the list keeps the best hits only
static const size_t MAX_LOOT_HITS = 500;

// The seed search, on all cores (loot::SearchRunner: by families of seeds
// that share their lower 48 bits where the kind allows).
class LootSearch : public QObject
{
    Q_OBJECT
public:
    explicit LootSearch(QObject *parent = nullptr) : QObject(parent) {}
    ~LootSearch();

    // Starts at seed @first (in the order of loot::searchSeedAt()), or with
    // @resume goes on where the last search with these settings stopped.
    void start(std::shared_ptr<const loot::GameData> gd, const LootSearchSettings& s, uint64_t first, bool resume);
    void stop();
    bool running() const { return runner && runner->running(); }
    // the first seed not searched yet
    uint64_t next() const { return runner ? loot::searchSeedAt(runner->resumeIndex()) : 0; }
    uint64_t checked() const { return runner ? runner->checked() : 0; }
    // the hits since the last call (the best ones of them); @found: how many there were
    std::vector<LootHit> takeHits(uint64_t *found);

private:
    std::shared_ptr<const loot::GameData> gd;
    std::unique_ptr<loot::SeedSearch> finder;
    std::unique_ptr<loot::SearchRunner> runner;     // uses finder
    std::unique_ptr<BusyActivity> busy;
};

class TabLoot : public QWidget, public ISaveTab
{
    Q_OBJECT
public:
    explicit TabLoot(MainWindow *parent = nullptr);
    ~TabLoot();

    void save(QSettings& settings) override;
    void load(QSettings& settings) override;
    void refresh() override;
    void stopWork() override;

    // Lists the structure first in the analysis of the world @wi (shown on
    // the map, switching to it if needed) and selects it.
    void openStructure(const WorldInfo& wi, int kind, int x, int z);

private slots:
    void onAnalyzeClicked();
    void onAnalysisFinished();
    void onStructureSelected();
    void onStructureActivated();
    void onStructureMenu(const QPoint& pos);
    void onHitMenu(const QPoint& pos);
    void onSearchClicked();
    void onResetClicked();
    void onSearchTimer();
    void onHitActivated();
    void onChooseGameFile();
    void onDownloadGameFile();
    void updateItemChoices();

private:
    bool contextSupported(QString *reason) const;
    int structureIndex(int row) const;
    WorldInfo searchWorld(uint64_t seed) const;     // the world of the search with another seed
    void copyRows(QTableWidget *table);
    bool eventFilter(QObject *o, QEvent *e) override;
    QString gameDataPath(int mc) const;
    void startAnalysis();
    void showStructure(int row);
    void updateGameDataNotice();
    void updateSearchStatus();
    void showHits();
    LootSearchSettings currentSettings() const;

    MainWindow *parent;
    bool loaded = false;

    QLabel *labelNotice;
    QWidget *boxGameData;
    QLabel *labelGameData;
    QString downloadError;      // why the last download of downloadErrorMc failed
    int downloadErrorMc = -1;
    QPushButton *pushChoose, *pushDownload;
    QTabWidget *pages;

    // analysis
    AnalysisLoot analysis;
    bool analysisAgain = false;
    WorldInfo analysedWorld;
    bool analysisValid = false;
    std::shared_ptr<const loot::GameData> gd;
    std::vector<loot::StructureLoot> structures;
    QWidget *analysisPage;
    QComboBox *comboDim, *comboArea;
    QSpinBox *spinRadius, *spinX0, *spinZ0, *spinX1, *spinZ1;
    QWidget *rowRadius, *rowRegion;
    class CheckableComboBox *comboKinds;
    std::map<int, std::vector<int>> kindsOfDim;     // the chosen kinds per dimension
    int currentDim() const;
    LootArea currentArea() const;
    std::vector<int> chosenKinds() const;
    void buildKindsMenu();
    void onKindsChanged();
    void updateAreaRows();
    QTableWidget *tableStructures;
    class LootStructureView *structureView;
    std::vector<AnalysisLoot::Pin> pinned;  // of pinnedWorld
    WorldInfo pinnedWorld;
    QLabel *labelAnalysis;
    QPushButton *pushAnalyze, *pushStopAnalysis;
    class QProgressBar *progressAnalysis;
    class QSplitter *splitLoot;
    int selectAfterAnalysis = -1;   // structure to select once the analysis is done (x, z)
    int selectX = 0, selectZ = 0;

    // search
    LootSearch search;
    LootSearchSettings searchSettings;
    bool searchValid = false;
    uint64_t searchNext = 0;
    std::vector<LootHit> hits;      // the best ones, by value
    uint64_t hitCount = 0;          // all hits of the search
    QElapsedTimer runClock;
    uint64_t runStart = 0;
    QTimer *searchTimer;
    QComboBox *comboKind, *comboItem, *comboScope;
    QSpinBox *spinMinCount, *spinSearchRadius, *spinSearchStrongholds;
    QCheckBox *checkRandom;
    QLineEdit *lineStart;
    QTableWidget *tableHits;
    QLabel *labelSearch;
    QPushButton *pushSearch, *pushReset;
    std::shared_ptr<const loot::GameData> itemsOf;  // the data the item list was built from
};

#endif // TABLOOT_H

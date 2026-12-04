#include "config.h"
#include "appearance.h"
#include "gpufilter.h"

#include "seedtables.h"
#include "util.h"

#include <QThread>
#include <QCoreApplication>
#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QMutex>
#include <QRegularExpression>
#include <QStandardPaths>

#include <atomic>
#include <cmath>
#include <memory>

/// globals

unsigned char g_biomeColors[256][3];
unsigned char g_tempsColors[256][3];

ExtGenConfig g_extgen;

qreal g_fontscale = 1;
qreal g_iconscale = 1;

static std::atomic_int g_cpuUsagePercent{80};

int threadCountForCpuUsage(int percent)
{
    const int logicalProcessors = std::max(1, QThread::idealThreadCount());
    percent = qBound(1, percent, 100);
    return std::max(1, logicalProcessors * percent / 100);
}

int configuredThreadCount()
{
    return threadCountForCpuUsage(g_cpuUsagePercent.load(std::memory_order_relaxed));
}

void setConfiguredCpuUsagePercent(int percent)
{
    g_cpuUsagePercent.store(qBound(1, percent, 100), std::memory_order_relaxed);
}


QString appConfigDir()
{
    QString path;
    const QByteArray testDir = qgetenv("SEED_ATLAS_TEST_SETTINGS_DIR");
    const QByteArray testId = qgetenv("SEED_ATLAS_TEST_SETTINGS_ID");
    if (!testDir.isEmpty())
    {
        path = QDir::fromNativeSeparators(QString::fromLocal8Bit(testDir));
    }
    else
    {
        path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        if (!testId.isEmpty())
        {   // a sibling of the real folder, named after the test settings
            QString name = QString::fromLocal8Bit(testId);
            name.replace(QRegularExpression("[^A-Za-z0-9._-]"), "_");
            path = QDir::cleanPath(path + "/../" + name);
        }
    }
    QDir dir(path);
    if (!dir.exists())
        dir.mkpath(".");
    return path;
}

// Published copies of g_extgen. A copy is never modified or freed once it is
// published, so a thread can keep using the reference it got.
static std::atomic<const ExtGenConfig*> g_extgenActive{nullptr};

void publishExtGen()
{
    static QMutex mutex;
    static std::vector<std::unique_ptr<ExtGenConfig>> published;
    QMutexLocker locker(&mutex);
    published.push_back(std::make_unique<ExtGenConfig>(g_extgen));
    g_extgenActive.store(published.back().get(), std::memory_order_release);
}

const ExtGenConfig& activeExtGen()
{
    static const ExtGenConfig defaults;
    const ExtGenConfig *p = g_extgenActive.load(std::memory_order_acquire);
    return p ? *p : defaults;
}

void applyExtGen(const ExtGenConfig& extgen)
{
    const bool experimental = g_extgen.experimentalVers;
    g_extgen = extgen;
    g_extgen.experimentalVers = experimental;
    publishExtGen();
}

bool ExtGenConfig::sameGeneration(const ExtGenConfig& o) const
{
    if (estimateTerrain != o.estimateTerrain)
        return false;
    // an override without any valid salt changes nothing
    for (int i = 0; i < FEATURE_NUM; i++)
    {
        const bool a = saltOverride && salts[i] <= MASK48;
        const bool b = o.saltOverride && o.salts[i] <= MASK48;
        if (a != b || (a && salts[i] != o.salts[i]))
            return false;
    }
    return true;
}

void ExtGenConfig::reset()
{
    experimentalVers = false;
    estimateTerrain = true;
    saltOverride = false;
    for (int i = 0; i < FEATURE_NUM; i++)
        salts[i] = ~(uint64_t)0;
}

void ExtGenConfig::load(QSettings& settings)
{
    experimentalVers = settings.value("world/experimentalVers", experimentalVers).toBool();
    estimateTerrain = settings.value("world/estimateTerrain", estimateTerrain).toBool();
    saltOverride = settings.value("world/saltOverride", saltOverride).toBool();
    for (int st = 0; st < FEATURE_NUM; st++)
    {
        QVariant v = QVariant::fromValue(~(qulonglong)0);
        salts[st] = settings.value(QString("world/salt_") + struct2str(st), v).toULongLong();
    }
    if (this == &g_extgen)
        publishExtGen();
}

void ExtGenConfig::save(QSettings& settings)
{
    settings.setValue("world/experimentalVers", experimentalVers);
    settings.setValue("world/estimateTerrain", estimateTerrain);
    settings.setValue("world/saltOverride", saltOverride);
    for (int st = 0; st < FEATURE_NUM; st++)
    {
        uint64_t salt = salts[st];
        if (salt <= MASK48)
            settings.setValue(QString("world/salt_") + struct2str(st), (qulonglong)salt);
    }
}

QString worldTypeName(int type)
{
    switch (type)
    {
    case WORLD_LARGE_BIOMES:    return QCoreApplication::translate("WorldType", "Large Biomes");
    case WORLD_AMPLIFIED:       return QCoreApplication::translate("WorldType", "Amplified");
    default:                    return QCoreApplication::translate("WorldType", "Default");
    }
}

QString worldText(int mc, int type)
{
    QString text = mc2str(mc);
    if (type != WORLD_DEFAULT)
        text += " " + worldTypeName(type);
    return text;
}

bool WorldInfo::equals(const WorldInfo& wi) const
{
    return mc == wi.mc && large == wi.large && amplified == wi.amplified
        && seed == wi.seed && y == wi.y && dp == wi.dp;
}

void WorldInfo::reset()
{
    mc = MC_DEFAULT;
    large = false;
    amplified = false;
    seed = 0;
    y = 255;
    dp.reset();
}

void WorldInfo::load(QSettings& settings)
{
    QVariant stored = settings.value("map/mc", mc2str(mc));
    QByteArray version = stored.toString().toLatin1();
    int parsed = str2mc(version.constData());
    if (parsed != MC_UNDEF)
    {
        mc = parsed;
    }
    else
    {
        // 4.1.x stored raw enum values. The two newest values moved when
        // 1.21.2 was restored as a distinct stable release.
        int legacy = stored.toInt();
        if (legacy == 27)
            mc = MC_1_21_3;
        else if (legacy == 28)
            mc = MC_1_21_4;
        else if (legacy > MC_UNDEF && legacy <= 26)
            mc = legacy;
    }
    large = settings.value("map/large", large).toBool();
    // A separate key: versions without Amplified keep reading "map/large".
    // Settings without the key were written by such a version.
    amplified = settings.value("map/amplified", false).toBool();
    seed = settings.value("map/seed", (qlonglong)seed).toLongLong();
    y = settings.value("map/y", y).toInt();
    normalize();
}

void WorldInfo::save(QSettings& settings)
{
    settings.setValue("map/mc", mc2str(mc));
    settings.setValue("map/large", large);
    settings.setValue("map/amplified", amplified);
    settings.setValue("map/seed", (qlonglong)seed);
    settings.setValue("map/y", y);
}

bool WorldInfo::read(const QString& line)
{
    QByteArray ba = line.toLocal8Bit();
    const char *p = ba.data();
    char buf[32];
    int tmp;
    if (sscanf(p, "#MC:       %31[^\n]", buf) == 1)
    {
        mc = str2mc(buf);
        if (mc == MC_UNDEF)
            mc = MC_DEFAULT;
        return true;
    }
    if (sscanf(p, "#Large:    %d", &tmp) == 1)
    {   // This line names the world type of every file written before
        // Amplified existed: without an "#Amplified" line after it, the world
        // is not Amplified, whatever it was before.
        large = tmp;
        amplified = false;
        return true;
    }
    if (sscanf(p, "#Amplified: %d", &tmp) == 1)
    {
        amplified = tmp != 0;
        if (amplified)
            large = false;
        return true;
    }
    return false;
}

void WorldInfo::write(QTextStream& stream)
{
    stream << "#MC:       " << mc2str(mc) << "\n";
    stream << "#Large:    " << large << "\n";
    // Only for an Amplified world, and after "#Large": earlier versions do
    // not know the line (they report it), so the files of the other world
    // types stay as they were.
    if (amplified)
        stream << "#Amplified: 1\n";
    stream.flush();
}

void LayerOpt::reset()
{
    mode = LOPT_BIOMES;
    memset(disp, 0, sizeof(disp));
}

int LayerOpt::activeDisp() const
{
    return disp[mode];
}

bool LayerOpt::activeDifference(const LayerOpt& l) const
{
    return mode != l.mode || disp[l.mode] != l.disp[l.mode];
}

bool LayerOpt::isClimate(int mc) const
{
    if (mc <= MC_B1_7)
        return mode == LOPT_BETA_T_1 || mode == LOPT_BETA_H_1;
    if (mc <= MC_1_17)
        return false;
    return mode >= LOPT_NOISE_T_4 && mode <= LOPT_NOISE_W_4;
}

QString mapopt2display(int opt)
{
    switch (opt)
    {
    case D_GRID:        return QApplication::translate("Map", "Grid");
    case D_SLIME:       return QApplication::translate("Map", "Slime Chunks");
    case D_DESERT:      return QApplication::translate("Map", "Desert Pyramid");
    case D_JUNGLE:      return QApplication::translate("Map", "Jungle Temple");
    case D_HUT:         return QApplication::translate("Map", "Swamp Hut");
    case D_IGLOO:       return QApplication::translate("Map", "Igloo");
    case D_VILLAGE:     return QApplication::translate("Map", "Village");
    case D_MANSION:     return QApplication::translate("Map", "Woodland Mansion");
    case D_MONUMENT:    return QApplication::translate("Map", "Ocean Monument");
    case D_OCEANRUIN:   return QApplication::translate("Map", "Ocean Ruin");
    case D_SHIPWRECK:   return QApplication::translate("Map", "Shipwreck");
    case D_TREASURE:    return QApplication::translate("Map", "Buried Treasure");
    case D_MINESHAFT:   return QApplication::translate("Map", "Mineshaft");
    case D_WELL:        return QApplication::translate("Map", "Desert Well");
    case D_GEODE:       return QApplication::translate("Map", "Amethyst Geode");
    case D_OUTPOST:     return QApplication::translate("Map", "Pillager Outpost");
    case D_ANCIENTCITY: return QApplication::translate("Map", "Ancient City");
    case D_TRAILRUINS:  return QApplication::translate("Map", "Trail Ruins");
    case D_CHAMBERS:    return QApplication::translate("Map", "Trial Chambers");
    case D_CAMP:        return QApplication::translate("Map", "Abandoned Camp");
    case D_OREVEIN:     return QApplication::translate("Map", "Ore Veins");
    case D_PORTAL:      return QApplication::translate("Map", "Ruined Portal");
    case D_PORTALN:     return QApplication::translate("Map", "Ruined Portal (Nether)");
    case D_SPAWN:       return QApplication::translate("Map", "Spawn");
    case D_STRONGHOLD:  return QApplication::translate("Map", "Stronghold");
    case D_FORTESS:     return QApplication::translate("Map", "Nether Fortress");
    case D_BASTION:     return QApplication::translate("Map", "Bastion Remnant");
    case D_ENDCITY:     return QApplication::translate("Map", "End City");
    case D_ENDCITYSHIP: return QApplication::translate("Map", "End City (Ship)");
    case D_GATEWAY:     return QApplication::translate("Map", "End Gateway");
    default: return "";
    }
}

const char *mapopt2str(int opt) // to resource string
{
    switch (opt)
    {
    case D_GRID:        return "grid";
    case D_SLIME:       return "slime";
    case D_DESERT:      return "desert";
    case D_JUNGLE:      return "jungle";
    case D_IGLOO:       return "igloo";
    case D_HUT:         return "hut";
    case D_VILLAGE:     return "village";
    case D_MANSION:     return "mansion";
    case D_MONUMENT:    return "monument";
    case D_OCEANRUIN:   return "ruins";
    case D_SHIPWRECK:   return "shipwreck";
    case D_TREASURE:    return "treasure";
    case D_MINESHAFT:   return "mineshaft";
    case D_WELL:        return "well";
    case D_GEODE:       return "geode";
    case D_OUTPOST:     return "outpost";
    case D_ANCIENTCITY: return "ancient_city";
    case D_TRAILRUINS:  return "trails";
    case D_CHAMBERS:    return "chambers";
    case D_CAMP:        return "camp";
    case D_OREVEIN:     return "orevein";
    case D_PORTAL:      return "portal";
    case D_PORTALN:     return "portaln";
    case D_SPAWN:       return "spawn";
    case D_STRONGHOLD:  return "stronghold";
    case D_FORTESS:     return "fortress";
    case D_BASTION:     return "bastion";
    case D_ENDCITY:     return "endcity";
    case D_ENDCITYSHIP: return "end_ship";
    case D_GATEWAY:     return "gateway";
    default:            return "";
    }
}

int mapopt2stype(int opt)
{
    switch (opt)
    {
    case D_DESERT:      return Desert_Pyramid;
    case D_JUNGLE:      return Jungle_Pyramid;
    case D_IGLOO:       return Igloo;
    case D_HUT:         return Swamp_Hut;
    case D_VILLAGE:     return Village;
    case D_MANSION:     return Mansion;
    case D_MONUMENT:    return Monument;
    case D_OCEANRUIN:   return Ocean_Ruin;
    case D_SHIPWRECK:   return Shipwreck;
    case D_TREASURE:    return Treasure;
    case D_MINESHAFT:   return Mineshaft;
    case D_WELL:        return Desert_Well;
    case D_GEODE:       return Geode;
    case D_OUTPOST:     return Outpost;
    case D_ANCIENTCITY: return Ancient_City;
    case D_TRAILRUINS:  return Trail_Ruins;
    case D_CHAMBERS:    return Trial_Chambers;
    case D_CAMP:        return Abandoned_Camp;
    case D_PORTAL:      return Ruined_Portal;
    case D_PORTALN:     return Ruined_Portal_N;
    case D_FORTESS:     return Fortress;
    case D_BASTION:     return Bastion;
    case D_ENDCITY:     return End_City;
    case D_ENDCITYSHIP: return End_City;
    case D_GATEWAY:     return End_Gateway;
    default:
        return -1;
    }
}

MapConfig::MapConfig(bool init)
{
    reset();
    if (!init)
        opts[0].scale = -1;
}

bool MapConfig::hasScale(int opt) const
{
    return opt >= D_DESERT && opt <= D_STRONGHOLD;
}

int MapConfig::getDim(int opt) const
{
    if (opt >= D_PORTALN && opt <= D_BASTION) return DIM_NETHER;
    if (opt >= D_ENDCITY && opt <= D_GATEWAY) return DIM_END;
    return DIM_OVERWORLD;
};

int MapConfig::getTileSize(int opt) const
{
    if (opt == D_OREVEIN)
        return 512;
    if (opt == D_MANSION)
        return 1280 * 16;
    if (opt == D_GEODE)
        return 128 * 16;
    return 512 * 16;
}

bool MapConfig::sameMapOpts(const MapConfig& a) const
{
    for (int i = 0; i < D_STRUCT_NUM; i++)
    {
        if (opts[i].scale != a.opts[i].scale ||
            opts[i].enabled != a.opts[i].enabled)
            return false;
    }
    return true;
}

void MapConfig::reset()
{
    for (int i = 0; i < D_STRUCT_NUM; i++)
    {
        opts[i].scale = hasScale(i) ? 32 : 1;
        opts[i].enabled = true;
    }
    opts[D_GEODE].scale = 16;
    opts[D_OREVEIN].scale = 16;
    opts[D_MANSION].scale = 128;
    zoomEnabled = false;
}

void MapConfig::load(QSettings& settings)
{
    reset();
    const bool migrateMansionRange = !settings.value("structscale/mansion_range_v2", false).toBool();
    for (int opt = 0; opt < D_STRUCT_NUM; opt++)
    {
        const char *name = mapopt2str(opt);
        double x = scale(opt);
        if (!enabled(opt))
            x = -x;
        x = settings.value(QString("structscale/") + name, x).toDouble();
        if (opt == D_MANSION && migrateMansionRange && fabs(x) == 32.0)
            x = copysign(128.0, x);
        opts[opt].scale = fabs(x);
        opts[opt].enabled = x > 0;
    }
    zoomEnabled = settings.value("structscale/zoom", zoomEnabled).toBool();
    if (migrateMansionRange)
        settings.setValue("structscale/mansion_range_v2", true);
}

void MapConfig::save(QSettings& settings)
{
    for (int opt = 0; opt < D_STRUCT_NUM; opt++)
    {
        const char *name = mapopt2str(opt);
        double x = scale(opt);
        if (x == 0) x = 1;
        if (!enabled(opt))
            x = -x;
        settings.setValue(QString("structscale/") + name, x);
    }
    settings.setValue(QString("structscale/zoom"), zoomEnabled);
}

// the first installed family of the list, else the system font
static QFont preferredFont(std::initializer_list<const char *> families,
    QFontDatabase::SystemFont fallback, int pointSize)
{
    QFont font = QFontDatabase::systemFont(fallback);
    for (const char *family : families)
    {
        if (QFontDatabase::hasFamily(family))
        {
            font = QFont(family);
            break;
        }
    }
    font.setPointSize(pointSize);
    return font;
}

// raised when the default fonts change, so stored fonts from older versions
// are replaced once by the new defaults
static const int FONT_VERSION = 1;

void Config::reset()
{
    smoothMotion = true;
    showBBoxes = false;
    restoreSession = true;
    restoreWindow = false;
    checkForUpdates = true;
    advancedSearch = false;
    autosaveCycle = 10;
    uistyle = STYLE_SYSTEM;
    themeLight = defaultThemeId();
    themeDark = defaultThemeId();
    uiContrast = 100;
    maxMatching = 65536;
    gridSpacing = 0;
    gridMultiplier = 0;
    mapCacheSize = 512;
    cpuUsagePercent = 80;
    mapThreads = threadCountForCpuUsage(cpuUsagePercent);
    useGpu = true;
    biomeColorPath = "";
    separator = ";";
    quote = "";
    fontNorm = preferredFont({"Calibri", "Carlito"}, QFontDatabase::GeneralFont, 11);
    fontMono = preferredFont({"Consolas", "Cascadia Mono", "DejaVu Sans Mono"}, QFontDatabase::FixedFont, 10);
    fontMono.setStyleHint(QFont::Monospace);
    fontMono.setFixedPitch(true);
    fontNorm.setStyleHint(QFont::AnyStyle);
    iconScale = 1.0;
}

void Config::load(QSettings& settings)
{
    smoothMotion = settings.value("config/smoothMotion", smoothMotion).toBool();
    showBBoxes = settings.value("config/showBBoxes", showBBoxes).toBool();
    restoreSession = settings.value("config/restoreSession", restoreSession).toBool();
    restoreWindow = settings.value("config/restoreWindow", restoreWindow).toBool();
    checkForUpdates = settings.value("updater/enabled", checkForUpdates).toBool();
    advancedSearch = settings.value("config/advancedSearch", advancedSearch).toBool();
    autosaveCycle = qBound(0, settings.value("config/autosaveCycle", autosaveCycle).toInt(), 120);
    uistyle = qBound(int(STYLE_SYSTEM),
        settings.value("config/uistyle", uistyle).toInt(), int(STYLE_LIGHT));
    themeLight = normalizeThemeId(settings.value("config/themeLight", themeLight).toString());
    themeDark = normalizeThemeId(settings.value("config/themeDark", themeDark).toString());
    uiContrast = qBound(int(MIN_CONTRAST),
        settings.value("config/contrast", uiContrast).toInt(), int(MAX_CONTRAST));
    maxMatching = qBound(1, settings.value("config/maxMatching", maxMatching).toInt(), 99999999);
    gridSpacing = std::max(0, settings.value("config/gridSpacing", gridSpacing).toInt());
    gridMultiplier = settings.value("config/gridMultiplier", gridMultiplier).toInt();
    if (gridMultiplier != 2 && gridMultiplier != 4 &&
        gridMultiplier != 5 && gridMultiplier != 10)
        gridMultiplier = 0;
    mapCacheSize = qBound(16, settings.value("config/mapCacheSize", mapCacheSize).toInt(), 8192);
    cpuUsagePercent = qBound(1,
        settings.value("config/cpuUsagePercent", cpuUsagePercent).toInt(), 100);
    setConfiguredCpuUsagePercent(cpuUsagePercent);
    mapThreads = threadCountForCpuUsage(cpuUsagePercent);
    useGpu = settings.value("config/useGpu", useGpu).toBool();
    GpuClimateFilter::setAllowed(useGpu);
    settings.remove("config/toolbarSide");
    settings.remove("toolbar/area");
    settings.remove("config/lang");
    biomeColorPath = settings.value("config/biomeColorPath", biomeColorPath).toString();
    separator = settings.value("config/separator", separator).toString();
    quote = settings.value("config/quote", quote).toString();
    if (settings.value("config/fontVersion", 0).toInt() >= FONT_VERSION)
    {
        fontNorm = settings.value("config/fontNorm", fontNorm).value<QFont>();
        fontMono = settings.value("config/fontMono", fontMono).value<QFont>();
    }
    iconScale = settings.value("config/iconScale", iconScale).toDouble();
    if (!std::isfinite(iconScale))
        iconScale = 1.0;
    iconScale = qBound<qreal>(1.0/8, iconScale, 16.0);
}

void Config::save(QSettings& settings)
{
    settings.setValue("config/smoothMotion", smoothMotion);
    settings.setValue("config/showBBoxes", showBBoxes);
    settings.setValue("config/restoreSession", restoreSession);
    settings.setValue("config/restoreWindow", restoreWindow);
    settings.setValue("updater/enabled", checkForUpdates);
    settings.remove("config/checkForUpdates");
    settings.remove("config/enableSeedFinding"); // the Seed Finder is always shown
    settings.setValue("config/advancedSearch", advancedSearch);
    settings.setValue("config/autosaveCycle", autosaveCycle);
    settings.setValue("config/uistyle", uistyle);
    settings.setValue("config/themeLight", themeLight);
    settings.setValue("config/themeDark", themeDark);
    settings.setValue("config/contrast", uiContrast);
    settings.setValue("config/maxMatching", maxMatching);
    settings.setValue("config/gridSpacing", gridSpacing);
    settings.setValue("config/gridMultiplier", gridMultiplier);
    settings.setValue("config/mapCacheSize", mapCacheSize);
    settings.setValue("config/cpuUsagePercent", cpuUsagePercent);
    settings.setValue("config/mapThreads", mapThreads);
    settings.setValue("config/useGpu", useGpu);
    settings.remove("config/toolbarSide");
    settings.remove("toolbar/area");
    settings.remove("config/lang");
    settings.setValue("config/biomeColorPath", biomeColorPath);
    settings.setValue("config/separator", separator);
    settings.setValue("config/quote", quote);
    settings.setValue("config/fontNorm", fontNorm);
    settings.setValue("config/fontMono", fontMono);
    settings.setValue("config/fontVersion", FONT_VERSION);
    settings.setValue("config/iconScale", iconScale);
}

void Gen48Config::reset()
{
    mode = GEN48_AUTO;
    slist48path = "";
    salt = 0;
    listsalt = 0;
    qual = IDEAL;
    qmarea = 13028;
    manualarea = false;
    x1 = z1 = x2 = z2 = 0;
}

bool Gen48Config::read(const QString& line)
{
    QByteArray ba = line.toLocal8Bit();
    const char *p = ba.data();
    if (sscanf(p, "#Mode48:   %d", &mode) == 1)            return true;
    if (line.startsWith("#List48:   "))                    { slist48path = line.mid(11).trimmed(); return true; }
    if (sscanf(p, "#Salt:     %" PRIu64, &salt) == 1)      return true;
    if (sscanf(p, "#LSalt:    %" PRIu64, &listsalt) == 1)  return true;
    if (sscanf(p, "#HutQual:  %d", &qual) == 1)            return true;
    if (sscanf(p, "#MonArea:  %d", &qmarea) == 1)          return true;
    if (sscanf(p, "#Gen48X1:  %d", &x1) == 1)              { manualarea = true; return true; }
    if (sscanf(p, "#Gen48Z1:  %d", &z1) == 1)              { manualarea = true; return true; }
    if (sscanf(p, "#Gen48X2:  %d", &x2) == 1)              { manualarea = true; return true; }
    if (sscanf(p, "#Gen48Z2:  %d", &z2) == 1)              { manualarea = true; return true; }
    return false;
}

void Gen48Config::write(QTextStream& stream)
{
    stream << "#Mode48:   " << mode << "\n";
    if (!slist48path.isEmpty())
        stream << "#List48:   " << slist48path.replace("\n", "") << "\n";
    stream << "#HutQual:  " << qual << "\n";
    stream << "#MonArea:  " << qmarea << "\n";
    if (salt != 0)
        stream << "#Salt:     " << salt << "\n";
    if (listsalt != 0)
        stream << "#LSalt:    " << listsalt << "\n";
    if (manualarea)
    {
        stream << "#Gen48X1:  " << x1 << "\n";
        stream << "#Gen48Z1:  " << z1 << "\n";
        stream << "#Gen48X2:  " << x2 << "\n";
        stream << "#Gen48Z2:  " << z2 << "\n";
    }
    stream.flush();
}

uint64_t Gen48Config::estimateSeedCnt(uint64_t slist48len)
{
    uint64_t cnt = 0;
    if (mode == GEN48_QH)
    {
        switch (qual)
        { // simply hardcoded number of seeds in each category
        case IDEAL_SALTED: // falltrough
        case IDEAL:     cnt =  74474; break;
        case CLASSIC:   cnt = 107959; break;
        case NORMAL:    cnt = 293716; break;
        case BARELY:    cnt = 755745; break;
        default: cnt = 0;
        }
    }
    else if (mode == GEN48_QM)
    {
        cnt = 0;
        for (const uint64_t *s = g_qm_90; *s; s++)
            if (qmonumentQual(*s) >= qmarea)
                cnt++;
    }
    else if (mode == GEN48_LIST)
    {
        cnt = slist48len;
    }
    else
    {
        cnt = MASK48 + 1;
    }

    if (mode != GEN48_NONE)
    {
        uint64_t w = x2 - x1 + 1;
        uint64_t h = z2 - z1 + 1;
        uint64_t n = w*h * cnt; // div sizeof(uint64_t)
        if (cnt > 0 && n < PRECOMPUTE48_BUFSIZ * sizeof(uint64_t) && n / cnt == w*h)
            cnt = n;
        else
            cnt = MASK48 + 1;
    }
    return cnt;
}

void SearchConfig::reset()
{
    searchtype = SEARCH_INC;
    slist64path = "";
    threads = configuredThreadCount();
    startseed = 0;
    stoponres = true;
    smin = 0;
    smax = ~(uint64_t)0;
    hasOrigin = false;
    origin = 0;
    randomStart = false;
    spawnCenter = false;
    extgen = g_extgen;
    extgenSaltsRead = false;
}

bool SearchConfig::read(const QString& line)
{
    QByteArray ba = line.toLocal8Bit();
    const char *p = ba.data();
    int tmp;
    if (sscanf(p, "#EstTerrain: %d", &tmp) == 1)
    {
        extgen.estimateTerrain = tmp != 0;
        return true;
    }
    char name[64];
    uint64_t salt;
    if (sscanf(p, "#StructSalt: %63s %" PRIu64, name, &salt) == 2)
    {
        if (!extgenSaltsRead)
        {   // the salts of the session replace the current ones as a whole
            extgenSaltsRead = true;
            extgen.saltOverride = true;
            for (int st = 0; st < FEATURE_NUM; st++)
                extgen.salts[st] = ~(uint64_t)0;
        }
        for (int st = 0; st < FEATURE_NUM; st++)
        {
            const char *s = struct2str(st);
            if (s && strcmp(s, name) == 0 && salt <= MASK48)
                extgen.salts[st] = salt;
        }
        return true;
    }
    if (sscanf(p, "#Search:   %d", &searchtype) == 1)
    {   // words after the type: "origin <seed>", "center spawn" (see write())
        const QStringList words = line.mid(8).simplified().split(' ');
        for (int i = 1; i + 1 < words.size(); i += 2)
        {
            bool ok = false;
            const uint64_t seed = words[i + 1].toULongLong(&ok);
            if (words[i] == "origin" && ok)
            {
                origin = seed;
                hasOrigin = true;
            }
            else if (words[i] == "center")
                spawnCenter = words[i + 1] == "spawn";
        }
        return true;
    }
    if (line.startsWith("#List64:   "))                     { slist64path = line.mid(11).trimmed(); return true; }
    if (sscanf(p, "#Threads:  %d", &threads) == 1)          return true;
    if (sscanf(p, "#Progress: %" PRIu64, &startseed) == 1)  return true;
    if (sscanf(p, "#ResStop:  %d", &tmp) == 1)              { stoponres = tmp; return true; }
    if (sscanf(p, "#SMin:     %" PRIu64, &smin) == 1)       return true;
    if (sscanf(p, "#SMax:     %" PRIu64, &smax) == 1)       return true;
    // (lines of the builds before the origin and the center moved to "#Search:")
    if (sscanf(p, "#Origin:   %" PRIu64, &origin) == 1)     { hasOrigin = true; return true; }
    if (line.startsWith("#Center:"))
    {
        spawnCenter = line.mid(8).trimmed() == "spawn";
        return true;
    }
    return false;
}

void SearchConfig::write(QTextStream& stream)
{
    // The origin and the center (only when they differ from the defaults) are
    // words after the type: older versions read the type alone and ignore the
    // rest, so they load the file without a question and search from its
    // "#Progress" around 0, 0. (A line of its own would make them ask.)
    stream << "#Search:   " << searchtype;
    if (hasOrigin)
        stream << " origin " << origin;
    if (spawnCenter)
        stream << " center spawn";
    stream << "\n";
    if (!slist64path.isEmpty())
        stream << "#List64:   " << slist64path.replace("\n", "") << "\n";
    stream << "#Progress: " << startseed << "\n";
    stream << "#Threads:  " << threads << "\n";
    stream << "#ResStop:  " << (int)stoponres << "\n";
    if (smin != 0)
        stream << "#SMin:     " << smin << "\n";
    if (smax != ~(uint64_t)0)
        stream << "#SMax:     " << smax << "\n";
    // only values that differ from the defaults, see SearchConfig::extgen
    if (!extgen.estimateTerrain)
        stream << "#EstTerrain: 0\n";
    if (extgen.saltOverride)
    {
        for (int st = 0; st < FEATURE_NUM; st++)
        {
            const char *s = struct2str(st);
            if (s && *s && !strchr(s, ' ') && extgen.salts[st] <= MASK48)
                stream << "#StructSalt: " << s << " " << extgen.salts[st] << "\n";
        }
    }
    stream.flush();
}

#include "vanilladata.h"

#include "config.h"
#include "datapack/dpworld.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

#if WITH_NETWORK
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#endif

namespace {

// The game version whose vanilla data belongs to an engine version. The
// names of the engine versions are not the game's ("1.19" is 1.19.4, "1.20"
// is 1.20.6), so this is a table of its own. Only versions whose data the
// datapack generator was checked with are listed (see dp::versionSupported).
struct VersionData
{
    int mc;
    const char *version;
    // The game's jars hold the data (from 1.19; 1.18.2 has its worldgen data
    // in code, only its data generator writes it out).
    bool inJar = true;
};

const VersionData kVersionData[] = {
    { MC_1_18_2,  "1.18.2", false },
    { MC_1_19_2,  "1.19.2" },
    { MC_1_19_4,  "1.19.4" },
    { MC_1_20_6,  "1.20.6" },
    { MC_1_21_1,  "1.21.1" },
    { MC_1_21_2,  "1.21.2" },
    { MC_1_21_3,  "1.21.3" },
    { MC_1_21_4,  "1.21.4" },
    { MC_1_21_5,  "1.21.5" },
    { MC_1_21_6,  "1.21.6" },
    { MC_1_21_7,  "1.21.7" },
    { MC_1_21_8,  "1.21.8" },
    { MC_1_21_9,  "1.21.9" },
    { MC_1_21_10, "1.21.10" },
    { MC_1_21_11, "1.21.11" },
    // 26.1 - 26.1.2 have the same worldgen data
    { MC_26_1,    "26.1" },
    { MC_26_1_1,  "26.1.1" },
    { MC_26_1_2,  "26.1.2" },
    { MC_26_2,    "26.2" },
    { MC_26_3,    "26.3" },
    // 26.4 is the release candidate the app was checked with (see str2mc())
    { MC_26_4,    "26.4-rc-1" },
};

const char *const kManifestUrl =
    "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json";

bool testSettings()
{
    return !qEnvironmentVariableIsEmpty("SEED_ATLAS_TEST_SETTINGS_DIR")
        || !qEnvironmentVariableIsEmpty("SEED_ATLAS_TEST_SETTINGS_ID");
}

// Test runs can name another manifest address, e.g. one that does not answer.
QString testManifest()
{
    if (testSettings() && !qEnvironmentVariableIsEmpty("SEED_ATLAS_TEST_VANILLA_MANIFEST"))
        return QString::fromLocal8Bit(qgetenv("SEED_ATLAS_TEST_VANILLA_MANIFEST"));
    return QString();
}

QString settingsKey(int mc)
{
    return QStringLiteral("datapacks/vanilla/") + VanillaData::gameVersion(mc);
}

} // namespace

VanillaData::VanillaData(QObject *parent)
    : QObject(parent)
{
}

VanillaData::~VanillaData()
{
    cancel();
}

bool VanillaData::dataInGameFiles(int mc)
{
    for (const VersionData& data : kVersionData)
        if (data.mc == mc)
            return data.inJar;
    return true;
}

QStringList VanillaData::allowedHosts()
{
    // What Mojang's version manifest and version files name (piston-meta for
    // the lists, piston-data for the game files), and the older names of the
    // same services.
    return {QStringLiteral("piston-meta.mojang.com"), QStringLiteral("piston-data.mojang.com"),
        QStringLiteral("launchermeta.mojang.com"), QStringLiteral("launcher.mojang.com")};
}

bool VanillaData::allowedUrl(const QUrl& url)
{
    const QString test = testManifest();
    if (!test.isEmpty())
    {
        const QUrl own(test);
        if (url.scheme() == own.scheme() && url.host() == own.host() && url.port() == own.port())
            return true;
    }
    return url.isValid() && url.scheme() == QLatin1String("https")
        && allowedHosts().contains(url.host().toLower());
}

QString VanillaData::gameVersion(int mc)
{
    for (const VersionData& data : kVersionData)
        if (data.mc == mc)
            return QLatin1String(data.version);
    return QString();
}

QString VanillaData::cacheDir()
{
    // Test runs keep their downloads next to their own settings.
    if (testSettings())
        return appConfigDir() + "/vanilla-cache";
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty())
        base = appConfigDir();
    return base + "/vanilla";
}

QString VanillaData::cachedFile(int mc)
{
    const QString version = gameVersion(mc);
    return version.isEmpty() ? QString() : cacheDir() + "/" + version + ".jar";
}

VanillaSource VanillaData::find(int mc) const
{
    // Only what the user chose and what was downloaded with their consent:
    // the app does not look into the folders of other programs (such as a
    // Minecraft launcher) for game files.
    VanillaSource source;
    if (gameVersion(mc).isEmpty())
        return source;

    QSettings settings(appSettingsId(), appSettingsId());
    const QString chosen = settings.value(settingsKey(mc)).toString();
    if (!chosen.isEmpty() && QFileInfo::exists(chosen))
    {
        source.kind = VanillaSource::Chosen;
        source.path = chosen;
        return source;
    }

    // Without data in the game's jars only the user's choice can give it.
    if (!dataInGameFiles(mc))
        return source;

    const QString cached = cachedFile(mc);
    if (QFileInfo(cached).isFile())
    {
        source.kind = VanillaSource::Downloaded;
        source.path = cached;
    }
    return source;
}

QString VanillaData::validate(int mc, const QString& path)
{
    if (!QFileInfo::exists(path))
        return tr("\"%1\" does not exist.").arg(QDir::toNativeSeparators(path));
    dp::Request request;
    request.mc = mc;
    request.vanillaPath = path;
    dp::Report report;
    const std::shared_ptr<const dp::World> world = dp::World::load(request, &report);
    for (const dp::Issue& issue : report.issues)
    {
        if (issue.severity == dp::Issue::Error)
            return issue.text;
    }
    const int overworld = world->dimension(QStringLiteral("minecraft:overworld"));
    if ((overworld < 0 || !world->dimensions()[overworld].supported) && !dataInGameFiles(mc))
    {
        return tr("This is not the world generation data of Minecraft %1. The game's files do not "
            "contain it: choose the folder reports/worldgen that the game's data generator writes, "
            "or a folder that holds data/minecraft/worldgen.").arg(gameVersion(mc));
    }
    if (overworld < 0 || !world->dimensions()[overworld].supported)
    {
        return tr("This is not the world generation data of Minecraft %1. Choose the game's "
            "own file \"%1.jar\", the server file, or a folder that holds "
            "data/minecraft/worldgen.").arg(gameVersion(mc));
    }
    return QString();
}

bool VanillaData::choose(int mc, const QString& path, QString *error)
{
    if (gameVersion(mc).isEmpty())
    {
        if (error)
            *error = tr("Datapack worlds are not available for this Minecraft version.");
        return false;
    }
    const QString problem = validate(mc, path);
    if (!problem.isEmpty())
    {
        if (error)
            *error = problem;
        return false;
    }
    QSettings settings(appSettingsId(), appSettingsId());
    settings.setValue(settingsKey(mc), QFileInfo(path).absoluteFilePath());
    emit changed();
    return true;
}

void VanillaData::forget(int mc)
{
    if (gameVersion(mc).isEmpty())
        return;
    QSettings settings(appSettingsId(), appSettingsId());
    settings.remove(settingsKey(mc));
    emit changed();
}

bool VanillaData::canDownload()
{
#if WITH_NETWORK
    return true;
#else
    return false;
#endif
}

#if WITH_NETWORK

namespace {

enum { STAGE_IDLE, STAGE_MANIFEST, STAGE_VERSION, STAGE_READY, STAGE_FILE };

// Downloads (and the stale files of interrupted ones) carry this ending.
const char *const kPartSuffix = ".part";

// Qt's transfer timeout counts from the last data that arrived: a slow but
// steady transfer is not cut off, a stalled one ends with TimeoutError.
const int kListTimeoutMs = 30000;
const int kFileTimeoutMs = 60000;

// Upper bounds of what Mojang's servers send, far above the real sizes, so
// that a wrong or hostile answer cannot fill the memory or the disk. On
// 27.11.2026 the manifest had 280 KB, a version file 34 to 53 KB, the game
// files of the versions in kVersionData 22 to 43 MB.
const qint64 kMaxManifestBytes = 8 * 1024 * 1024;
const qint64 kMaxVersionJsonBytes = 2 * 1024 * 1024;
const qint64 kMaxClientBytes = 512 * 1024 * 1024;
const qint64 kReadBufferBytes = 1024 * 1024;

QString tooLarge()
{
    return VanillaData::tr("Mojang's server sent more data than the game file has. The download "
        "was stopped and nothing was kept. Try again, or choose the game file yourself.");
}

QString networkProblem(QNetworkReply *reply)
{
    if (reply->error() == QNetworkReply::TimeoutError)
        return VanillaData::tr("Mojang's download server stopped sending data. Check the internet "
            "connection and try again, or choose the game file yourself.");
    return VanillaData::tr("Mojang's download server could not be reached (%1). "
        "Check the internet connection, or choose the game file yourself.")
        .arg(reply->errorString());
}

} // namespace

QNetworkReply *VanillaData::get(const QString& url, int timeoutMs)
{
    QNetworkRequest request{QUrl(url)};
    // every redirect is checked against the hosts of the download
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
        QNetworkRequest::UserVerifiedRedirectPolicy);
    request.setTransferTimeout(timeoutMs);
    QNetworkReply *r = network->get(request);
    // Qt reads ahead of the slots without a bound; with one it stops reading
    // from the socket while the slots are behind, so that a limit below
    // also bounds what is held in memory
    r->setReadBufferSize(kReadBufferBytes);
    connect(r, &QNetworkReply::redirected, this, [this, r](const QUrl& to) {
        if (allowedUrl(to))
            emit r->redirectAllowed();
        else
            fail(tr("Mojang's server sent the download on to another address (%1), which is not "
                "one of Mojang's download servers. Nothing was downloaded from there.")
                .arg(to.host()));
    });
    return r;
}

void VanillaData::fail(const QString& error)
{
    const int mc = activeMc;
    if (reply)
    {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
        reply = nullptr;
    }
    if (partFile)
    {
        partFile->close();
        partFile->remove();
        delete partFile;
        partFile = nullptr;
    }
    delete hash;
    hash = nullptr;
    activeMc = -1;
    stage = STAGE_IDLE;
    if (mc >= 0)
        emit finished(mc, false, error);
}

void VanillaData::cancel()
{
    if (activeMc >= 0)
        fail(tr("The download was cancelled."));
}

void VanillaData::fetchInfo(int mc)
{
    if (activeMc >= 0)
        return;
    const QString version = gameVersion(mc);
    if (version.isEmpty())
    {
        emit finished(mc, false, tr("Datapack worlds are not available for this Minecraft version."));
        return;
    }
    if (!dataInGameFiles(mc))
    {
        emit finished(mc, false, tr("The game files of Minecraft %1 do not contain its world generation "
            "data. Choose the folder reports/worldgen that the game's data generator writes, or a "
            "folder that holds data/minecraft/worldgen.").arg(version));
        return;
    }
    if (!network)
        network = new QNetworkAccessManager(this);
    activeMc = mc;
    wantedVersion = version;
    stage = STAGE_MANIFEST;
    QString manifest = QLatin1String(kManifestUrl);
    if (!testManifest().isEmpty())
        manifest = testManifest();
    getList(manifest, kMaxManifestBytes, &VanillaData::manifestArrived);
}

void VanillaData::getList(const QString& url, qint64 limit, void (VanillaData::*done)(const QByteArray&))
{
    listData.clear();
    reply = get(url, kListTimeoutMs);
    // collected while it arrives, so that an answer without end is cut off
    // instead of filling the memory
    connect(reply, &QNetworkReply::readyRead, this, [this, limit]() {
        listData += reply->readAll();
        if (listData.size() > limit)
            fail(tr("Mojang's server sent a list that is far larger than expected. Nothing was "
                "downloaded."));
    });
    connect(reply, &QNetworkReply::finished, this, [this, limit, done]() {
        QNetworkReply *r = reply;
        reply = nullptr;
        r->deleteLater();
        if (r->error() != QNetworkReply::NoError)
            return fail(networkProblem(r));
        listData += r->readAll();
        if (listData.size() > limit)
            return fail(tr("Mojang's server sent a list that is far larger than expected. Nothing "
                "was downloaded."));
        const QByteArray data = listData;
        listData.clear();
        (this->*done)(data);
    });
}

void VanillaData::manifestArrived(const QByteArray& data)
{
    const QJsonArray versions = QJsonDocument::fromJson(data)
        .object().value(QLatin1String("versions")).toArray();
    for (const QJsonValue& entry : versions)
    {
        const QJsonObject object = entry.toObject();
        if (object.value(QLatin1String("id")).toString() == wantedVersion)
            return requestVersionJson(object.value(QLatin1String("url")).toString());
    }
    fail(tr("Mojang's version list does not name Minecraft %1.").arg(wantedVersion));
}

void VanillaData::requestVersionJson(const QString& url)
{
    if (!allowedUrl(QUrl(url)))
        return fail(tr("Mojang's version list gave an unexpected address."));
    stage = STAGE_VERSION;
    getList(url, kMaxVersionJsonBytes, &VanillaData::versionJsonArrived);
}

void VanillaData::versionJsonArrived(const QByteArray& data)
{
    const QJsonObject client = QJsonDocument::fromJson(data).object()
        .value(QLatin1String("downloads")).toObject()
        .value(QLatin1String("client")).toObject();
    clientUrl = client.value(QLatin1String("url")).toString();
    clientSha1 = client.value(QLatin1String("sha1")).toString().toLower();
    const double size = client.value(QLatin1String("size")).toDouble();
    clientSize = size > 0 && size <= double(kMaxClientBytes) ? qint64(size) : 0;
    if (size > double(kMaxClientBytes))
        return fail(tr("Mojang's version data names a game file of %1 MB, far more than a game "
            "file has. Nothing was downloaded.")
            .arg(size < 1e12 ? qRound64(size / (1024 * 1024)) : qint64(1e6)));
    if (!allowedUrl(QUrl(clientUrl)) || clientSha1.size() != 40 || clientSize <= 0)
        return fail(tr("Mojang's version data does not describe the game file."));
    stage = STAGE_READY;
    emit infoReady(activeMc, clientSize, QUrl(clientUrl).host());
    // the user agreed before fetchInfo(); whichever tool asked (Datapacks,
    // Loot), the download goes on here and does not wait for another tool
    startDownload();
}

void VanillaData::startDownload()
{
    if (activeMc < 0 || stage != STAGE_READY)
        return;
    const QString target = cachedFile(activeMc);
    if (!QDir().mkpath(cacheDir()))
        return fail(tr("The folder \"%1\" could not be created.")
            .arg(QDir::toNativeSeparators(cacheDir())));
    // Files of downloads that ended without cleaning up (a crash, a lost
    // disk) are removed after a day; a running download of another instance
    // of the app has its own name and is younger.
    const QDir cache(cacheDir());
    for (const QFileInfo& old : cache.entryInfoList({QStringLiteral("*") + kPartSuffix}, QDir::Files))
        if (old.lastModified().secsTo(QDateTime::currentDateTime()) > 24 * 3600)
            QFile::remove(old.absoluteFilePath());
    // a name of its own: two instances of the app may download the same version
    partFile = new QFile(target + QStringLiteral(".%1-%2").arg(QCoreApplication::applicationPid())
        .arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'))
        + QLatin1String(kPartSuffix));
    if (!partFile->open(QIODevice::WriteOnly | QIODevice::NewOnly))
    {
        const QString error = partFile->errorString();
        delete partFile;
        partFile = nullptr;
        return fail(tr("The file could not be written: %1").arg(error));
    }
    hash = new QCryptographicHash(QCryptographicHash::Sha1);
    fileReceived = 0;
    stage = STAGE_FILE;
    reply = get(clientUrl, kFileTimeoutMs);
    connect(reply, &QNetworkReply::readyRead, this, [this]() {
        const QByteArray chunk = reply->readAll();
        // more than the version data announced: the file cannot be the
        // right one, so the transfer ends before it can fill the disk
        fileReceived += chunk.size();
        if (fileReceived > clientSize)
            return fail(tooLarge());
        hash->addData(chunk);
        if (partFile->write(chunk) != chunk.size())
            fail(tr("The file could not be written: %1").arg(partFile->errorString()));
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        emit progress(activeMc, received, total > 0 ? total : clientSize);
    });
    connect(reply, &QNetworkReply::finished, this, &VanillaData::finishDownload);
}

void VanillaData::finishDownload()
{
    QNetworkReply *done = reply;
    reply = nullptr;
    done->deleteLater();
    if (done->error() != QNetworkReply::NoError)
        return fail(networkProblem(done));
    const QByteArray rest = done->readAll();
    fileReceived += rest.size();
    if (fileReceived > clientSize)
        return fail(tooLarge());
    hash->addData(rest);
    partFile->write(rest);
    const bool written = partFile->flush() && partFile->error() == QFileDevice::NoError;
    const qint64 size = partFile->size();
    partFile->close();
    const QString sha1 = QString::fromLatin1(hash->result().toHex());
    if (!written)
        return fail(tr("The file could not be written completely."));
    if (size != clientSize || sha1 != clientSha1)
        return fail(tr("The downloaded file is damaged (its checksum does not match). Try again."));

    const int mc = activeMc;
    const QString part = partFile->fileName();
    const QString target = cachedFile(mc);
    delete partFile;
    partFile = nullptr;
    delete hash;
    hash = nullptr;

    const QString problem = validate(mc, part);
    if (!problem.isEmpty())
    {
        QFile::remove(part);
        activeMc = -1;
        stage = STAGE_IDLE;
        emit finished(mc, false, problem);
        return;
    }
    QFile::remove(target);
    if (!QFile::rename(part, target))
    {
        QFile::remove(part);
        activeMc = -1;
        stage = STAGE_IDLE;
        emit finished(mc, false, tr("The file could not be stored in \"%1\".")
            .arg(QDir::toNativeSeparators(cacheDir())));
        return;
    }
    activeMc = -1;
    stage = STAGE_IDLE;
    emit finished(mc, true, QString());
    emit changed();
}

#else // no network module (WebAssembly)

void VanillaData::fail(const QString&) {}
void VanillaData::requestVersionJson(const QString&) {}
void VanillaData::manifestArrived(const QByteArray&) {}
void VanillaData::versionJsonArrived(const QByteArray&) {}
void VanillaData::finishDownload() {}
void VanillaData::cancel() {}
void VanillaData::startDownload() {}

void VanillaData::fetchInfo(int mc)
{
    emit finished(mc, false, tr("This build cannot download files. Choose the game file yourself."));
}

#endif

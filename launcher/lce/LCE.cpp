// SPDX-License-Identifier: GPL-3.0-only
#include "LCE.h"

#include <QBuffer>
#include <QDataStream>
#include <QDateTime>
#include <QPainter>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

#include "Application.h"
#include "BuildConfig.h"
#include "FileSystem.h"
#include "MMCZip.h"

namespace LCE {

const QList<Edition>& editions()
{
    static const QList<Edition> list = {
        { "todd_client", "Todd Client", QObject::tr("Fork of Legacy Revelations with a minimap, key bindings and more options."),
          "https://gitea.theepot.org/goeroesmonk/todd-client/releases/download/b1.1.3/Toddclient.zip",
          "lce_todd" },
        { "cafeberry", "Cafeberry", QObject::tr("Project aiming to faithfully backport TUs, add cross-play and more!"),
          "https://gitea.str1k3r.xyz/cafeberry/cafeberry/releases/download/latest/LCEWindows64.zip", "lce_cafeberry" },
        { "revelations", "Legacy Revelations", QObject::tr("QoL, performance, hardcore mode, & security features for LCE."),
          "https://kowhaifan.net/revelations.zip",
          "lce_revelations" },
        { "legacy_evolved", "neoLegacy", QObject::tr("Backporting newer title updates and Minigames back to LCE"),
          "https://git.neolegacy.dev/neoStudiosLCE/neoLegacy/releases/download/latest/neoLegacyWindows64.zip", "lce_neolegacy" },
        { "refourj", "ReFourJ", QObject::tr("Brings the feel and functionality of the PS4 Edition natively to PC."),
          "https://git.neolegacy.dev/ProjectLCE/Client/releases/download/latest/MinecraftPS4Edition.zip", "lce_refourj" },
        { "legacy_nether_fork", "Hellish Ends", QObject::tr("QoL, random additions, and Nether/End/Aether overhaul (modded build)."),
          "https://github.com/deadvoxelx/ThatModdedRepo/releases/download/nightly/LCEWindows64.zip", "lce_hellishends" },
        { "lostlegacy", "Lost Legacy", QObject::tr("Brings back the feel of the first Xbox 360 version, with extra features."),
          "https://github.com/SailsYT/Lost-LegacyTU0/releases/latest/download/LOSTLEGACY.zip", "lce_lostlegacy" },
        { "moon_edition", "Moon Edition", QObject::tr("Galacticraft LCE port (modded build)."),
          "https://github.com/blazin-blaze/moon-edition/releases/latest/download/moonEditionWindows64.zip", "lce_moonedition" },
        { CustomEditionId, QObject::tr("Custom URL"),
          QObject::tr("Any zip containing Minecraft.Client.exe. GitHub, Gitea and GitLab release links get branches."), "", "lce_custom" },
    };
    return list;
}

const Edition* edition(const QString& id)
{
    for (const auto& e : editions()) {
        if (e.id == id)
            return &e;
    }
    return nullptr;
}

const QList<Server>& defaultServers()
{
    static const QList<Server> list = {
        { "Kowhaifans Clubhouse", "lce.kowhaifan.net", 25565 },
    };
    return list;
}

const QList<Server>& retiredServers()
{
    static const QList<Server> list = {
        { "BluerNetwork", "bluer-network.ddns.net", 25565 },
        { "LapboardMC", "104.168.125.227", 4444 },
    };
    return list;
}

namespace {
// A release download link split around its tag:
//   GitHub / Gitea / Forgejo: <base>/releases/download/<tag>/<file>
//   GitLab:                   <base>/-/releases/<tag>/downloads/<asset path>
struct ReleaseLink {
    bool gitlab = false;
    QString base;  // https://host/owner/repo (GitLab: https://host/group/subgroup/project)
    QString tag;
    QString rest;  // file name (GitHub/Gitea) or asset path (GitLab)
};

std::optional<ReleaseLink> splitReleaseLink(const QString& url)
{
    static const QString gl = "/-/releases/", glDl = "/downloads/", gh = "/releases/download/";
    if (const int i = url.indexOf(gl); i > 0) {
        const int j = url.indexOf(glDl, i + gl.size());
        if (j < 0)
            return std::nullopt;
        ReleaseLink l{ true, url.left(i), url.mid(i + gl.size(), j - i - gl.size()), url.mid(j + glDl.size()) };
        if (l.tag.isEmpty() || l.rest.isEmpty())
            return std::nullopt;
        return l;
    }
    if (const int i = url.indexOf(gh); i > 0) {
        const auto after = url.mid(i + gh.size());
        ReleaseLink l{ false, url.left(i), after.section('/', 0, 0), url.section('/', -1) };
        if (l.tag.isEmpty() || l.rest.isEmpty() || !after.contains('/'))
            return std::nullopt;
        return l;
    }
    return std::nullopt;
}
}  // namespace

bool isReleaseUrl(const QString& url)
{
    return splitReleaseLink(url).has_value();
}

bool isBetaTag(const QString& tag)
{
    return tag.size() > 1 && tag[0].toLower() == 'b' && tag[1].isDigit();
}

QString resolveUrl(const QString& templateUrl, const QString& branch, const BranchInfo* info)
{
    const auto link = splitReleaseLink(templateUrl);
    if (!link)
        return templateUrl;
    const QString stableTag = info ? info->stableTag : QString();
    const QString betaTag = info ? info->betaTag : QString();
    QString tag = branch;
    if (branch.isEmpty() || branch == "Stable")  // no v* releases: the newest beta is what there is
        tag = !stableTag.isEmpty() ? stableTag : !betaTag.isEmpty() ? betaTag : link->tag;
    else if (branch == "Beta")
        tag = !betaTag.isEmpty() ? betaTag : link->tag;
    if (link->gitlab)
        return QString("%1/-/releases/%2/downloads/%3").arg(link->base, tag, link->rest);
    return QString("%1/releases/download/%2/%3").arg(link->base, tag, link->rest);
}

int compareVersions(const QString& a, const QString& b)
{
    // Port of Emerald's compareVersions (JS parseInt semantics).
    auto parts = [](QString v) {
        if (v.startsWith('v') || v.startsWith('b') || v.startsWith('B'))
            v.remove(0, 1);
        return v.split(QRegularExpression("[.-]"));
    };
    static const QRegularExpression leadingInt("^\\d+");
    const auto p1 = parts(a), p2 = parts(b);
    for (int i = 0; i < std::max(p1.size(), p2.size()); i++) {
        const QString x = i < p1.size() ? p1[i] : "0";
        const QString y = i < p2.size() ? p2[i] : "0";
        const auto mx = leadingInt.match(x), my = leadingInt.match(y);
        if (mx.hasMatch() && my.hasMatch()) {
            const auto nx = mx.captured().toLongLong(), ny = my.captured().toLongLong();
            if (nx != ny)
                return nx < ny ? -1 : 1;
        } else if (x != y) {
            return x > y ? 1 : -1;
        }
    }
    return 0;
}

QUrl releasesApiUrl(const QString& templateUrl)
{
    const auto link = splitReleaseLink(templateUrl);
    if (!link)
        return {};
    const QUrl base(link->base);
    const auto path = base.path().mid(1);  // without the leading '/'
    const auto parts = path.split('/', Qt::SkipEmptyParts);
    if (parts.size() < 2)
        return {};
    if (link->gitlab) {
        // GitLab (gitlab.com or self-hosted): projects are addressed by their URL-encoded full path
        return QUrl::fromEncoded(QString("%1://%2/api/v4/projects/%3/releases?per_page=100")
                                     .arg(base.scheme(), base.authority(), QString::fromLatin1(QUrl::toPercentEncoding(path)))
                                     .toLatin1());
    }
    if (base.host() == "github.com")
        return QUrl(QString("https://api.github.com/repos/%1/%2/releases").arg(parts[0], parts[1]));
    return QUrl(QString("%1://%2/api/v1/repos/%3/%4/releases").arg(base.scheme(), base.authority(), parts[0], parts[1]));
}

std::optional<BranchInfo> parseReleases(const QByteArray& json)
{
    QJsonParseError err;
    const auto doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray())
        return std::nullopt;
    QStringList tags;
    for (const auto& v : doc.array()) {
        const auto tag = v.toObject().value("tag_name").toString();
        if (!tag.isEmpty() && !tag.contains("server", Qt::CaseInsensitive))
            tags << tag;
    }
    QStringList vtags, btags;
    for (const auto& t : tags) {
        if (t.startsWith('v'))
            vtags << t;
        else if (isBetaTag(t))
            btags << t;
    }
    const auto byVersion = [](const QString& a, const QString& b) { return compareVersions(a, b) < 0; };
    std::sort(vtags.begin(), vtags.end(), byVersion);
    std::sort(btags.begin(), btags.end(), byVersion);
    BranchInfo info;
    info.stableTag = vtags.isEmpty() ? QString() : vtags.last();
    info.betaTag = btags.isEmpty() ? QString() : btags.last();
    info.branches << "Stable";  // shown as "Beta" when there are only beta releases
    if (!vtags.isEmpty() && !btags.isEmpty())
        info.branches << "Beta";
    for (const auto& t : tags)
        if (!t.startsWith('v') && !isBetaTag(t) && t != "Stable" && t != "Beta")
            info.branches << t;
    return info;
}

static QMutex s_cacheMutex;
static QHash<QString, BranchInfo> s_cache;

std::optional<BranchInfo> cachedBranches(const QString& templateUrl)
{
    QMutexLocker lock(&s_cacheMutex);
    auto it = s_cache.constFind(templateUrl);
    if (it == s_cache.constEnd())
        return std::nullopt;
    return *it;
}

QNetworkRequest makeRequest(const QUrl& url)
{
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, BuildConfig.USER_AGENT);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(30000);
    return req;
}

void fetchBranches(const QString& templateUrl, QObject* context, std::function<void(std::optional<BranchInfo>)> cb, bool refresh)
{
    if (!refresh) {
        if (auto cached = cachedBranches(templateUrl)) {
            cb(cached);
            return;
        }
    }
    const auto api = releasesApiUrl(templateUrl);
    if (!api.isValid()) {
        cb(std::nullopt);
        return;
    }
    auto* reply = APPLICATION->network()->get(makeRequest(api));
    QObject::connect(reply, &QNetworkReply::finished, context, [reply, templateUrl, cb] {
        reply->deleteLater();
        std::optional<BranchInfo> info;
        if (reply->error() == QNetworkReply::NoError)
            info = parseReleases(reply->readAll());
        if (info) {
            QMutexLocker lock(&s_cacheMutex);
            s_cache.insert(templateUrl, *info);
        } else {
            qWarning() << "LCE: could not read releases for" << templateUrl << reply->errorString();
            info = cachedBranches(templateUrl);
        }
        cb(info);
    });
}

const QSet<QString>& keepOnUpdate()
{
    static const QSet<QString> set = [] {
        QSet<QString> s{ "Windows64", "Windows64Media", "uid.dat", "username.txt", "settings.dat", "servers.dat", "servers.txt",
                         "server.properties", "options.txt", "servers.db", "workshop_files.json", "screenshots", TimestampFile,
                         "proton_prefix", "user_playlist" };  // the last one is for songs in Lost Legacy
        for (int i = 0; i <= 10; i++)
            s.insert(QString("profile%1.dat").arg(i));
        return s;
    }();
    return set;
}

const QSet<QString>& userFiles()
{
    static const QSet<QString> set = [] {
        auto s = keepOnUpdate();
        s.remove("Windows64");
        s.remove("Windows64Media");
        return s;
    }();
    return set;
}

static bool moveEntry(const QString& from, const QString& to)
{
    if (QFileInfo(from).isDir()) {
        if (QDir().rename(from, to))
            return true;
        if (!FS::copy(from, to)())
            return false;
        return QDir(from).removeRecursively();
    }
    if (QFile::rename(from, to))
        return true;
    return QFile::copy(from, to) && QFile::remove(from);
}

static QString mergeTree(const QString& src, const QString& dst, bool topLevel)
{
    const auto entries = QDir(src).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const auto& entry : entries) {
        const auto target = FS::PathCombine(dst, entry.fileName());
        const QFileInfo targetInfo(target);
        if (topLevel && userFiles().contains(entry.fileName()) && targetInfo.exists())
            continue;
        if (entry.isDir()) {
            if (targetInfo.isDir()) {
                if (auto err = mergeTree(entry.absoluteFilePath(), target, false); !err.isEmpty())
                    return err;
                continue;
            }
            if (targetInfo.exists())
                QFile::remove(target);
        } else {
            if (targetInfo.isDir())
                QDir(target).removeRecursively();
            else if (targetInfo.exists())
                QFile::remove(target);
        }
        if (!moveEntry(entry.absoluteFilePath(), target))
            return QObject::tr("Could not move %1 into the game folder.").arg(entry.fileName());
    }
    return {};
}

QString installBuild(const QString& gameDir, const QString& zipPath)
{
    QDir game(gameDir);
    if (!game.mkpath("."))
        return QObject::tr("Could not create the game folder %1.").arg(gameDir);

    const auto staging = FS::PathCombine(gameDir, ".staging");
    QDir(staging).removeRecursively();
    QDir().mkpath(staging);
    auto extracted = MMCZip::extractDir(zipPath, staging);
    if (!extracted) {
        QDir(staging).removeRecursively();
        return QObject::tr("Could not extract the game archive: %1").arg(extracted.error());
    }

    // The zip may wrap the game in a folder; use the folder holding the exe.
    QString root = staging;
    if (!QFileInfo::exists(FS::PathCombine(staging, GameExe))) {
        root.clear();
        QDirIterator it(staging, { GameExe }, QDir::Files, QDirIterator::Subdirectories);
        if (it.hasNext())
            root = QFileInfo(it.next()).absolutePath();
    }
    if (root.isEmpty()) {
        QDir(staging).removeRecursively();
        return QObject::tr("%1 was not found in the downloaded archive.").arg(GameExe);
    }
    // The new build is complete: remove the old one but keep saves, settings and account files.
    const auto zipName = QFileInfo(zipPath).fileName();
    for (const auto& entry : game.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
        if (keepOnUpdate().contains(entry.fileName()) || entry.fileName() == zipName || entry.fileName() == ".staging")
            continue;
        if (entry.isDir())
            QDir(entry.absoluteFilePath()).removeRecursively();
        else
            QFile::remove(entry.absoluteFilePath());
    }

    auto err = mergeTree(root, gameDir, true);
    QDir(staging).removeRecursively();
    return err;
}

namespace {
/** Reads the servers in a servers.db into out, up to the first damaged entry. Returns whether all of it could be read. */
bool parseServersDb(const QByteArray& data, QList<Server>& out)
{
    if (data.size() < 12 || !data.startsWith("MCSV"))
        return false;
    QDataStream s(data);
    s.setByteOrder(QDataStream::LittleEndian);
    s.skipRawData(4);
    quint32 version = 0, count = 0;
    s >> version >> count;
    auto readStr = [&s](QString& str) {
        quint16 len = 0;
        s >> len;
        QByteArray buf(len, Qt::Uninitialized);
        if (s.readRawData(buf.data(), len) != len)
            return false;
        str = QString::fromUtf8(buf);
        return s.status() == QDataStream::Ok;
    };
    for (quint32 i = 0; i < count; i++) {
        Server srv;
        if (!readStr(srv.ip))
            return false;
        s >> srv.port;
        if (s.status() != QDataStream::Ok || !readStr(srv.name))
            return false;
        out << srv;
    }
    return version == 1;
}
}  // namespace

std::optional<QList<Server>> readServersDb(const QString& dir)
{
    QFile in(FS::PathCombine(dir, "servers.db"));
    QList<Server> servers;
    if (!in.exists())
        return servers;
    if (!in.open(QIODevice::ReadOnly) || !parseServersDb(in.readAll(), servers))
        return std::nullopt;
    return servers;
}

bool saveServersDb(const QString& dir, const QList<Server>& servers)
{
    QByteArray out;
    QDataStream w(&out, QIODevice::WriteOnly);
    w.setByteOrder(QDataStream::LittleEndian);
    w.writeRawData("MCSV", 4);
    w << quint32(1) << quint32(servers.size());
    for (const auto& srv : servers) {
        const auto ip = srv.ip.toUtf8(), name = srv.name.toUtf8();
        w << quint16(ip.size());
        w.writeRawData(ip.constData(), ip.size());
        w << quint16(srv.port);
        w << quint16(name.size());
        w.writeRawData(name.constData(), name.size());
    }
    QDir().mkpath(dir);
    QSaveFile f(FS::PathCombine(dir, "servers.db"));
    return f.open(QIODevice::WriteOnly) && f.write(out) == out.size() && f.commit();
}

void removeServers(QList<Server>& servers, const QList<Server>& remove)
{
    servers.removeIf([&remove](const Server& srv) {
        return std::any_of(remove.begin(), remove.end(),
                           [&srv](const Server& r) { return r.ip == srv.ip && r.port == srv.port && r.name == srv.name; });
    });
}

bool writeServersDb(const QString& gameDir, const QList<Server>& servers, const QList<Server>& remove)
{
    QList<Server> all;
    QFile in(FS::PathCombine(gameDir, "servers.db"));
    if (in.open(QIODevice::ReadOnly)) {
        parseServersDb(in.readAll(), all);
        in.close();
    }
    removeServers(all, remove);
    all << servers;

    QList<Server> unique;
    QSet<QString> seen;
    for (const auto& srv : all) {
        const auto key = srv.ip + ":" + QString::number(srv.port);
        if (!seen.contains(key)) {
            seen.insert(key);
            unique << srv;
        }
    }
    return saveServersDb(gameDir, unique);
}

GameFeatures gameFeatures(const QString& exePath)
{
    static QHash<QString, std::pair<QDateTime, GameFeatures>> cache;
    const auto modified = QFileInfo(exePath).lastModified();
    const auto cached = cache.constFind(exePath);
    if (cached != cache.constEnd() && cached->first == modified)
        return cached->second;
    GameFeatures features;
    QFile exe(exePath);
    if (!exe.open(QIODevice::ReadOnly))
        return features;
    const auto data = exe.readAll();
    // The option is compared as a wide string; the zeros around it keep it from matching inside another text.
    static const QByteArray ipOption("\0\0-\0i\0p\0\0\0", 10);
    features.servers = data.contains("servers.db");
    features.join = data.contains(ipOption);
    features.worldNames = data.contains("worldname.txt");
    cache.insert(exePath, { modified, features });
    return features;
}

QString uidForUsername(const QString& username)
{
    const auto hash = QCryptographicHash::hash(("MultiLCE-uid:" + username.trimmed()).toUtf8(), QCryptographicHash::Sha256);
    quint64 value = 0;
    for (int i = 0; i < 8; i++)
        value = (value << 8) | static_cast<quint8>(hash.at(i));
    return "0x" + QString("%1").arg(value, 16, 16, QChar('0')).toUpper();
}

bool supportsSlimSkins(const QString& editionId)
{
    return editionId == "legacy_evolved" || editionId == "refourj";
}

QString skinPackPath(const QString& gameDir)
{
    return FS::PathCombine(FS::PathCombine(gameDir, "Windows64Media"), "DLC", "Custom Skins", "Skin.pck");
}

namespace {
struct PckProp {
    QString key;
    QString value;
};
struct PckAsset {
    QString path;
    quint32 type;  // 0 = skin, 1 = cape
    QByteArray data;
    QList<PckProp> props;
};

void writeU32(QDataStream& out, quint32 v)
{
    out << v;
}
void writeUtf16(QDataStream& out, const QString& s)
{
    writeU32(out, static_cast<quint32>(s.size()));
    for (const QChar c : s)
        out << static_cast<quint16>(c.unicode());
    writeU32(out, 0);
}

// Same id Emerald derives from the player name (JavaScript string hash, absolute value, last 8 digits).
QString seededId(const QString& name)
{
    qint32 hash = 0;
    for (const QChar c : name)
        hash = static_cast<qint32>(static_cast<quint32>(hash) * 31u + c.unicode());
    const qint64 absHash = hash < 0 ? -static_cast<qint64>(hash) : hash;
    return QString::number(absHash).rightJustified(8, '0').right(8);
}
}  // namespace

QByteArray buildSkinPck(const QImage& source, bool slim, bool slimSupported, const QString& displayName, const QByteArray& capePng)
{
    if (source.isNull() || source.width() != 64 || (source.height() != 64 && source.height() != 32))
        return {};

    // Games without slim support get the classic 64x32 layout (as Emerald does).
    const int height = slimSupported ? 64 : 32;
    QImage skin(64, height, QImage::Format_ARGB32);
    skin.fill(Qt::transparent);
    {
        QPainter painter(&skin);
        painter.drawImage(0, 0, source);
    }
    QByteArray skinPng;
    {
        QBuffer buffer(&skinPng);
        buffer.open(QIODevice::WriteOnly);
        if (!skin.save(&buffer, "PNG"))
            return {};
    }

    const bool modernHeight = source.height() == 64;
    const QString anim = slim ? (slimSupported ? "0x00080000" : "0x00041800") : (modernHeight ? "0x00040000" : "0x00000000");
    const auto id = seededId(displayName);

    PckAsset skinAsset{ QString("dlcskin%1.png").arg(id), 0, skinPng, {} };
    skinAsset.props << PckProp{ "DISPLAYNAME", displayName } << PckProp{ "GAME_FLAGS", "0x18" } << PckProp{ "FREE", "1" }
                    << PckProp{ "ANIM", anim };
    if (slim && !slimSupported) {
        // thinner arms for games that only know the classic model
        skinAsset.props << PckProp{ "BOX", "ARM0 -2 -2 -2 3 12 4 40 16 0 0 0" } << PckProp{ "BOX", "ARM1 -1 -2 -2 3 12 4 40 16 0 1 0" };
    }
    skinAsset.props << PckProp{ "THEMENAME", BuildConfig.LAUNCHER_DISPLAYNAME } << PckProp{ "CAPEPATH", QString("dlccape%1.png").arg(id) };

    QList<PckAsset> assets{ skinAsset };
    if (!capePng.isEmpty())
        assets << PckAsset{ QString("dlccape%1.png").arg(id), 1, capePng, {} };

    // property table: keys in order of first use
    QStringList keys;
    for (const auto& a : assets)
        for (const auto& p : a.props)
            if (!keys.contains(p.key))
                keys << p.key;

    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setByteOrder(QDataStream::LittleEndian);
    writeU32(s, 3);  // version
    writeU32(s, static_cast<quint32>(keys.size()));
    for (int i = 0; i < keys.size(); i++) {
        writeU32(s, static_cast<quint32>(i));
        writeUtf16(s, keys[i]);
    }
    writeU32(s, static_cast<quint32>(assets.size()));
    for (const auto& a : assets) {
        writeU32(s, static_cast<quint32>(a.data.size()));
        writeU32(s, a.type);
        writeUtf16(s, a.path);
    }
    for (const auto& a : assets) {
        writeU32(s, static_cast<quint32>(a.props.size()));
        for (const auto& p : a.props) {
            writeU32(s, static_cast<quint32>(keys.indexOf(p.key)));
            writeUtf16(s, p.value);
        }
        s.writeRawData(a.data.constData(), static_cast<int>(a.data.size()));
    }
    return out;
}

static QString readSmallFile(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 4096)
        return {};
    return QString::fromUtf8(f.readAll()).trimmed();
}

QString emeraldDataDir()
{
    // Emerald (a Tauri app, identifier com.emerald.legacy) keeps its data in the local app data folder:
    // %LOCALAPPDATA% on Windows, ~/.local/share on Linux, ~/Library/Application Support on macOS.
    for (const auto& base : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        const auto dir = FS::PathCombine(base, "com.emerald.legacy");
        if (QFileInfo(dir).isDir())
            return dir;
    }
    return {};
}

QList<EmeraldProfile> findEmeraldProfiles()
{
    QList<EmeraldProfile> out;
    const auto root = emeraldDataDir();
    if (root.isEmpty())
        return out;

    QString configName;
    {
        QFile f(FS::PathCombine(root, "emerald_legacy_config.json"));
        if (f.open(QIODevice::ReadOnly))
            configName = QJsonDocument::fromJson(f.readAll()).object().value("username").toString().trimmed();
    }

    QDir instances(FS::PathCombine(root, "instances"));
    auto dirs = instances.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    // newest uid.dat first
    std::sort(dirs.begin(), dirs.end(), [](const QFileInfo& a, const QFileInfo& b) {
        return QFileInfo(FS::PathCombine(a.filePath(), "uid.dat")).lastModified() >
               QFileInfo(FS::PathCombine(b.filePath(), "uid.dat")).lastModified();
    });
    QSet<QString> seen;
    for (const auto& dir : dirs) {
        const auto uid = readSmallFile(FS::PathCombine(dir.filePath(), "uid.dat"));
        if (uid.isEmpty() || seen.contains(uid))
            continue;
        seen.insert(uid);
        auto name = configName;
        if (name.isEmpty())
            name = readSmallFile(FS::PathCombine(dir.filePath(), "username.txt"));
        out.append({ name, uid, dir.fileName() });
    }
    return out;
}

static QString pickEmeraldUrl(const QString& text)
{
    // custom editions may hold several links separated by spaces; prefer the one that looks like the download
    QStringList links;
    for (const auto& part : text.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts))
        if (part.startsWith("http://") || part.startsWith("https://"))
            links << part;
    for (const auto& l : links)
        if (l.contains(".zip", Qt::CaseInsensitive) || l.contains("/download", Qt::CaseInsensitive))
            return l;
    return links.isEmpty() ? QString() : links.last();
}

QList<EmeraldInstance> findEmeraldInstances()
{
    QList<EmeraldInstance> out;
    const auto root = emeraldDataDir();
    if (root.isEmpty())
        return out;

    struct Custom {
        QString name, url, path;
    };
    QHash<QString, Custom> customs;
    QStringList customOrder;
    {
        QFile f(FS::PathCombine(root, "emerald_legacy_config.json"));
        if (f.open(QIODevice::ReadOnly)) {
            for (const auto& v : QJsonDocument::fromJson(f.readAll()).object().value("customEditions").toArray()) {
                const auto o = v.toObject();
                const auto id = o.value("id").toString();
                if (id.isEmpty())
                    continue;
                customs.insert(id, { o.value("name").toString().trimmed(), pickEmeraldUrl(o.value("url").toString()),
                                     o.value("path").toString() });
                customOrder << id;
            }
        }
    }
    auto hasGame = [](const QString& dir) { return !dir.isEmpty() && QFileInfo::exists(FS::PathCombine(dir, "Minecraft.Client.exe")); };

    QSet<QString> added;
    QDir instances(FS::PathCombine(root, "instances"));
    for (const auto& dir : instances.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const auto id = dir.fileName();
        if (!hasGame(dir.filePath()))
            continue;
        const auto* e = edition(id);
        if (e && e->id != CustomEditionId) {
            out.append({ e->name, e->id, QString(), dir.filePath() });
        } else {
            const auto c = customs.value(id);
            out.append({ c.name.isEmpty() ? id : c.name, CustomEditionId, c.url, dir.filePath() });
        }
        added.insert(id);
    }
    // custom editions that run from a folder of their own (Emerald's "path" field)
    for (const auto& id : customOrder) {
        const auto c = customs.value(id);
        if (!added.contains(id) && hasGame(c.path))
            out.append({ c.name.isEmpty() ? id : c.name, CustomEditionId, c.url, c.path });
    }
    return out;
}

}  // namespace LCE

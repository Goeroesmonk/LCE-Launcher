// SPDX-License-Identifier: GPL-3.0-only
/*
 *  MultiLCE - Minecraft Legacy Console Edition support
 *
 *  Install, branch and update handling follows Emerald Legacy Launcher:
 *   - builds are zips on GitHub/Gitea release URLs
 *   - branches are the repository's release tags ("Stable" = newest v* tag, "Beta" = newest b* tag)
 *   - the server's Last-Modified header is stored in update_timestamp.txt and an
 *     update is available when a HEAD request returns a different value
 */
#pragma once

#include <QList>
#include <QNetworkRequest>
#include <QSet>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <functional>
#include <optional>

class QObject;

namespace LCE {

inline const QString GameExe = QStringLiteral("Minecraft.Client.exe");
inline const QString TimestampFile = QStringLiteral("update_timestamp.txt");
inline const QString CustomEditionId = QStringLiteral("custom");

struct Edition {
    QString id;
    QString name;
    QString description;
    QString url;
    QString iconKey;
};

const QList<Edition>& editions();
const Edition* edition(const QString& id);

/** In an exported instance: the worlds that the game keeps outside its folder. */
inline const QString ExportedWorldsDir = QStringLiteral("shared-worlds");
inline constexpr quint16 DefaultPort = 25565;

struct Server {
    QString name;
    QString ip;
    quint16 port;
};
const QList<Server>& defaultServers();
/** Servers that MultiLCE up to 1.2.8 added to every instance and no longer does. */
const QList<Server>& retiredServers();

struct BranchInfo {
    QStringList branches;  // "Stable" first, then "Beta" (only when there are both), then other tags
    QString stableTag;     // newest v* tag, may be empty
    QString betaTag;       // newest b* version tag (b1.1.3), may be empty; "Stable" uses it when there is no v* tag
};

bool isReleaseUrl(const QString& url);
/** The download link for a branch: "Stable" and "Beta" become the newest v* / b* release tag. */
QString resolveUrl(const QString& templateUrl, const QString& branch, const BranchInfo* info);
/** True for beta version tags like b1.1.3 (all grouped into one "Beta" choice). */
bool isBetaTag(const QString& tag);
int compareVersions(const QString& a, const QString& b);
QUrl releasesApiUrl(const QString& templateUrl);
std::optional<BranchInfo> parseReleases(const QByteArray& json);

std::optional<BranchInfo> cachedBranches(const QString& templateUrl);
/** Fetches the release tags for a release URL (cached). cb gets nullopt on failure. */
void fetchBranches(const QString& templateUrl, QObject* context, std::function<void(std::optional<BranchInfo>)> cb, bool refresh = false);

QNetworkRequest makeRequest(const QUrl& url);

// Files/folders kept when a build is updated (same list as Emerald).
const QSet<QString>& keepOnUpdate();
// Kept files that new builds never overwrite.
const QSet<QString>& userFiles();

/** Removes an old build (keeping saves/settings), extracts zipPath and merges it in. Returns an error or empty. */
QString installBuild(const QString& gameDir, const QString& zipPath);

/** The servers in a folder's servers.db (none if there is no such file), or nothing if it could not be read completely. */
std::optional<QList<Server>> readServersDb(const QString& dir);
/** Replaces a folder's servers.db (MCSV v1 format used by LCE). */
bool saveServersDb(const QString& dir, const QList<Server>& servers);
/** Takes out the servers that match one in remove exactly (name, ip and port). */
void removeServers(QList<Server>& servers, const QList<Server>& remove);

/** What a build of the game can do, found by looking for the texts it uses in its exe. */
struct GameFeatures {
    bool servers = false;  // keeps a server list in servers.db
    bool join = false;     // joins a server at start with -ip and -port
    bool worldNames = true;  // shows the name in the worldname.txt of a world
};
GameFeatures gameFeatures(const QString& exePath);

/** Merges servers into servers.db (MCSV v1 format used by LCE), deduplicated by ip:port.
 *  Entries that match one in remove exactly (name, ip and port) are taken out. */
bool writeServersDb(const QString& gameDir, const QList<Server>& servers, const QList<Server>& remove = {});

/** The UID for a username: always the same for the same name (SHA-256 based, Emerald's 0x + 16 hex digits format). */
QString uidForUsername(const QString& username);

/** Editions whose game supports 64x64 slim (Alex) skins natively. */
bool supportsSlimSkins(const QString& editionId);
/** Where the game looks for the custom skin pack. */
QString skinPackPath(const QString& gameDir);
/**
 * Builds a Skin.pck (PCK v3, little endian) holding one skin and an optional cape, in the same layout
 * LCE Emerald Launcher writes, so the skin shows up in-game under "Custom Skins". Returns empty on error.
 */
QByteArray buildSkinPck(const QImage& skin, bool slim, bool slimSupported, const QString& displayName, const QByteArray& capePng);

/** A player identity found in an LCE Emerald Launcher install. */
struct EmeraldProfile {
    QString username;  // from emerald_legacy_config.json (or the instance's username.txt)
    QString uid;       // from the instance's uid.dat
    QString instance;  // Emerald instance folder name
};
/** Emerald's data folder (for example %LOCALAPPDATA%\com.emerald.legacy), or empty if Emerald is not installed. */
QString emeraldDataDir();
/** UIDs used by Emerald instances, newest first, one entry per distinct UID. */
QList<EmeraldProfile> findEmeraldProfiles();

/** A game installed by LCE Emerald Launcher (one of its editions or a custom one). */
struct EmeraldInstance {
    QString name;       // Emerald's name for it ("neoLegacy", or the custom edition's name)
    QString editionId;  // our edition id, or CustomEditionId
    QString url;        // download link for custom editions (empty if unknown)
    QString gameDir;    // folder holding Minecraft.Client.exe
};
/** Emerald's installed games: its instances folder plus custom editions that point at a local folder. */
QList<EmeraldInstance> findEmeraldInstances();

}  // namespace LCE

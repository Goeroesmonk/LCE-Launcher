// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDateTime>
#include <QFile>
#include <QFutureWatcher>
#include <QHash>
#include <QPointer>
#include <QStringList>

#include "InstanceTask.h"
#include "tasks/Task.h"

class QNetworkReply;
class QTimer;
class LCEInstance;

/**
 * Downloads a build zip (retrying like Emerald) and installs it into gameDir,
 * keeping saves, settings and account files. Stores the server's Last-Modified
 * header in update_timestamp.txt for later update checks.
 * With a local zip it only installs (and clears the timestamp).
 */
class LCEInstallTask : public Task {
    Q_OBJECT
   public:
    LCEInstallTask(QString gameDir, QString templateUrl, QString branch, QString localZip = {});
    /** Whether a download behind a browser check is opened in the user's browser (default), or fails. */
    void setBrowserFallback(bool enabled) { m_browserFallback = enabled; }
    /** The date of the installed build: if the server still has that one, nothing is downloaded and upToDate() is set. */
    void setInstalledStamp(const QString& stamp) { m_installedStamp = stamp; }
    bool upToDate() const { return m_upToDate; }
    bool canAbort() const override { return true; }

   protected:
    void executeTask() override;

   public slots:
    bool abort() override;

   private:
    void startDownload();
    void downloadFinished();
    void install(const QString& zip, bool removeZip);
    void startBrowserDownload();
    void pollDownloads();

    QString m_gameDir;
    QString m_templateUrl;
    QString m_branch;
    QString m_localZip;
    QString m_url;
    QString m_zipPath;
    QString m_lastModified;
    QString m_installedStamp;
    bool m_upToDate = false;
    QFile m_file;
    QPointer<QNetworkReply> m_reply;
    QString m_fatalError;
    bool m_blockedByCheck = false;
    bool m_browserFallback = true;
    // browser fallback: the user's browser downloads the zip; we pick it up from the Downloads folder
    QTimer* m_pollTimer = nullptr;
    QDateTime m_browserStart;
    QString m_browserZip;
    QHash<QString, qint64> m_seenSizes;
    int m_attempt = 0;
    bool m_aborted = false;
    QFutureWatcher<QString> m_watcher;
};

/** Checks installed LCE instances for new builds; sets BaseInstance::hasUpdateAvailable. */
class LCEUpdateCheckTask : public Task {
    Q_OBJECT
   public:
    explicit LCEUpdateCheckTask(QList<LCEInstance*> instances);
    QStringList updatedNames() const { return m_updated; }
    QStringList errors() const { return m_errors; }

   protected:
    void executeTask() override;

   private:
    void next();
    void check(const QString& id, const QString& url, const QString& localStamp);

    QStringList m_ids;
    int m_index = 0;
    QStringList m_updated;
    QStringList m_errors;
};

/** New Instance dialog task: creates an LCE instance and downloads its game files. */
class LCECreationTask final : public InstanceTask {
    Q_OBJECT
   public:
    LCECreationTask(QString editionId, QString branch, QString customUrl) : m_edition(editionId), m_branch(branch), m_customUrl(customUrl) {}

   protected:
    void executeTask() override;

   public slots:
    bool abort() override;

   private:
    QString m_edition;
    QString m_branch;
    QString m_customUrl;
    Task::Ptr m_install;
};

/** Copies a game installed by LCE Emerald Launcher into a new LCE instance (Emerald keeps its own copy). */
class LCEImportTask final : public InstanceTask {
    Q_OBJECT
   public:
    LCEImportTask(QString editionId, QString url, QString sourceDir)
        : m_edition(std::move(editionId)), m_url(std::move(url)), m_source(std::move(sourceDir))
    {}

   protected:
    void executeTask() override;

   private:
    QString m_edition;
    QString m_url;
    QString m_source;
    QFutureWatcher<bool> m_copy;
};

namespace LCE {
/** Finishes an instance that was unpacked from an exported zip. Empty on success, otherwise what went wrong. */
QString finishImport(SettingsObject* globalSettings, const QString& instanceRoot);
/**
 * Offers to import LCE Emerald Launcher's games (its editions and custom ones) as instances.
 * With firstStart it asks only once, the first time the launcher starts.
 */
void offerEmeraldImport(QWidget* parent, bool firstStart);
/**
 * Offers to copy themes, cat packs and icon packs from MultiMC and its forks (Prism Launcher, PolyMC, ...).
 * With firstStart it asks only once, the first time the launcher starts.
 */
void offerLauncherThemeImport(QWidget* parent, bool firstStart);
/**
 * Shows a progress dialog while installing/updating an instance. Returns true on success.
 * If the installed build is still the current one it only says so, unless reinstall is set.
 */
bool installWithDialog(QWidget* parent, LCEInstance* inst, const QString& localZip = {}, bool reinstall = false);
/** Runs an update check for all LCE instances in the background; reports to the status bar of parent if given. */
void checkForUpdates(QWidget* parent, bool explicitCheck);
QList<LCEInstance*> allInstances();
}  // namespace LCE

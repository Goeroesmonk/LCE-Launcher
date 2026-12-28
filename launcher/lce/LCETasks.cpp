// SPDX-License-Identifier: GPL-3.0-only
#include "LCETasks.h"

#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QVBoxLayout>
#include <QDir>
#include <QStandardPaths>
#include <QFileInfo>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <QtConcurrent>

#include "Application.h"
#include "settings/SettingsObject.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "icons/IconList.h"
#include "ui/themes/ThemeManager.h"
#include "lce/LCE.h"
#include "lce/LCEInstance.h"
#include "lce/LCEWorlds.h"
#include "settings/INISettingsObject.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/ProgressDialog.h"

// ---------------------------------------------------------------------------
// LCEInstallTask
// ---------------------------------------------------------------------------
LCEInstallTask::LCEInstallTask(QString gameDir, QString templateUrl, QString branch, QString localZip)
    : m_gameDir(std::move(gameDir)), m_templateUrl(std::move(templateUrl)), m_branch(std::move(branch)), m_localZip(std::move(localZip))
{
    connect(&m_watcher, &QFutureWatcher<QString>::finished, this, [this] {
        const auto err = m_watcher.result();
        if (!err.isEmpty()) {
            emitFailed(err);
            return;
        }
        const auto stamp = FS::PathCombine(m_gameDir, LCE::TimestampFile);
        if (m_localZip.isEmpty() && !m_lastModified.isEmpty()) {
            QFile f(stamp);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                f.write(m_lastModified.toUtf8());
        } else {
            QFile::remove(stamp);
        }
        // the browser-downloaded zip is installed now; take it out of Downloads (into the Recycle Bin)
        if (!m_browserZip.isEmpty() && !QFile::moveToTrash(m_browserZip))
            QFile::remove(m_browserZip);
        emitSucceeded();
    });
}

void LCEInstallTask::executeTask()
{
    if (!m_localZip.isEmpty()) {
        install(m_localZip, false);
        return;
    }
    if (m_templateUrl.isEmpty()) {
        emitFailed(tr("This instance has no download URL."));
        return;
    }
    setStatus(tr("Looking up the latest build..."));
    LCE::fetchBranches(m_templateUrl, this, [this](std::optional<LCE::BranchInfo> info) {
        if (m_aborted)
            return;
        m_url = LCE::resolveUrl(m_templateUrl, m_branch, info ? &*info : nullptr);
        startDownload();
    }, true);  // a release list from earlier could miss a new build
}

void LCEInstallTask::startDownload()
{
    m_attempt++;
    m_fatalError.clear();
    QDir().mkpath(m_gameDir);
    m_zipPath = FS::PathCombine(m_gameDir, "lce_download.zip");
    m_file.setFileName(m_zipPath);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emitFailed(tr("Could not write %1").arg(m_zipPath));
        return;
    }
    setStatus(tr("Downloading %1").arg(m_url.section('/', -1)));
    setDetails(m_url);
    m_reply = APPLICATION->network()->get(LCE::makeRequest(QUrl(m_url)));
    m_reply->setReadBufferSize(0);
    connect(m_reply, &QNetworkReply::metaDataChanged, this, [this] {
        if (!m_reply)
            return;
        const auto type = m_reply->header(QNetworkRequest::ContentTypeHeader).toString();
        const auto status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 200 && type.contains("text/html", Qt::CaseInsensitive)) {
            m_blockedByCheck = true;
            m_reply->abort();
        } else if (status == 200 && !m_installedStamp.isEmpty() &&
                   QString::fromUtf8(m_reply->rawHeader("Last-Modified")).trimmed() == m_installedStamp) {
            m_upToDate = true;
            m_reply->abort();
        }
    });
    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        if (m_reply)
            m_file.write(m_reply->readAll());
    });
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        setProgress(got, total > 0 ? total : 0);
        if (total > 0)
            setStatus(tr("Downloading %1 (%2 / %3 MiB)")
                          .arg(m_url.section('/', -1))
                          .arg(got / 1048576.0, 0, 'f', 1)
                          .arg(total / 1048576.0, 0, 'f', 1));
    });
    connect(m_reply, &QNetworkReply::finished, this, &LCEInstallTask::downloadFinished);
}

void LCEInstallTask::downloadFinished()
{
    auto* reply = m_reply.data();
    if (!reply)
        return;
    reply->deleteLater();
    m_file.write(reply->readAll());
    m_file.close();

    if (m_aborted) {
        QFile::remove(m_zipPath);
        return;
    }
    if (m_upToDate) {
        QFile::remove(m_zipPath);
        emitSucceeded();
        return;
    }
    if (m_blockedByCheck) {
        QFile::remove(m_zipPath);
        if (m_browserFallback)
            startBrowserDownload();
        else
            emitFailed(tr("The server needs a browser check. Use \"Update Game\" to update."));
        return;
    }
    if (!m_fatalError.isEmpty()) {
        QFile::remove(m_zipPath);
        emitFailed(m_fatalError);
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        QFile::remove(m_zipPath);
        if (m_attempt < 3) {
            const int delay = 1000 << (m_attempt - 1);
            setStatus(tr("Download failed, retrying (%1/3)...").arg(m_attempt + 1));
            QTimer::singleShot(delay, this, [this] {
                if (!m_aborted)
                    startDownload();
            });
            return;
        }
        emitFailed(tr("Download failed after 3 attempts: %1").arg(reply->errorString()));
        return;
    }
    m_lastModified = QString::fromUtf8(reply->rawHeader("Last-Modified")).trimmed();
    install(m_zipPath, true);
}

void LCEInstallTask::install(const QString& zip, bool removeZip)
{
    setStatus(tr("Installing game files..."));
    setProgress(0, 0);
    setAbortable(false);
    const auto gameDir = m_gameDir;
    m_watcher.setFuture(QtConcurrent::run([gameDir, zip, removeZip] {
        auto err = LCE::installBuild(gameDir, zip);
        if (removeZip)
            QFile::remove(zip);
        return err;
    }));
}

void LCEInstallTask::startBrowserDownload()
{
    // The server only serves the file to a real browser (it shows a browser check first). Let the user's browser
    // pass the check and download it, then pick the zip up from the Downloads folder.
    m_browserStart = QDateTime::currentDateTime().addSecs(-5);
    m_seenSizes.clear();
    setStatus(tr("This server needs a browser check, so the download was opened in your browser.\n"
                 "When it finishes it is installed from your Downloads folder automatically. "
                 "Press Cancel (or Skip) if you don't want to download it now."));
    setDetails(m_url);
    setProgress(0, 0);
    QDesktopServices::openUrl(QUrl(m_url));
    if (!m_pollTimer) {
        m_pollTimer = new QTimer(this);
        m_pollTimer->setInterval(1000);
        connect(m_pollTimer, &QTimer::timeout, this, &LCEInstallTask::pollDownloads);
    }
    m_pollTimer->start();
}

void LCEInstallTask::pollDownloads()
{
    QDir dir(APPLICATION->settings()->get("DownloadsDir").toString());
    if (!dir.exists())
        dir.setPath(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    // Match the file name from the link (browsers may add " (1)"); if the link has no .zip name, accept any new zip.
    const QFileInfo urlFile(QUrl(m_url).path());
    const auto expected = urlFile.suffix().compare("zip", Qt::CaseInsensitive) == 0 ? urlFile.completeBaseName() : QString();
    for (const auto& fi : dir.entryInfoList({ "*.zip" }, QDir::Files, QDir::Time)) {
        if (fi.lastModified() < m_browserStart)
            break;  // sorted newest first
        // browsers may add " (1)" to the name; any brand-new zip is accepted if the name is unknown
        if (!expected.isEmpty() && !fi.completeBaseName().startsWith(expected, Qt::CaseInsensitive))
            continue;
        // Firefox keeps a .part file next to the zip while downloading; Chrome/Edge rename when done
        if (QFile::exists(fi.absoluteFilePath() + ".part") || fi.size() <= 0)
            continue;
        // wait until the size stops changing
        const auto path = fi.absoluteFilePath();
        const auto last = m_seenSizes.value(path, -1);
        m_seenSizes[path] = fi.size();
        if (last != fi.size())
            continue;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly) || f.read(2) != "PK")
            continue;  // not a zip (yet)
        f.close();
        m_pollTimer->stop();
        m_browserZip = path;
        setDetails(path);
        install(path, false);
        return;
    }
}

bool LCEInstallTask::abort()
{
    if (!canAbort() || m_watcher.isRunning())
        return false;
    if (m_pollTimer)
        m_pollTimer->stop();
    m_aborted = true;
    if (m_reply)
        m_reply->abort();
    emitAborted();
    return true;
}

// ---------------------------------------------------------------------------
// LCEUpdateCheckTask
// ---------------------------------------------------------------------------
LCEUpdateCheckTask::LCEUpdateCheckTask(QList<LCEInstance*> instances)
{
    for (auto* inst : instances)
        if (inst && inst->isInstalled())
            m_ids << inst->id();
}

void LCEUpdateCheckTask::executeTask()
{
    setStatus(tr("Checking for game updates..."));
    next();
}

static LCEInstance* findLCE(const QString& id)
{
    return dynamic_cast<LCEInstance*>(APPLICATION->instances()->getInstanceById(id));
}

void LCEUpdateCheckTask::next()
{
    if (m_index >= m_ids.size()) {
        emitSucceeded();
        return;
    }
    setProgress(m_index, m_ids.size());
    const auto id = m_ids.at(m_index++);
    auto* inst = findLCE(id);
    if (!inst || inst->templateUrl().isEmpty()) {
        next();
        return;
    }
    const auto tmpl = inst->templateUrl();
    const auto branch = inst->branch();
    const auto stamp = inst->buildTimestamp();
    LCE::fetchBranches(tmpl, this, [this, id, tmpl, branch, stamp](std::optional<LCE::BranchInfo> info) {
        check(id, LCE::resolveUrl(tmpl, branch, info ? &*info : nullptr), stamp);
    });
}

void LCEUpdateCheckTask::check(const QString& id, const QString& url, const QString& localStamp)
{
    qDebug() << "LCE: checking" << id << "for updates at" << url;
    // Same rule as Emerald: no stored timestamp means "update", otherwise compare Last-Modified.
    if (localStamp.isEmpty()) {
        if (auto* inst = findLCE(id)) {
            inst->setUpdateAvailable(true);
            m_updated << inst->name();
        }
        next();
        return;
    }
    auto* reply = APPLICATION->network()->head(LCE::makeRequest(QUrl(url)));
    connect(reply, &QNetworkReply::finished, this, [this, reply, id, localStamp] {
        reply->deleteLater();
        auto* inst = findLCE(id);
        if (inst) {
            if (reply->error() != QNetworkReply::NoError) {
                m_errors << QString("%1: %2").arg(inst->name(), reply->errorString());
            } else {
                const auto remote = QString::fromUtf8(reply->rawHeader("Last-Modified")).trimmed();
                const bool update = !remote.isEmpty() && remote != localStamp;
                inst->setUpdateAvailable(update);
                if (update)
                    m_updated << inst->name();
            }
        }
        next();
    });
}

// ---------------------------------------------------------------------------
// LCECreationTask
// ---------------------------------------------------------------------------
void LCECreationTask::executeTask()
{
    setStatus(tr("Creating instance"));
    const auto* e = LCE::edition(m_edition);
    {
        LCEInstance inst(m_globalSettings, std::make_unique<INISettingsObject>(FS::PathCombine(m_stagingPath, "instance.cfg")),
                         m_stagingPath);
        SettingsObject::Lock lock(inst.settings());
        inst.settings()->set("InstanceType", LCEInstance::TypeName);
        inst.settings()->set("LCEEdition", m_edition);
        inst.settings()->set("LCEBranch", m_branch);
        if (m_edition == LCE::CustomEditionId)
            inst.settings()->set("LCEUrl", m_customUrl);
        inst.setName(name());
        inst.setIconKey(m_instIcon == "default" && e ? e->iconKey : m_instIcon);
    }

    const auto tmpl = (!e || e->id == LCE::CustomEditionId) ? m_customUrl : e->url;
    m_install = makeShared<LCEInstallTask>(FS::PathCombine(m_stagingPath, "game"), tmpl, m_branch);
    setAbortable(true);
    setAbortButtonText(tr("Skip"));
    connect(m_install.get(), &Task::status, this, &Task::setStatus);
    connect(m_install.get(), &Task::details, this, &Task::setDetails);
    connect(m_install.get(), &Task::progress, this, &Task::setProgress);
    connect(m_install.get(), &Task::finished, this, [this] {
        if (!isRunning())
            return;
        if (!m_install->wasSuccessful() && m_install->getState() != Task::State::AbortedByUser) {
            CustomMessageBox::selectable(QApplication::activeWindow(), tr("Game download failed"),
                                         tr("The instance was created, but the game could not be installed:\n\n%1\n\n"
                                            "You can retry from the instance's Version page.")
                                             .arg(m_install->failReason()),
                                         QMessageBox::Warning)
                ->exec();
        }
        emitSucceeded();
    });
    m_install->start();
}

// ---------------------------------------------------------------------------
// LCEImportTask
// ---------------------------------------------------------------------------
void LCEImportTask::executeTask()
{
    setStatus(tr("Creating instance"));
    {
        LCEInstance inst(m_globalSettings, std::make_unique<INISettingsObject>(FS::PathCombine(m_stagingPath, "instance.cfg")),
                         m_stagingPath);
        SettingsObject::Lock lock(inst.settings());
        inst.settings()->set("InstanceType", LCEInstance::TypeName);
        inst.settings()->set("LCEEdition", m_edition);
        inst.settings()->set("LCEBranch", "Stable");
        if (m_edition == LCE::CustomEditionId)
            inst.settings()->set("LCEUrl", m_url);
        inst.setName(name());
        inst.setIconKey(m_instIcon);
    }
    setStatus(tr("Copying the game from LCE Emerald Launcher..."));
    setDetails(m_source);
    setProgress(0, 0);
    connect(&m_copy, &QFutureWatcher<bool>::finished, this, [this] {
        if (m_copy.result())
            emitSucceeded();
        else
            emitFailed(tr("Could not copy %1").arg(m_source));
    });
    const auto src = m_source;
    const auto dst = FS::PathCombine(m_stagingPath, "game");
    m_copy.setFuture(QtConcurrent::run([src, dst] { return bool(FS::copy(src, dst)()); }));
}

bool LCECreationTask::abort()
{
    // "Skip": keep the instance, stop downloading.
    if (m_install && m_install->isRunning())
        return m_install->abort();
    return InstanceTask::abort();
}

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
namespace {
QByteArray fileHash(const QString& path)
{
    QFile f(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return f.open(QIODevice::ReadOnly) && hash.addData(&f) ? hash.result() : QByteArray();
}

bool sameWorld(const QString& a, const QString& b)
{
    const auto files = QDir(a).entryList(QDir::Files | QDir::Hidden, QDir::Name);
    if (files != QDir(b).entryList(QDir::Files | QDir::Hidden, QDir::Name))
        return false;
    return std::all_of(files.begin(), files.end(), [&](const QString& name) {
        const auto hash = fileHash(QDir(a).filePath(name));
        return !hash.isEmpty() && hash == fileHash(QDir(b).filePath(name));
    });
}
}  // namespace

namespace LCE {

QString finishImport(SettingsObject* globalSettings, const QString& instanceRoot)
{
    LCEInstance inst(globalSettings, std::make_unique<INISettingsObject>(FS::PathCombine(instanceRoot, "instance.cfg")), instanceRoot);
    // The zip has the game itself, and the shortcuts belong to the instance that was exported.
    inst.settings()->set("LCEGameDir", "");
    inst.setShortcuts({});

    const auto exported = FS::PathCombine(instanceRoot, ExportedWorldsDir);
    const auto worlds = inst.worldsFolder();
    for (const auto& world : QDir(exported).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        // These worlds are shared by all instances: only add, never replace one that was played since.
        const auto present = QDir(worlds).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        if (std::any_of(present.begin(), present.end(),
                        [&](const QFileInfo& other) { return sameWorld(world.absoluteFilePath(), other.absoluteFilePath()); }))
            continue;
        auto target = QDir(worlds).filePath(world.fileName());
        if (QFileInfo::exists(target))
            target = newWorldDir(worlds);
        if (!FS::ensureFolderPathExists(worlds) || !FS::move(world.absoluteFilePath(), target))
            return QObject::tr("Could not put back the world %1 in %2").arg(world.fileName(), QDir::toNativeSeparators(worlds));
    }
    QDir(exported).removeRecursively();
    return {};
}

QList<LCEInstance*> allInstances()
{
    QList<LCEInstance*> out;
    auto* list = APPLICATION->instances();
    for (int i = 0; i < list->count(); i++)
        if (auto* inst = dynamic_cast<LCEInstance*>(list->at(i)))
            out << inst;
    return out;
}

void offerEmeraldImport(QWidget* parent, bool firstStart)
{
    auto settings = APPLICATION->settings();
    if (!settings->contains("LCEEmeraldImportOffered"))
        settings->registerSetting("LCEEmeraldImportOffered", false);
    if (firstStart) {
        // only on a brand-new install; updating MultiLCE (or LCE Launcher) never asks
        if (!APPLICATION->isNewInstall() || settings->get("LCEEmeraldImportOffered").toBool())
            return;
        settings->set("LCEEmeraldImportOffered", true);  // ask only once
    }

    const auto games = findEmeraldInstances();
    if (games.isEmpty()) {
        if (!firstStart)
            QMessageBox::information(parent, QObject::tr("Import from LCE Emerald Launcher"),
                                     QObject::tr("No games installed by LCE Emerald Launcher were found."));
        return;
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Import from LCE Emerald Launcher"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QLabel(QObject::tr("LCE Emerald Launcher has these games installed. Import them as instances?\n"
                                        "Game files, worlds and settings are copied; Emerald keeps its own copy."),
                            &dialog);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto* list = new QListWidget(&dialog);
    for (const auto& g : games) {
        const auto* e = edition(g.editionId);
        auto* item = new QListWidgetItem(APPLICATION->icons()->getIcon(e ? e->iconKey : "lce_custom"),
                                         g.editionId == CustomEditionId ? QObject::tr("%1 (custom)").arg(g.name) : g.name, list);
        item->setToolTip(g.gameDir);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
    }
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(&dialog);
    buttons->addButton(QObject::tr("Import"), QDialogButtonBox::AcceptRole);
    buttons->addButton(firstStart ? QObject::tr("Not now") : QObject::tr("Cancel"), QDialogButtonBox::RejectRole);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(460, 340);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QStringList failed;
    for (int i = 0; i < games.size(); i++) {
        if (list->item(i)->checkState() != Qt::Checked)
            continue;
        const auto& g = games.at(i);
        const auto* e = edition(g.editionId);
        auto* raw = new LCEImportTask(g.editionId, g.url, g.gameDir);
        raw->setName(g.name);
        raw->setIcon(e ? e->iconKey : "lce_custom");
        unique_qobject_ptr<Task> task(APPLICATION->instances()->wrapInstanceTask(raw));
        ProgressDialog progress(parent);
        progress.execWithTask(task.get());
        if (!task->wasSuccessful())
            failed << QString("%1: %2").arg(g.name, task->failReason());
    }
    if (!failed.isEmpty())
        QMessageBox::warning(parent, QObject::tr("Import from LCE Emerald Launcher"),
                             QObject::tr("Some games could not be imported:\n\n%1").arg(failed.join('\n')));
}

void offerLauncherThemeImport(QWidget* parent, bool firstStart)
{
    auto settings = APPLICATION->settings();
    if (!settings->contains("LCEThemeImportOffered"))
        settings->registerSetting("LCEThemeImportOffered", false);
    if (firstStart) {
        // only on a brand-new install; updating MultiLCE (or LCE Launcher) never asks
        if (!APPLICATION->isNewInstall() || settings->get("LCEThemeImportOffered").toBool())
            return;
        settings->set("LCEThemeImportOffered", true);  // ask only once
    }

    // MultiMC and the launchers forked from it keep these in the same folders of their data directory
    const auto appData = FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../..");
    const QList<QPair<QString, QString>> launchers = {
        { "PrismLauncher", "Prism Launcher" }, { "PolyMC", "PolyMC" },           { "multimc", "MultiMC" },
        { "FjordLauncher", "Fjord Launcher" }, { "ElyPrismLauncher", "ElyPrism" }, { "ShatteredPrism", "Shattered Prism" },
    };
    const QList<QPair<QString, QString>> kinds = {
        { "themes", QObject::tr("theme") }, { "catpacks", QObject::tr("cat pack") }, { "iconthemes", QObject::tr("icon pack") },
    };
    struct Item {
        QString source, folder, label;
    };
    QList<Item> items;
    QSet<QString> seen;
    for (const auto& [dirName, launcherName] : launchers) {
        const auto root = QDir::cleanPath(FS::PathCombine(appData, dirName));
        if (!QFileInfo(root).isDir() || QDir(root) == QDir::current())
            continue;
        for (const auto& [folder, kindName] : kinds) {
            for (const auto& entry : QDir(FS::PathCombine(root, folder)).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)) {
                const auto key = folder + "/" + entry.fileName().toLower();
                if (seen.contains(key) || QFileInfo::exists(FS::PathCombine(folder, entry.fileName())) ||
                    entry.fileName().compare("Thumbs.db", Qt::CaseInsensitive) == 0)
                    continue;
                seen.insert(key);
                items.append({ entry.filePath(), folder,
                               QObject::tr("%1 (%2, from %3)").arg(entry.fileName(), kindName, launcherName) });
            }
        }
    }
    if (items.isEmpty()) {
        if (!firstStart)
            QMessageBox::information(parent, QObject::tr("Import themes"),
                                     QObject::tr("No new themes, cat packs or icon packs were found in MultiMC or its forks."));
        return;
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Import themes"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QLabel(QObject::tr("These themes, cat packs and icon packs were found in other launchers. Copy them to MultiLCE?"),
                            &dialog);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto* list = new QListWidget(&dialog);
    for (const auto& i : items) {
        auto* item = new QListWidgetItem(i.label, list);
        item->setToolTip(i.source);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
    }
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(&dialog);
    buttons->addButton(QObject::tr("Import"), QDialogButtonBox::AcceptRole);
    buttons->addButton(firstStart ? QObject::tr("Not now") : QObject::tr("Cancel"), QDialogButtonBox::RejectRole);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(460, 300);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QStringList failed;
    for (int i = 0; i < items.size(); i++) {
        if (list->item(i)->checkState() != Qt::Checked)
            continue;
        const auto& it = items.at(i);
        QDir().mkpath(it.folder);
        const auto dst = FS::PathCombine(it.folder, QFileInfo(it.source).fileName());
        const bool ok = QFileInfo(it.source).isDir() ? bool(FS::copy(it.source, dst)()) : QFile::copy(it.source, dst);
        if (!ok)
            failed << it.label;
    }
    APPLICATION->themeManager()->refresh();
    if (!failed.isEmpty())
        QMessageBox::warning(parent, QObject::tr("Import themes"),
                             QObject::tr("Could not copy:\n\n%1").arg(failed.join('\n')));
}

static bool runInstallTask(QWidget* parent, LCEInstance* inst, LCEInstallTask& task)
{
    ProgressDialog dialog(parent);
    dialog.showSkipButton(QObject::tr("Cancel"));
    dialog.execWithTask(&task);
    if (task.wasSuccessful()) {
        inst->setUpdateAvailable(false);
        emit inst->propertiesChanged();
        return true;
    }
    if (task.getState() == Task::State::Failed) {
        CustomMessageBox::selectable(parent, QObject::tr("Install failed"),
                                     QObject::tr("Could not install %1:\n\n%2").arg(inst->name(), task.failReason()), QMessageBox::Critical)
            ->exec();
    }
    return false;
}

bool installWithDialog(QWidget* parent, LCEInstance* inst, const QString& localZip, bool reinstall)
{
    if (!inst)
        return false;
    if (inst->isRunning()) {
        QMessageBox::information(parent, QObject::tr("Install"), QObject::tr("Close the game before updating it."));
        return false;
    }
    if (!reinstall && localZip.isEmpty() && inst->isInstalled() && !inst->buildTimestamp().isEmpty()) {
        LCEInstallTask task(inst->gameRoot(), inst->templateUrl(), inst->branch());
        task.setInstalledStamp(inst->buildTimestamp());
        if (!runInstallTask(parent, inst, task))
            return false;
        if (!task.upToDate())
            return true;
        QMessageBox::information(parent, QObject::tr("No Update Available"),
                                 QObject::tr("There is no new version of %1 available.").arg(inst->name()));
        return true;
    }
    LCEInstallTask task(inst->gameRoot(), inst->templateUrl(), inst->branch(), localZip);
    return runInstallTask(parent, inst, task);
}

void checkForUpdates(QWidget* parent, bool explicitCheck)
{
    auto instances = allInstances();
    auto* task = new LCEUpdateCheckTask(instances);
    QPointer<QWidget> guard(parent);
    QObject::connect(task, &Task::finished, task, [task, guard, explicitCheck] {
        task->deleteLater();
        if (!explicitCheck || !guard)
            return;
        const auto updated = task->updatedNames();
        QString msg = updated.isEmpty() ? QObject::tr("All LCE instances are up to date.")
                                        : QObject::tr("Updates are available for: %1\n\nSelect an instance and use \"Update Game\".")
                                              .arg(updated.join(", "));
        if (!task->errors().isEmpty())
            msg += "\n\n" + QObject::tr("Some checks failed:") + "\n" + task->errors().join("\n");
        QMessageBox::information(guard, QObject::tr("Game Updates"), msg);
    });
    task->start();
}

}  // namespace LCE

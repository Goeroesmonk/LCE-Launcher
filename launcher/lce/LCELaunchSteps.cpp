// SPDX-License-Identifier: GPL-3.0-only
#include "LCELaunchSteps.h"
#include <QRegularExpression>
#include <QFileInfo>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QStandardPaths>

#include "Application.h"
#include "FileSystem.h"
#include "launch/LaunchTask.h"
#include "settings/SettingsObject.h"
#include "lce/LCE.h"
#include "lce/LCEInstance.h"
#include "lce/LCETasks.h"

static bool writeFile(const QString& path, const QByteArray& data)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size();
}

void LCEAutoUpdate::executeTask()
{
    auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance());
    if (!inst || !inst->isInstalled() || inst->templateUrl().isEmpty()) {
        emitSucceeded();
        return;
    }
    emit logLine(tr("Checking for a new build..."), MessageLevel::Launcher);
    setStatus(tr("Checking for a new build..."));
    m_checking = true;
    // don't keep the player waiting for a server that doesn't answer
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] { endCheck(false, tr("the server did not answer in time")); });
    m_timeout.start(15000);

    const auto tmpl = inst->templateUrl();
    const auto branch = inst->branch();
    // read the releases again: the launcher may have been open for days
    LCE::fetchBranches(
        tmpl, this,
        [this, tmpl, branch](std::optional<LCE::BranchInfo> info) {
            if (m_checking)
                checkBuild(LCE::resolveUrl(tmpl, branch, info ? &*info : nullptr));
        },
        true);
}

void LCEAutoUpdate::checkBuild(const QString& url)
{
    m_reply = APPLICATION->network()->head(LCE::makeRequest(QUrl(url)));
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply.data()] {
        reply->deleteLater();
        if (!m_checking)
            return;
        auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance());
        if (reply->error() != QNetworkReply::NoError) {
            endCheck(false, reply->errorString());
            return;
        }
        // Without a date there is no way to tell builds apart, and updating anyway would download the game on every launch.
        // A web page instead of a zip is a browser check, which needs the user.
        const auto remote = QString::fromUtf8(reply->rawHeader("Last-Modified")).trimmed();
        const auto type = reply->header(QNetworkRequest::ContentTypeHeader).toString();
        if (type.contains("text/html", Qt::CaseInsensitive)) {
            endCheck(false, tr("the server needs a browser check. Use \"Update Game\" to update"));
            return;
        }
        if (remote.isEmpty()) {
            endCheck(false, tr("the server does not say how new its build is. Use \"Update Game\" to update"));
            return;
        }
        endCheck(inst && remote != inst->buildTimestamp());
    });
}

void LCEAutoUpdate::endCheck(bool update, const QString& warning)
{
    if (!m_checking)
        return;
    m_checking = false;
    m_timeout.stop();
    if (m_reply)
        m_reply->abort();
    if (!warning.isEmpty())
        emit logLine(tr("Could not check for a new build: %1. Starting the installed build.\n").arg(warning), MessageLevel::Warning);
    else if (!update)
        emit logLine(tr("The game is up to date.\n"), MessageLevel::Launcher);
    if (!update) {
        emitSucceeded();
        return;
    }
    emit logLine(tr("Downloading a new build..."), MessageLevel::Launcher);
    // opens the progress dialog, which calls proceed(); not from inside the network reply's signal
    QTimer::singleShot(0, this, [this] { emit progressReportingRequest(); });
}

void LCEAutoUpdate::proceed()
{
    auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance());
    if (m_install || !inst || !isRunning())
        return;
    m_install.reset(new LCEInstallTask(inst->gameRoot(), inst->templateUrl(), inst->branch()));
    m_install->setBrowserFallback(false);
    connect(m_install.get(), &Task::status, this, &LCEAutoUpdate::setStatus);
    connect(m_install.get(), &Task::details, this, &LCEAutoUpdate::setDetails);
    connect(m_install.get(), &Task::progress, this, &LCEAutoUpdate::setProgress);
    connect(m_install.get(), &Task::abortStatusChanged, this, &LCEAutoUpdate::setAbortable);
    connect(m_install.get(), &Task::finished, this, [this] {
        auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance());
        if (m_install->wasSuccessful()) {
            if (inst) {
                inst->setUpdateAvailable(false);
                emit inst->propertiesChanged();
                emit logLine(tr("Updated to the build of %1.\n").arg(inst->buildTimestamp()), MessageLevel::Launcher);
            }
        } else if (m_install->getState() == Task::State::AbortedByUser) {
            emit logLine(tr("Update skipped. Starting the installed build.\n"), MessageLevel::Launcher);
        } else {
            emit logLine(tr("Could not update: %1\n").arg(m_install->failReason()), MessageLevel::Warning);
        }
        emitSucceeded();
    });
    // the progress dialog listens once proceed() has returned
    QTimer::singleShot(0, this, [this] { setAbortButtonText(tr("Skip Update")); });
    m_install->start();
}

bool LCEAutoUpdate::abort()
{
    if (m_install) {
        m_install->abort();
        return false;  // only the update was stopped, the launch goes on
    }
    if (m_checking) {
        m_checking = false;
        m_timeout.stop();
        if (m_reply)
            m_reply->abort();
        emitAborted();
        return true;
    }
    return false;
}

// Todd Client reads uid.dat from its own data folder. Keeps a copy of the UID the game had before the launcher set it.
static bool writePlayerDataUid(const QString& dataDir, const QByteArray& uid)
{
    const auto path = FS::PathCombine(dataDir, "uid.dat");
    QFile old(path);
    if (old.open(QIODevice::ReadOnly)) {
        const auto current = old.readAll();
        old.close();
        if (current.trimmed().toLower() == uid.trimmed().toLower())
            return true;
        const auto backup = FS::PathCombine(dataDir, "uid.before-multilce.dat");
        if (!current.trimmed().isEmpty() && !QFile::exists(backup) && !QFile::copy(path, backup))
            return false;
    }
    return writeFile(path, uid);
}

void LCEPrepareGame::executeTask()
{
    auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance());
    if (!inst || !m_session) {
        emitFailed(tr("Not an LCE instance."));
        return;
    }
    const auto dir = inst->gameRoot();
    if (!inst->isInstalled()) {
        const auto reason = tr("%1 was not found in %2. Install the game first.").arg(LCE::GameExe, dir);
        emit logLine(reason, MessageLevel::Fatal);
        emitFailed(reason);
        return;
    }
    // Same files Emerald writes: the player name and the UID that identifies the player.
    if (!writeFile(FS::PathCombine(dir, "username.txt"), m_session->player_name.toUtf8())) {
        emitFailed(tr("Could not write username.txt in %1").arg(dir));
        return;
    }
    if (!m_session->lce_uid.isEmpty() && !writeFile(FS::PathCombine(dir, "uid.dat"), m_session->lce_uid.toUtf8())) {
        emitFailed(tr("Could not write uid.dat in %1").arg(dir));
        return;
    }
    const auto dataDir = inst->playerDataFolder();
    const bool separateData = QDir(dataDir) != QDir(dir);
    if (separateData && !m_session->lce_uid.isEmpty() && !writePlayerDataUid(dataDir, m_session->lce_uid.toUtf8())) {
        emitFailed(tr("Could not write uid.dat in %1").arg(dataDir));
        return;
    }
    if (inst->settings()->get("LCEAddDefaultServers").toBool()) {
        // Only once, so that a player who adds one of them again keeps it.
        const auto retired = inst->settings()->get("LCERetiredServersRemoved").toBool() ? QList<LCE::Server>{} : LCE::retiredServers();
        bool written = LCE::writeServersDb(dir, LCE::defaultServers(), retired);
        // Until Todd Client has moved its files (this marker), it copies servers.db from the game folder itself,
        // but only when there is none in the data folder yet.
        if (separateData && QFile::exists(FS::PathCombine(dataDir, "moved_from_game_folder.txt")))
            written = LCE::writeServersDb(dataDir, LCE::defaultServers(), retired) && written;
        if (written)
            inst->settings()->set("LCERetiredServersRemoved", true);
    }

    // Skin: build the "Custom Skins" pack from the account's skin, like Emerald does before launch.
    const auto packPath = LCE::skinPackPath(dir);
    if (m_session->lce_skin.isEmpty()) {
        QFile::remove(packPath);
    } else {
        const auto skinsDir = APPLICATION->settings()->get("SkinsDir").toString();
        QImage skin(FS::PathCombine(skinsDir, m_session->lce_skin));
        QByteArray cape;
        if (!m_session->lce_cape.isEmpty()) {
            QFile capeFile(FS::PathCombine(skinsDir, "capes", m_session->lce_cape));
            if (capeFile.open(QIODevice::ReadOnly))
                cape = capeFile.readAll();
        }
        const auto pck = LCE::buildSkinPck(skin, m_session->lce_skin_slim, LCE::supportsSlimSkins(inst->editionId()),
                                           m_session->player_name, cape);
        if (pck.isEmpty()) {
            emit logLine(tr("Skin %1 could not be loaded (it must be a 64x64 or 64x32 PNG); the game will use its default skins.\n")
                             .arg(m_session->lce_skin),
                         MessageLevel::Warning);
        } else if (FS::ensureFilePathExists(packPath) && writeFile(packPath, pck)) {
            emit logLine(tr("Skin %1 added as a custom skin pack. Choose it in-game from the \"Custom Skins\" pack.\n")
                             .arg(m_session->lce_skin),
                         MessageLevel::Launcher);
        } else {
            emit logLine(tr("Could not write %1\n").arg(packPath), MessageLevel::Warning);
        }
    }
    emit logLine(tr("Playing as %1 (UID %2)\n").arg(m_session->player_name, m_session->lce_uid), MessageLevel::Launcher);
    emitSucceeded();
}

LCEGameLaunch::LCEGameLaunch(LaunchTask* parent, MinecraftTarget::Ptr targetToJoin)
    : LaunchStep(parent), m_targetToJoin(std::move(targetToJoin))
{
    connect(&m_process, &LoggedProcess::log, this, &LCEGameLaunch::logLines);
    connect(&m_process, &LoggedProcess::stateChanged, this, &LCEGameLaunch::onState);
    m_logTimer.setInterval(500);
    connect(&m_logTimer, &QTimer::timeout, this, &LCEGameLaunch::pollGameLog);
}

void LCEGameLaunch::pollGameLog()
{
    QFile file(m_logPath);
    if (m_logPath.isEmpty() || !file.exists())
        return;
    if (file.size() < m_logOffset)  // the game started a new latest.log (the old one was archived)
        m_logOffset = 0;
    if (file.size() == m_logOffset || !file.open(QIODevice::ReadOnly))
        return;
    file.seek(m_logOffset);
    const auto data = file.readAll();
    const auto end = data.lastIndexOf('\n');
    if (end < 0)
        return;  // wait for the rest of the line
    m_logOffset += end + 1;

    // "[15:53:45] [Render thread/INFO]: text": use the level in the second bracket
    static const QRegularExpression levelRe("^\\[[^\\]]*\\] \\[[^\\]]*/([A-Za-z]+)\\]");
    QStringList batch;
    MessageLevel batchLevel = MessageLevel::Message;
    auto flush = [&] {
        if (!batch.isEmpty())
            emit logLines(batch, batchLevel);
        batch.clear();
    };
    for (auto line : QString::fromUtf8(data.left(end)).split('\n')) {
        if (line.endsWith('\r'))
            line.chop(1);
        MessageLevel level = MessageLevel::Message;
        const auto m = levelRe.match(line);
        if (m.hasMatch()) {
            const auto name = m.captured(1).toUpper();
            if (name == "INFO")
                level = MessageLevel::Info;
            else if (name == "WARN" || name == "WARNING")
                level = MessageLevel::Warning;
            else if (name == "ERROR")
                level = MessageLevel::Error;
            else if (name == "FATAL")
                level = MessageLevel::Fatal;
            else if (name == "DEBUG")
                level = MessageLevel::Debug;
        }
        if (level != batchLevel)
            flush();
        batchLevel = level;
        batch << line;
    }
    flush();
}

void LCEGameLaunch::executeTask()
{
    auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance());
    if (!inst) {
        emitFailed(tr("Not an LCE instance."));
        return;
    }
    const auto exe = inst->exePath();
    auto args = inst->extraArguments();
    if (m_targetToJoin && !m_targetToJoin->address.isEmpty()) {
        if (LCE::gameFeatures(exe).join)
            args << "-ip" << m_targetToJoin->address << "-port" << QString::number(m_targetToJoin->port);
        else
            emit logLine(tr("This build of the game can't join a server at start.") + "\n", MessageLevel::Warning);
    }
    m_process.setProcessEnvironment(inst->createLaunchEnvironment());
    m_process.setWorkingDirectory(inst->gameRoot());
    m_process.setDetachable(true);

    QString wrapper = inst->settings()->get("LCEWrapperCommand").toString().trimmed();
    if (!wrapper.isEmpty()) {
        auto wrapperArgs = m_parent->substituteVariables(wrapper);
        auto wrapperCommand = wrapperArgs.takeFirst();
        auto realWrapper = QStandardPaths::findExecutable(wrapperCommand);
        if (realWrapper.isEmpty()) {
            const auto reason = tr("The wrapper command \"%1\" couldn't be found.").arg(wrapperCommand);
            emit logLine(reason, MessageLevel::Fatal);
            emitFailed(reason);
            return;
        }
        emit logLine("Command:\n  " + wrapper + " " + exe + " " + args.join(' ') + "\n\n", MessageLevel::Launcher);
        m_process.start(realWrapper, wrapperArgs + QStringList{ exe } + args);
    } else {
        emit logLine("Command:\n  " + exe + " " + args.join(' ') + "\n\n", MessageLevel::Launcher);
        m_process.start(exe, args);
    }
}

void LCEGameLaunch::onState(LoggedProcess::State state)
{
    switch (state) {
        case LoggedProcess::FailedToStart: {
            const auto reason = tr("Could not launch the game: %1").arg(m_process.errorString());
            emit logLine(reason, MessageLevel::Fatal);
            emitFailed(reason);
            return;
        }
        case LoggedProcess::Aborted:
        case LoggedProcess::Crashed:
            m_logTimer.stop();
            pollGameLog();
            m_parent->setPid(-1);
            m_parent->instance()->setMinecraftRunning(false);
            emitFailed(tr("Game crashed."));
            return;
        case LoggedProcess::Finished: {
            m_logTimer.stop();
            pollGameLog();  // the last lines
            if (m_parent->instance()->settings()->get("CloseAfterLaunch").toBool())
                APPLICATION->showMainWindow();
            m_parent->setPid(-1);
            m_parent->instance()->setMinecraftRunning(false);
            if (m_process.exitCode() != 0) {
                emitFailed(tr("Game exited with code %1.").arg(m_process.exitCode()));
                return;
            }
            emitSucceeded();
            break;
        }
        case LoggedProcess::Running:
            emit logLine(QString("Game process ID: %1\n\n").arg(m_process.processId()), MessageLevel::Launcher);
            if (auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance())) {
                m_logPath = FS::PathCombine(inst->gameRoot(), "logs", "latest.log");
                // skip the previous run's log; a new latest.log is noticed because it is smaller
                m_logOffset = QFileInfo(m_logPath).size();
                emit logLine(tr("Showing the game's log (%1):\n").arg(m_logPath), MessageLevel::Launcher);
                m_logTimer.start();
            }
            m_parent->setPid(m_process.processId());
            m_mayProceed = true;
            emit readyForLaunch();
            break;
        default:
            break;
    }
}

void LCEGameLaunch::proceed()
{
    if (m_mayProceed) {
        m_parent->instance()->setMinecraftRunning(true);
        m_mayProceed = false;
    }
}

bool LCEGameLaunch::abort()
{
    m_mayProceed = false;
    auto state = m_process.state();
    if (state == LoggedProcess::Running || state == LoggedProcess::Starting)
        m_process.kill();
    return true;
}

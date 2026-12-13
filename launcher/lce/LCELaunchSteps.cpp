// SPDX-License-Identifier: GPL-3.0-only
#include "LCELaunchSteps.h"

#include <QFile>
#include <QImage>
#include <QStandardPaths>

#include "Application.h"
#include "FileSystem.h"
#include "launch/LaunchTask.h"
#include "settings/SettingsObject.h"
#include "lce/LCE.h"
#include "lce/LCEInstance.h"

static bool writeFile(const QString& path, const QByteArray& data)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size();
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
    if (inst->settings()->get("LCEAddDefaultServers").toBool())
        LCE::writeServersDb(dir, LCE::defaultServers());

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

LCEGameLaunch::LCEGameLaunch(LaunchTask* parent) : LaunchStep(parent)
{
    connect(&m_process, &LoggedProcess::log, this, &LCEGameLaunch::logLines);
    connect(&m_process, &LoggedProcess::stateChanged, this, &LCEGameLaunch::onState);
}

void LCEGameLaunch::executeTask()
{
    auto* inst = dynamic_cast<LCEInstance*>(m_parent->instance());
    if (!inst) {
        emitFailed(tr("Not an LCE instance."));
        return;
    }
    const auto exe = inst->exePath();
    const auto args = inst->extraArguments();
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
            m_parent->setPid(-1);
            m_parent->instance()->setMinecraftRunning(false);
            emitFailed(tr("Game crashed."));
            return;
        case LoggedProcess::Finished: {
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

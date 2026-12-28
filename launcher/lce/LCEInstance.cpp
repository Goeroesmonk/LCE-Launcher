// SPDX-License-Identifier: GPL-3.0-only
#include "LCEInstance.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMenu>

#include "Application.h"
#include "FileSystem.h"
#include "MMCTime.h"
#include "launch/LaunchTask.h"
#include "launch/steps/LaunchCommand.h"
#include "launch/steps/QuitAfterGameStop.h"
#include "launch/steps/TextPrint.h"
#include "lce/LCE.h"
#include "lce/LCELaunchSteps.h"
#include "settings/SettingsObject.h"

LCEInstance::LCEInstance(SettingsObject* globalSettings, std::unique_ptr<SettingsObject> settings, const QString& rootDir)
    : MinecraftInstance(globalSettings, std::move(settings), rootDir)
{
    m_settings->registerSetting("LCEEdition", "");
    m_settings->registerSetting("LCEBranch", "Stable");
    m_settings->registerSetting("LCEUrl", "");
    m_settings->registerSetting("LCEGameDir", "");
    m_settings->registerSetting("LCEExtraArgs", "");
    m_settings->registerSetting("LCEWrapperCommand", "");
    m_settings->registerSetting("LCEAddDefaultServers", true);
    m_settings->registerSetting("LCERetiredServersRemoved", false);
    m_settings->registerSetting("LCEAutoUpdate", false);
}

void LCEInstance::loadSpecificSettings()
{
    // Java settings are registered too, because shared Prism code may read them.
    MinecraftInstance::loadSpecificSettings();
}

QSet<QString> LCEInstance::traits() const
{
    return { "LCE" };
}

void LCEInstance::populateLaunchMenu(QMenu* menu)
{
    Q_UNUSED(menu)
}

QString LCEInstance::gameRoot() const
{
    const auto custom = m_settings->get("LCEGameDir").toString();
    if (!custom.isEmpty())
        return custom;
    return FS::PathCombine(instanceRoot(), "game");
}

QString LCEInstance::playerDataFolder() const
{
    // Also matches Todd Client added as a custom URL or imported from another launcher.
    const auto url = templateUrl();
    const bool todd = editionId() == "todd_client" || url.contains("todd-client", Qt::CaseInsensitive) ||
                      url.contains("toddclient", Qt::CaseInsensitive);
    const auto appData = qEnvironmentVariable("APPDATA");
    if (todd && !appData.isEmpty()) {
        // Older builds still save in the game folder and never make this one.
        const auto data = FS::PathCombine(appData, "LCE", "Todd-Client");
        if (QFileInfo(data).isDir())
            return data;
    }
    return gameRoot();
}

QString LCEInstance::screenshotsFolder() const
{
    return FS::PathCombine(playerDataFolder(), "screenshots");
}

QString LCEInstance::serversFolder() const
{
    // Todd Client takes over the list of the game folder when it moves its files, which it marks with this file.
    const auto data = playerDataFolder();
    for (const auto* file : { "servers.db", "moved_from_game_folder.txt" }) {
        if (QFile::exists(FS::PathCombine(data, file)))
            return data;
    }
    return gameRoot();
}

QString LCEInstance::worldsFolder() const
{
    const auto worlds = [](const QString& root) { return FS::PathCombine(root, "Windows64", "GameHDD"); };
    const auto data = playerDataFolder();
    if (QFileInfo(worlds(data)).isDir() || QFile::exists(FS::PathCombine(data, "moved_from_game_folder.txt")))
        return worlds(data);
    return worlds(gameRoot());
}

QString LCEInstance::editionId() const
{
    return m_settings->get("LCEEdition").toString();
}

QString LCEInstance::editionName() const
{
    if (const auto* e = LCE::edition(editionId()))
        return e->name;
    return tr("Custom");
}

QString LCEInstance::branch() const
{
    const auto b = m_settings->get("LCEBranch").toString();
    return b.isEmpty() ? "Stable" : b;
}

void LCEInstance::setBranch(const QString& branch)
{
    if (branch == this->branch())
        return;
    m_settings->set("LCEBranch", branch);
    // A different branch is a different build: offer to download it.
    setUpdateAvailable(isInstalled());
    emit propertiesChanged();
}

QString LCEInstance::templateUrl() const
{
    const auto* e = LCE::edition(editionId());
    if (!e || e->id == LCE::CustomEditionId)
        return m_settings->get("LCEUrl").toString();
    return e->url;
}

void LCEInstance::setCustomUrl(const QString& url)
{
    m_settings->set("LCEUrl", url);
    emit propertiesChanged();
}

QString LCEInstance::downloadUrl() const
{
    const auto tmpl = templateUrl();
    const auto cached = LCE::cachedBranches(tmpl);
    return LCE::resolveUrl(tmpl, branch(), cached ? &*cached : nullptr);
}

bool LCEInstance::isInstalled() const
{
    return QFileInfo::exists(exePath());
}

QString LCEInstance::exePath() const
{
    return FS::PathCombine(gameRoot(), LCE::GameExe);
}

QString LCEInstance::buildTimestamp() const
{
    QFile f(FS::PathCombine(gameRoot(), LCE::TimestampFile));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).trimmed();
}

QStringList LCEInstance::extraArguments()
{
    return QProcess::splitCommand(m_settings->get("LCEExtraArgs").toString());
}

QMap<QString, QString> LCEInstance::getVariables()
{
    QMap<QString, QString> out;
    out.insert("INST_NAME", name());
    out.insert("INST_ID", id());
    out.insert("INST_DIR", QDir::toNativeSeparators(QDir(instanceRoot()).absolutePath()));
    out.insert("INST_MC_DIR", QDir::toNativeSeparators(QDir(gameRoot()).absolutePath()));
    out.insert("INST_LCE_EDITION", editionId());
    return out;
}

QStringList LCEInstance::verboseDescription(AuthSessionPtr session, MinecraftTarget::Ptr targetToJoin)
{
    Q_UNUSED(targetToJoin)
    QStringList out;
    out << "Edition:" << "  " + editionName() + " (" + branch() + ")" << "";
    out << "Game folder:" << "  " + gameRoot() << "";
    out << "Build date:" << "  " + (buildTimestamp().isEmpty() ? tr("unknown") : buildTimestamp()) << "";
    if (session)
        out << "Player:" << "  " + session->player_name << "";
    const auto args = extraArguments();
    if (!args.isEmpty())
        out << "Extra arguments:" << "  " + args.join(' ') << "";
    return out;
}

QString LCEInstance::getStatusbarDescription()
{
    QString description = tr("%1 (%2)").arg(editionName(), branch());
    if (!isInstalled())
        description.append(tr(", not installed"));
    else if (hasUpdateAvailable())
        description.append(tr(", update available"));
    if (m_settings->get("ShowGameTime").toBool()) {
        if (lastTimePlayed() > 0 && lastLaunch() > 0) {
            QDateTime lastLaunchTime = QDateTime::fromMSecsSinceEpoch(lastLaunch());
            description.append(
                tr(", last played on %1 for %2")
                    .arg(QLocale().toString(lastLaunchTime, QLocale::ShortFormat))
                    .arg(Time::prettifyDuration(lastTimePlayed(), APPLICATION->settings()->get("ShowGameTimeWithoutDays").toBool())));
        }
        if (totalTimePlayed() > 0) {
            description.append(tr(", total played for %1")
                                   .arg(Time::prettifyDuration(totalTimePlayed(),
                                                               APPLICATION->settings()->get("ShowGameTimeWithoutDays").toBool())));
        }
    }
    return description;
}

LaunchTask* LCEInstance::createLaunchTask(AuthSessionPtr session, MinecraftTarget::Ptr targetToJoin)
{
    updateRuntimeContext();
    auto process = LaunchTask::create(this);
    auto* pptr = process.get();

    process->appendStep(makeShared<TextPrint>(pptr, "Game folder is:\n  " + gameRoot() + "\n", MessageLevel::Launcher));

    if (m_settings->get("LCEAutoUpdate").toBool())
        process->appendStep(makeShared<LCEAutoUpdate>(pptr));

    if (!getPreLaunchCommand().isEmpty()) {
        auto step = makeShared<LaunchCommand>(pptr, getPreLaunchCommand(), tr("Pre-Launch"));
        step->setWorkingDirectory(gameRoot());
        process->appendStep(step);
    }

    process->appendStep(makeShared<LCEPrepareGame>(pptr, session));
    process->appendStep(makeShared<TextPrint>(pptr, verboseDescription(session, nullptr), MessageLevel::Launcher));
    process->appendStep(makeShared<LCEGameLaunch>(pptr, targetToJoin));

    if (!getPostExitCommand().isEmpty()) {
        auto step = makeShared<LaunchCommand>(pptr, getPostExitCommand(), tr("Post-Launch"));
        step->setWorkingDirectory(gameRoot());
        process->appendStep(step);
    }
    if (m_settings->get("QuitAfterGameStop").toBool()) {
        process->appendStep(makeShared<QuitAfterGameStop>(pptr));
    }
    m_launchProcess = std::move(process);
    emit launchTaskChanged(m_launchProcess.get());
    return m_launchProcess.get();
}

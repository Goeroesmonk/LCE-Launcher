// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "FileSystem.h"
#include "minecraft/MinecraftInstance.h"

/**
 * An instance of a Minecraft Legacy Console Edition PC build.
 *
 * Prism's UI works on MinecraftInstance everywhere, so this derives from it and
 * overrides everything that is specific to Java Edition (launching, updating,
 * status text). The game lives in <instance>/game unless LCEGameDir is set.
 */
class LCEInstance : public MinecraftInstance {
    Q_OBJECT
   public:
    LCEInstance(SettingsObject* globalSettings, std::unique_ptr<SettingsObject> settings, const QString& rootDir);
    ~LCEInstance() override = default;

    static constexpr auto TypeName = "LCE";

    void saveNow() override {}
    void loadSpecificSettings() override;
    QSet<QString> traits() const override;
    /** Not while the game runs: it could be saving a world. */
    bool canExport() const override { return !isRunning(); }
    void populateLaunchMenu(QMenu* menu) override;

    QString gameRoot() const override;
    QString modsRoot() const override { return gameRoot(); }
    /**
     * Where the game keeps the player's files (uid.dat, servers.db, screenshots). That is the game folder, except for
     * Todd Client, which keeps them in %APPDATA%, shared by all its instances. username.txt is always in the game folder.
     */
    QString playerDataFolder() const;
    QString screenshotsFolder() const;
    /** The folder with the servers.db that the game uses. */
    QString serversFolder() const;
    /** Windows64/GameHDD, where the game keeps its worlds. */
    QString worldsFolder() const;

    QList<Task::Ptr> createUpdateTask() override { return {}; }
    LaunchTask* createLaunchTask(AuthSessionPtr session, MinecraftTarget::Ptr targetToJoin) override;
    QStringList extraArguments() override;
    QStringList verboseDescription(AuthSessionPtr session, MinecraftTarget::Ptr targetToJoin) override;
    QMap<QString, QString> getVariables() override;
    QStringList getLogFileSearchPaths() override { return { FS::PathCombine(gameRoot(), "logs"), gameRoot() }; }
    QString getStatusbarDescription() override;

    // LCE specifics
    QString editionId() const;
    QString editionName() const;
    QString branch() const;
    void setBranch(const QString& branch);
    QString templateUrl() const;
    void setCustomUrl(const QString& url);
    /** Download URL for the selected branch (uses cached release tags). */
    QString downloadUrl() const;
    bool isInstalled() const;
    QString buildTimestamp() const;
    QString exePath() const;
};

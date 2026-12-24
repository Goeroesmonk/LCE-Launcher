// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QPointer>
#include <QTimer>

#include "LoggedProcess.h"
#include "launch/LaunchStep.h"
#include "minecraft/auth/AuthSession.h"
#include "minecraft/launch/MinecraftTarget.h"

class LCEInstallTask;
class QNetworkReply;

/**
 * Installs a newer build before the game starts, if there is one (the instance's "update automatically" setting).
 * Never stops the launch: when the check or the download fails or is skipped, the installed build is started.
 */
class LCEAutoUpdate : public LaunchStep {
    Q_OBJECT
   public:
    explicit LCEAutoUpdate(LaunchTask* parent) : LaunchStep(parent) {}
    void executeTask() override;
    void proceed() override;
    bool canAbort() const override { return true; }

   public slots:
    /** While checking this stops the launch, while downloading it skips the update. */
    bool abort() override;

   private:
    void checkBuild(const QString& url);
    void endCheck(bool update, const QString& warning = {});

    bool m_checking = false;
    QTimer m_timeout;
    QPointer<QNetworkReply> m_reply;
    shared_qobject_ptr<LCEInstallTask> m_install;
};

/** Writes the account files (username.txt, uid.dat) and servers.db, as Emerald does before each launch. */
class LCEPrepareGame : public LaunchStep {
    Q_OBJECT
   public:
    LCEPrepareGame(LaunchTask* parent, AuthSessionPtr session) : LaunchStep(parent), m_session(std::move(session)) {}
    void executeTask() override;
    bool canAbort() const override { return false; }

   private:
    AuthSessionPtr m_session;
};

/** Runs Minecraft.Client.exe (optionally through a wrapper such as wine) and pipes its output to the log. */
class LCEGameLaunch : public LaunchStep {
    Q_OBJECT
   public:
    LCEGameLaunch(LaunchTask* parent, MinecraftTarget::Ptr targetToJoin);
    void executeTask() override;
    bool abort() override;
    void proceed() override;
    bool canAbort() const override { return true; }

   private slots:
    void onState(LoggedProcess::State state);

   private:
    /** The game logs to logs/latest.log, not to its console: show what it adds while it runs. */
    void pollGameLog();

    MinecraftTarget::Ptr m_targetToJoin;
    LoggedProcess m_process;
    bool m_mayProceed = false;
    QTimer m_logTimer;
    QString m_logPath;
    qint64 m_logOffset = 0;
};

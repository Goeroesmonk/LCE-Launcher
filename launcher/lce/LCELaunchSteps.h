// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QTimer>

#include "LoggedProcess.h"
#include "launch/LaunchStep.h"
#include "minecraft/auth/AuthSession.h"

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
    explicit LCEGameLaunch(LaunchTask* parent);
    void executeTask() override;
    bool abort() override;
    void proceed() override;
    bool canAbort() const override { return true; }

   private slots:
    void onState(LoggedProcess::State state);

   private:
    /** The game logs to logs/latest.log, not to its console: show what it adds while it runs. */
    void pollGameLog();

    LoggedProcess m_process;
    bool m_mayProceed = false;
    QTimer m_logTimer;
    QString m_logPath;
    qint64 m_logOffset = 0;
};

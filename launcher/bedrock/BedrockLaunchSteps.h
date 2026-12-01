// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] Launch steps for Bedrock instances.
#pragma once

#include <QPointer>
#include <QTimer>

#include "launch/LaunchStep.h"

class BedrockInstance;

namespace Bedrock {
class Installer;

/// Downloads and installs the instance's version if it isn't on disk yet.
class InstallStep : public LaunchStep {
    Q_OBJECT
   public:
    InstallStep(LaunchTask* parent, BedrockInstance* inst);
    void executeTask() override;
    bool canAbort() const override { return true; }
    bool abort() override;

   private:
    void startInstall();
    BedrockInstance* m_inst;
    QPointer<Installer> m_installer;
    int m_lastLoggedPercent = -10;
    bool m_waitedForList = false;
};

/// Registers the version with Windows, starts it and waits for the game to exit (for playtime tracking).
class RunStep : public LaunchStep {
    Q_OBJECT
   public:
    RunStep(LaunchTask* parent, BedrockInstance* inst);
    void executeTask() override;
    bool canAbort() const override { return true; }
    bool abort() override;

   private:
    void activate();
    void poll();
    void done();

    BedrockInstance* m_inst;
    QString m_versionDir;
    QTimer m_timer;
    qint64 m_pid = 0;
    int m_waitTicks = 0;
    bool m_running = false;
};

}  // namespace Bedrock

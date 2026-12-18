// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] Launch steps for Bedrock instances.
#pragma once

#include <QPointer>
#include <QProcess>
#include <QStringList>
#include <QTimer>

class QMessageBox;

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

/// Windows: registers the version with Windows, starts it and waits for the game to exit (for playtime tracking).
/// Linux: points BedrockOnLinux at the version, then runs its setup (once per version) and play commands.
class RunStep : public LaunchStep {
    Q_OBJECT
   public:
    RunStep(LaunchTask* parent, BedrockInstance* inst);
    void executeTask() override;
    bool canAbort() const override { return true; }
    bool abort() override;

   private:
#ifdef Q_OS_WIN
    void activate();
    void poll();
#else
    void runNext();
    void onOutput(QProcess::ProcessChannel channel);
    /// `login` prints a device-code link; show it, since the console window is often hidden.
    void showSignIn(const QString& url, const QString& code);
    void closeSignIn();
    QPointer<QMessageBox> m_signIn;
    QString m_bol;
    QStringList m_queue;
    QString m_current;
    QPointer<QProcess> m_proc;
    QByteArray m_partial[2];
    bool m_aborting = false;
#endif
    void done();

    BedrockInstance* m_inst;
    QString m_versionDir;
    QTimer m_timer;
    qint64 m_pid = 0;
    int m_waitTicks = 0;
    bool m_running = false;
};

}  // namespace Bedrock

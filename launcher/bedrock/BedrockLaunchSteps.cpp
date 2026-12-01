// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockLaunchSteps.h"

#include <QApplication>
#include <QDir>

#include "launch/LaunchTask.h"

#include "BedrockInstaller.h"
#include "BedrockInstance.h"
#include "BedrockIntegration.h"
#include "BedrockStore.h"
#include "BedrockVersionList.h"

#include <windows.h>

#include <tlhelp32.h>

namespace Bedrock {

// ---------------------------------------------------------------- InstallStep

InstallStep::InstallStep(LaunchTask* parent, BedrockInstance* inst) : LaunchStep(parent), m_inst(inst) {}

void InstallStep::executeTask()
{
    const auto installed = store()->installed();
    if (store()->findInstalled(installed, m_inst->versionId())) {
        emitSucceeded();
        return;
    }
    startInstall();
}

void InstallStep::startInstall()
{
    const Version* found = versionList()->find(m_inst->versionId());
    if (!found) {
        if (!m_waitedForList) {
            // The list may still be loading from the network.
            m_waitedForList = true;
            emit logLine(tr("Looking up %1 in the version list...").arg(m_inst->versionName()), MessageLevel::Launcher);
            connect(versionList(), &VersionList::updated, this, &InstallStep::startInstall, Qt::SingleShotConnection);
            versionList()->refresh();
            return;
        }
        emitFailed(tr("Bedrock %1 is not installed and is no longer in the version list.").arg(m_inst->versionName()));
        return;
    }
    const Version v = *found;

    auto run = [this, v] {
        emit logLine(tr("Installing Bedrock %1. This downloads about 1 GB.").arg(v.name), MessageLevel::Launcher);
        auto* installer = new Installer(store(), v, this);
        m_installer = installer;
        connect(installer, &Installer::progress, this, [this](const QString& status, qint64 done, qint64 total) {
            setStatus(status);
            if (total > 0) {
                setProgress(done, total);
                const int pct = int(done * 100 / total);
                if (pct >= m_lastLoggedPercent + 10) {
                    m_lastLoggedPercent = pct - pct % 10;
                    emit logLine(QString("%1 %2%").arg(status).arg(m_lastLoggedPercent), MessageLevel::Launcher);
                }
            } else {
                setProgress(0, 0);
                emit logLine(status, MessageLevel::Launcher);
            }
        });
        connect(installer, &Installer::finished, this, [this, installer](bool ok, const QString& error) {
            installer->deleteLater();
            if (ok) {
                emit logLine(tr("Installed."), MessageLevel::Launcher);
                emitSucceeded();
            } else {
                emitFailed(error);
            }
        });
        emit progressReportingRequest();
        installer->start();
    };

    if (v.kind == PackageKind::Gdk) {
        // Installing a GDK build temporarily replaces whatever build of the package Windows has.
        confirmReplacingStoreInstall(QApplication::activeWindow(), v.preview, [this, run](bool proceed) {
            if (proceed)
                run();
            else
                emitFailed(tr("Cancelled."));
        });
    } else {
        run();
    }
}

bool InstallStep::abort()
{
    if (m_installer)
        m_installer->cancel();
    else
        emitAborted();
    return true;
}

// ---------------------------------------------------------------- RunStep

namespace {
/// Finds a running Minecraft.Windows.exe located inside `dir`. Returns its pid or 0.
qint64 findGameProcess(const QString& dir)
{
    const QString prefix = QDir::toNativeSeparators(QDir::cleanPath(dir)) + '\\';
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    qint64 result = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !result; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"Minecraft.Windows.exe") != 0)
            continue;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!proc)
            continue;
        wchar_t path[MAX_PATH * 2];
        DWORD size = DWORD(std::size(path));
        if (QueryFullProcessImageNameW(proc, 0, path, &size)) {
            const QString p = QString::fromWCharArray(path, int(size));
            if (p.startsWith(prefix, Qt::CaseInsensitive))
                result = pe.th32ProcessID;
        }
        CloseHandle(proc);
    }
    CloseHandle(snap);
    return result;
}
}  // namespace

RunStep::RunStep(LaunchTask* parent, BedrockInstance* inst) : LaunchStep(parent), m_inst(inst)
{
    m_timer.setInterval(2000);
    connect(&m_timer, &QTimer::timeout, this, &RunStep::poll);
}

void RunStep::executeTask()
{
    const auto installed = store()->installed();
    const InstalledVersion* v = store()->findInstalled(installed, m_inst->versionId());
    if (!v) {
        emitFailed(tr("Bedrock %1 is not installed.").arg(m_inst->versionName()));
        return;
    }
    m_versionDir = v->dir;

    if (findGameProcess(m_versionDir)) {
        emitFailed(tr("This Bedrock version is already running."));
        return;
    }

    // Only one build of a package can be registered; ask before replacing a Store install.
    confirmReplacingStoreInstall(QApplication::activeWindow(), v->preview, [this](bool proceed) {
        if (proceed)
            activate();
        else
            emitFailed(tr("Cancelled."));
    });
}

void RunStep::activate()
{
    const auto installed = store()->installed();
    const InstalledVersion* v = store()->findInstalled(installed, m_inst->versionId());
    if (!v) {
        emitFailed(tr("Bedrock %1 is not installed.").arg(m_inst->versionName()));
        return;
    }
    emit logLine(tr("Registering %1 with Windows and starting it...").arg(v->name), MessageLevel::Launcher);
    store()->activateAndLaunch(*v, [this](const PsResult& r) {
        if (!r.ok) {
            QString hint;
            if (r.err.contains("0x80073CFF") || r.err.contains("developer", Qt::CaseInsensitive))
                hint = tr("\n\nDeveloper Mode must be enabled (Settings > For developers).");
            emitFailed(r.err + hint);
            return;
        }
        emit logLine(tr("Game started. Waiting for it to close..."), MessageLevel::Launcher);
        m_timer.start();
    });
}

void RunStep::poll()
{
    const qint64 pid = findGameProcess(m_versionDir);
    if (pid && !m_running) {
        m_running = true;
        m_pid = pid;
        m_parent->instance()->setMinecraftRunning(true);
        emit logLine(tr("Minecraft is running (pid %1).").arg(pid), MessageLevel::Launcher);
        return;
    }
    if (!pid && m_running) {
        emit logLine(tr("Minecraft exited."), MessageLevel::Launcher);
        done();
        return;
    }
    if (!pid && ++m_waitTicks > 60) {  // ~2 minutes without the game appearing
        emit logLine(tr("The game process was not detected; playtime will not be tracked for this session."), MessageLevel::Warning);
        done();
    }
}

void RunStep::done()
{
    m_timer.stop();
    if (m_running) {
        m_running = false;
        m_parent->instance()->setMinecraftRunning(false);
    }
    emitSucceeded();
}

bool RunStep::abort()
{
    // "Kill" in Prism: stop the game if we are tracking it.
    if (m_pid) {
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(m_pid))) {
            TerminateProcess(h, 1);
            CloseHandle(h);
        }
    }
    m_timer.stop();
    if (m_running) {
        m_running = false;
        m_parent->instance()->setMinecraftRunning(false);
    }
    emitAborted();
    return true;
}

}  // namespace Bedrock

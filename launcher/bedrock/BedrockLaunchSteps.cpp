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

#ifdef Q_OS_WIN
#include <windows.h>

#include <tlhelp32.h>
#else
#include <QFile>
#include <QFileDialog>
#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QUrl>
#include <QMessageBox>
#include <QProcessEnvironment>
#include <QRegularExpression>
#endif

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
#ifndef Q_OS_WIN
    // Linux installs from a build archive, which only needs the version's name and channel.
    Version fromInstance;
    if (!found) {
        fromInstance.name = m_inst->versionName();
        fromInstance.preview = m_inst->isPreview();
        fromInstance.kind = m_inst->packageKind();
        found = &fromInstance;
    }
#endif
    if (!found) {
        if (!m_waitedForList) {
            // The list may still be loading from the network.
            m_waitedForList = true;
            emit logLine(tr("Looking up %1 in the version list...").arg(m_inst->versionName()), MessageLevel::Launcher);
            connect(versionList(), &VersionList::updated, this, &InstallStep::startInstall, Qt::SingleShotConnection);
            connect(
                versionList(), &VersionList::refreshFailed, this,
                [this](const QString& error) {
                    if (isRunning())
                        emitFailed(tr("Could not load the Bedrock version list: %1").arg(error));
                },
                Qt::SingleShotConnection);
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
        installer->start();
        // Shows Prism's modal progress dialog, which only returns once the step finishes: start the work first.
        emit progressReportingRequest();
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

#ifdef Q_OS_WIN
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

#else  // Linux: BedrockOnLinux

RunStep::RunStep(LaunchTask* parent, BedrockInstance* inst) : LaunchStep(parent), m_inst(inst) {}

void RunStep::executeTask()
{
    const auto installed = store()->installed();
    const InstalledVersion* v = store()->findInstalled(installed, m_inst->versionId());
    if (!v) {
        emitFailed(tr("Bedrock %1 is not installed.").arg(m_inst->versionName()));
        return;
    }
    m_versionDir = v->dir;

    m_bol = ensureBolExecutable(QApplication::activeWindow());
    if (m_bol.isEmpty()) {
        emitFailed(tr("BedrockOnLinux is not set up. Get it from %1").arg(BOL_RELEASES));
        return;
    }

    QString error;
    if (!store()->pointBolAt(*v, &error)) {
        emitFailed(error);
        return;
    }

    // setup patches the game folder and prepares the engine and Wine prefix; it only needs to run once per build.
    if (!QFile::exists(QDir(m_versionDir).filePath(BOL_PREPARED_MARKER)))
        m_queue << "setup";
    m_queue << "login" << "play";
    emit logLine(tr("Using BedrockOnLinux: %1 (data: %2)").arg(m_bol, store()->bolHome()), MessageLevel::Launcher);
    runNext();
}

void RunStep::runNext()
{
    if (m_queue.isEmpty())
        return done();
    m_current = m_queue.takeFirst();
    m_partial[0].clear();
    m_partial[1].clear();

    if (m_current == "setup")
        emit logLine(tr("Preparing this version (only if Add Instance didn't, downloads the WineGDK engine once)..."), MessageLevel::Launcher);
    else if (m_current == "login")
        emit logLine(tr("Checking the Microsoft account. If a code appears below, open the link and enter it."),
                     MessageLevel::Launcher);
    else
        emit logLine(tr("Starting Minecraft..."), MessageLevel::Launcher);

    auto* proc = new QProcess(this);
    m_proc = proc;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("BOL_HOME", store()->bolHome());
    env.insert("NO_COLOR", "1");
    proc->setProcessEnvironment(env);
    proc->setWorkingDirectory(store()->bolHome());
    connect(proc, &QProcess::readyReadStandardOutput, this, [this] { onOutput(QProcess::StandardOutput); });
    connect(proc, &QProcess::readyReadStandardError, this, [this] { onOutput(QProcess::StandardError); });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || m_proc != proc)
            return;
        proc->deleteLater();
        emitFailed(tr("Could not start %1: %2").arg(m_bol, proc->errorString()));
    });
    connect(proc, &QProcess::finished, this, [this, proc](int code, QProcess::ExitStatus status) {
        if (m_proc != proc)
            return;
        proc->deleteLater();
        closeSignIn();
        const bool wasPlay = m_current == "play";
        if (wasPlay && m_running) {
            m_running = false;
            m_parent->instance()->setMinecraftRunning(false);
        }
        if (m_aborting)
            return;
        if (status != QProcess::NormalExit || code != 0) {
            emitFailed(tr("bedrock-on-linux %1 failed (exit code %2). See the log above.").arg(m_current).arg(code));
            return;
        }
        if (m_current == "setup") {
            QFile marker(QDir(m_versionDir).filePath(BOL_PREPARED_MARKER));
            if (marker.open(QIODevice::WriteOnly))
                marker.close();
        }
        if (wasPlay)
            emit logLine(tr("Minecraft exited."), MessageLevel::Launcher);
        runNext();
    });

    if (m_current == "play") {
        m_running = true;
        m_parent->instance()->setMinecraftRunning(true);
    }
    proc->start(m_bol, { m_current });
}

void RunStep::onOutput(QProcess::ProcessChannel channel)
{
    if (!m_proc)
        return;
    m_proc->setReadChannel(channel);
    QByteArray& buf = m_partial[channel == QProcess::StandardOutput ? 0 : 1];
    buf += m_proc->readAll();
    static const QRegularExpression ansi(QStringLiteral("\\x1b\\[[0-9;?]*[A-Za-z]"));
    qsizetype nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
        QString line = QString::fromUtf8(buf.left(nl)).remove(ansi).remove('\r');
        buf.remove(0, nl + 1);
        if (line.trimmed().isEmpty())
            continue;
        emit logLine(line, channel == QProcess::StandardError ? MessageLevel::Error : MessageLevel::Message);
        // BedrockOnLinux: "Microsoft sign-in → https://www.microsoft.com/link code ABCD1234"
        static const QRegularExpression signIn(QStringLiteral("sign-in\\W+(https?://\\S+)\\s+code\\s+(\\S+)"));
        if (m_current == "login")
            if (const auto m = signIn.match(line); m.hasMatch())
                showSignIn(m.captured(1), m.captured(2));
    }
}

void RunStep::showSignIn(const QString& url, const QString& code)
{
    closeSignIn();
    QGuiApplication::clipboard()->setText(code);
    auto* box = new QMessageBox(QMessageBox::Information, tr("Sign in to Microsoft"),
                                tr("Minecraft needs your Microsoft account.<br><br>"
                                   "Open <a href=\"%1\">%1</a> and enter this code:<br><br>"
                                   "<span style=\"font-size:x-large\"><b>%2</b></span><br><br>"
                                   "The code is already copied to your clipboard. This window closes once you are signed in.")
                                    .arg(url.toHtmlEscaped(), code.toHtmlEscaped()),
                                QMessageBox::Close, QApplication::activeWindow());
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::RichText);
    box->setTextInteractionFlags(Qt::TextBrowserInteraction);  // clickable link, selectable code
    m_signIn = box;
    box->show();
    QDesktopServices::openUrl(QUrl(url));
}

void RunStep::closeSignIn()
{
    if (m_signIn)
        m_signIn->close();
}

bool RunStep::abort()
{
    // "Kill" in Prism: stop BedrockOnLinux, which shuts its Wine session down.
    m_aborting = true;
    m_queue.clear();
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->terminate();
        if (!m_proc->waitForFinished(10000))
            m_proc->kill();
    }
    if (m_running) {
        m_running = false;
        m_parent->instance()->setMinecraftRunning(false);
    }
    emitAborted();
    return true;
}

#endif

void RunStep::done()
{
    m_timer.stop();
    if (m_running) {
        m_running = false;
        m_parent->instance()->setMinecraftRunning(false);
    }
    emitSucceeded();
}

#ifdef Q_OS_WIN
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
#endif

}  // namespace Bedrock

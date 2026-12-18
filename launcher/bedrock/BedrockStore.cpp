// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace Bedrock {

static constexpr auto VERSION_INFO_FILE = "bedrock-version.json";

Store::Store(const QString& root, QObject* parent) : QObject(parent), m_root(root)
{
    QDir().mkpath(versionsDir());
    QDir().mkpath(downloadsDir());
    QDir().mkpath(cacheDir());
}

QString Store::versionsDir() const
{
    return QDir(m_root).filePath("versions");
}
QString Store::downloadsDir() const
{
    return QDir(m_root).filePath("downloads");
}
QString Store::cacheDir() const
{
    return QDir(m_root).filePath("cache");
}

QString Store::bolHome() const
{
    return QDir(m_root).filePath("bedrock-on-linux");
}

static QJsonObject readJson(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

static bool writeJson(const QString& path, const QJsonObject& o)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}

QString Store::bolExecutable() const
{
    const QString saved = readJson(QDir(m_root).filePath("linux.json")).value("bolExecutable").toString();
    if (!saved.isEmpty() && QFileInfo(saved).isExecutable())
        return saved;
    return QStandardPaths::findExecutable("bedrock-on-linux");
}

void Store::setBolExecutable(const QString& path)
{
    const QString file = QDir(m_root).filePath("linux.json");
    auto o = readJson(file);
    o["bolExecutable"] = path;
    writeJson(file, o);
}

bool Store::pointBolAt(const InstalledVersion& v, QString* error) const
{
    // BedrockOnLinux runs whatever build <BOL_HOME>/content links to and reads game_dir from settings.json.
    const QString home = bolHome();
    QDir().mkpath(home);
    const QString content = QDir(home).filePath("content");
    const QFileInfo ci(content);
    if (ci.isSymLink() || ci.isFile())
        QFile::remove(content);
    else if (ci.isDir())
        QDir(content).removeRecursively();
    if (!QFile::link(v.dir, content)) {
        if (error)
            *error = QObject::tr("Could not link %1 to %2.").arg(content, v.dir);
        return false;
    }
    const QString settings = QDir(home).filePath("settings.json");
    auto o = readJson(settings);
    o["game_dir"] = v.dir;
    o["mc_version"] = v.name;
    if (!writeJson(settings, o)) {
        if (error)
            *error = QObject::tr("Could not write %1.").arg(settings);
        return false;
    }
    return true;
}

QString Store::uwpDataParkingDir(const QString& family) const
{
    // Must be on the same volume as %LOCALAPPDATA%\Packages so worlds can be moved (not copied).
    const QString local = QProcessEnvironment::systemEnvironment().value("LOCALAPPDATA");
    return QDir::toNativeSeparators(QDir(local).filePath("PrismLauncher-Bedrock/uwp-data/" + family));
}

QList<InstalledVersion> Store::installed() const
{
    QList<InstalledVersion> result;
    QDir dir(versionsDir());
    for (const auto& entry : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile f(QDir(entry.absoluteFilePath()).filePath(VERSION_INFO_FILE));
        if (!f.open(QIODevice::ReadOnly))
            continue;  // incomplete / foreign folder
        const auto o = QJsonDocument::fromJson(f.readAll()).object();
        InstalledVersion v;
        v.id = entry.fileName();
        v.name = o.value("name").toString();
        v.preview = o.value("preview").toBool();
        v.kind = o.value("kind").toString() == "gdk" ? PackageKind::Gdk : PackageKind::Uwp;
        v.installedAt = QDateTime::fromString(o.value("installedAt").toString(), Qt::ISODate);
        v.dir = QDir::toNativeSeparators(entry.absoluteFilePath());
        // Archives built on Linux may name it appxmanifest.xml; Linux file names are case-sensitive.
        if (!v.name.isEmpty() && !QDir(v.dir).entryList({ "AppxManifest.xml" }, QDir::Files).isEmpty())
            result << v;
    }
    std::sort(result.begin(), result.end(), [](const InstalledVersion& a, const InstalledVersion& b) {
        const int c = compareVersionNames(a.name, b.name);
        return c != 0 ? c > 0 : (!a.preview && b.preview);
    });
    return result;
}

const InstalledVersion* Store::findInstalled(const QList<InstalledVersion>& list, const QString& id) const
{
    for (const auto& v : list)
        if (v.id == id)
            return &v;
    return nullptr;
}

bool Store::writeVersionInfo(const QString& dir, const Version& v)
{
    QJsonObject o;
    o["name"] = v.name;
    o["preview"] = v.preview;
    o["kind"] = v.kind == PackageKind::Gdk ? "gdk" : "uwp";
    o["installedAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    QSaveFile f(QDir(dir).filePath(VERSION_INFO_FILE));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}

QString Store::psQuote(const QString& s)
{
    QString escaped = s;
    escaped.replace('\'', "''");
    return '\'' + escaped + '\'';
}

void Store::runPowerShell(QObject* ctx, const QString& script, PsCallback cb)
{
    const QString full = QStringLiteral(
                             "$ErrorActionPreference = 'Stop'\n"
                             "$ProgressPreference = 'SilentlyContinue'\n"
                             "[Console]::OutputEncoding = [Text.Encoding]::UTF8\n"
                             "try {\n%1\n} catch {\n"
                             "  [Console]::Error.WriteLine(($_ | Out-String).Trim())\n"
                             "  exit 1\n}\n")
                             .arg(script);
    const QByteArray utf16(reinterpret_cast<const char*>(full.utf16()), full.size() * 2);

#ifndef Q_OS_WIN
    Q_UNUSED(utf16)
    cb({ false, {}, QObject::tr("PowerShell is only available on Windows.") });
    return;
#else
    auto* proc = new QProcess();
    proc->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
    QPointer<QObject> guard(ctx);
    QObject::connect(proc, &QProcess::finished, proc, [proc, cb, guard](int code, QProcess::ExitStatus status) {
        PsResult r;
        r.ok = status == QProcess::NormalExit && code == 0;
        r.out = QString::fromUtf8(proc->readAllStandardOutput()).trimmed();
        r.err = QString::fromLocal8Bit(proc->readAllStandardError()).trimmed();
        proc->deleteLater();
        if (guard)
            cb(r);
    });
    QObject::connect(proc, &QProcess::errorOccurred, proc, [proc, cb, guard](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        proc->deleteLater();
        if (guard)
            cb({ false, {}, QObject::tr("Could not start powershell.exe: %1").arg(proc->errorString()) });
    });
    proc->start("powershell.exe", { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-EncodedCommand",
                                    QString::fromLatin1(utf16.toBase64()) });
#endif
}

QString Store::psUnregisterSnippet(const QString& packageName, const QString& family, const QString& parkingDir)
{
    return QStringLiteral(R"PS(
$pkg = Get-AppxPackage -Name %1 | Select-Object -First 1
if ($pkg) {
  # UWP builds keep worlds inside the package's LocalState, which removal of a Store package deletes.
  $ls = Join-Path $env:LOCALAPPDATA ('Packages\' + %2 + '\LocalState\games\com.mojang')
  if (Test-Path -LiteralPath $ls) {
    New-Item -ItemType Directory -Force -Path %3 | Out-Null
    $dst = Join-Path %3 'com.mojang'
    if (Test-Path -LiteralPath $dst) { Rename-Item -LiteralPath $dst -NewName ('com.mojang.backup-' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
    Move-Item -LiteralPath $ls -Destination $dst
  }
  if ($pkg.IsDevelopmentMode) {
    Remove-AppxPackage -Package $pkg.PackageFullName -PreserveApplicationData
  } else {
    Remove-AppxPackage -Package $pkg.PackageFullName
  }
}
)PS")
        .arg(psQuote(packageName), psQuote(family), psQuote(parkingDir));
}

void Store::queryRegistered(const QString& packageName, std::function<void(RegisteredPackage)> cb)
{
#ifndef Q_OS_WIN
    // Nothing is registered with an OS package manager on Linux.
    Q_UNUSED(packageName)
    cb({});
    return;
#endif
    const QString script = QStringLiteral(R"PS(
$p = Get-AppxPackage -Name %1 | Select-Object -First 1
if ($p) {
  [pscustomobject]@{ fullName = $p.PackageFullName; location = $p.InstallLocation; version = $p.Version; dev = [bool]$p.IsDevelopmentMode } | ConvertTo-Json -Compress
}
)PS")
                               .arg(psQuote(packageName));
    runPowerShell(this, script, [cb](const PsResult& r) {
        RegisteredPackage p;
        const auto o = QJsonDocument::fromJson(r.out.toUtf8()).object();
        if (r.ok && !o.isEmpty()) {
            p.present = true;
            p.fullName = o.value("fullName").toString();
            p.location = o.value("location").toString();
            p.version = o.value("version").toString();
            p.developmentMode = o.value("dev").toBool();
        }
        cb(p);
    });
}

void Store::activateAndLaunch(const InstalledVersion& v, PsCallback cb)
{
    const QString park = uwpDataParkingDir(v.packageFamily());
    const QString script = QStringLiteral(R"PS(
$dir = %1
$mf = Join-Path $dir 'AppxManifest.xml'
[xml]$m = Get-Content -LiteralPath $mf -Raw
$appId = @($m.Package.Applications.Application)[0].Id
$pkg = Get-AppxPackage -Name %2 | Select-Object -First 1
$current = $false
if ($pkg -and $pkg.InstallLocation) {
  $current = ([IO.Path]::GetFullPath($pkg.InstallLocation).TrimEnd('\') -ieq [IO.Path]::GetFullPath($dir).TrimEnd('\'))
}
if (-not $current) {
  %4
  Add-AppxPackage -Register $mf -ForceApplicationShutdown
  if (%5) {
    # Bring parked UWP worlds back for UWP builds.
    $src = Join-Path %6 'com.mojang'
    $games = Join-Path $env:LOCALAPPDATA ('Packages\' + %3 + '\LocalState\games')
    if ((Test-Path -LiteralPath $src) -and -not (Test-Path -LiteralPath (Join-Path $games 'com.mojang'))) {
      New-Item -ItemType Directory -Force -Path $games | Out-Null
      Move-Item -LiteralPath $src -Destination (Join-Path $games 'com.mojang')
    }
  }
}
Start-Process -FilePath 'explorer.exe' -ArgumentList ('shell:AppsFolder\' + %3 + '!' + $appId)
)PS")
                               .arg(psQuote(v.dir), psQuote(v.packageName()), psQuote(v.packageFamily()),
                                    psUnregisterSnippet(v.packageName(), v.packageFamily(), park),
                                    v.kind == PackageKind::Uwp ? "$true" : "$false", psQuote(park));
    runPowerShell(this, script, cb);
}

void Store::removeVersion(const InstalledVersion& v, PsCallback cb)
{
#ifndef Q_OS_WIN
    if (QDir(v.dir).removeRecursively())
        cb({ true, {}, {} });
    else
        cb({ false, {}, QObject::tr("Could not delete %1.").arg(v.dir) });
    return;
#endif
    const QString park = uwpDataParkingDir(v.packageFamily());
    const QString script = QStringLiteral(R"PS(
$dir = %1
$pkg = Get-AppxPackage -Name %2 | Select-Object -First 1
if ($pkg -and $pkg.InstallLocation -and ([IO.Path]::GetFullPath($pkg.InstallLocation).TrimEnd('\') -ieq [IO.Path]::GetFullPath($dir).TrimEnd('\'))) {
  %3
}
Remove-Item -LiteralPath $dir -Recurse -Force
)PS")
                               .arg(psQuote(v.dir), psQuote(v.packageName()),
                                    psUnregisterSnippet(v.packageName(), v.packageFamily(), park));
    runPowerShell(this, script, cb);
}

}  // namespace Bedrock

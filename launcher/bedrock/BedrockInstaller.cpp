// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockInstaller.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFutureWatcher>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QUrl>
#include <QXmlStreamReader>
#include <QtConcurrent>

#include "MMCZip.h"

namespace Bedrock {

// GitHub repository whose releases hold GDK build archives (.zip of a decrypted game folder), one release per version,
// tagged with the plain version name ("1.26.65.1"). Asset names differ in case between releases
// (MICROSOFT.MINECRAFTUWP_... vs Microsoft.MinecraftUWP_...), so the asset is looked up through the API, not guessed.
// Leave empty to only allow importing archives from disk. Used on Linux, where GDK builds can't be decrypted.
static constexpr auto BUILD_ARCHIVE_REPO = "bubbles-wow/mcbe-gdk-unpack-archive";

// Windows Update (FE3) endpoint that resolves an update id into a time-limited .appx URL.
// Release/Preview builds need no account; protocol as used by MCMrARM/mc-w10-version-launcher (GPL-3.0).
static constexpr auto FE3_URL = "https://fe3.delivery.mp.microsoft.com/ClientWebService/client.asmx/secured";

static QString fe3Request(const QString& updateId)
{
    const auto now = QDateTime::currentDateTimeUtc();
    const auto fmt = [](const QDateTime& d) { return d.toString("yyyy-MM-dd'T'HH:mm:ss.zzz'Z'"); };
    return QStringLiteral(
               R"(<s:Envelope xmlns:a="http://www.w3.org/2005/08/addressing" xmlns:s="http://www.w3.org/2003/05/soap-envelope">)"
               R"(<s:Header>)"
               R"(<a:Action s:mustUnderstand="1">http://www.microsoft.com/SoftwareDistribution/Server/ClientWebService/GetExtendedUpdateInfo2</a:Action>)"
               R"(<a:MessageID>urn:uuid:5754a03d-d8d5-489f-b24d-efc31b3fd32d</a:MessageID>)"
               R"(<a:To s:mustUnderstand="1">%1</a:To>)"
               R"(<o:Security s:mustUnderstand="1" xmlns:o="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd">)"
               R"(<Timestamp xmlns="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd">)"
               R"(<Created>%2</Created><Expires>%3</Expires></Timestamp>)"
               R"(<wuws:WindowsUpdateTicketsToken wsu:id="ClientMSA" )"
               R"(xmlns:wsu="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd" )"
               R"(xmlns:wuws="http://schemas.microsoft.com/msus/2014/10/WindowsUpdateAuthorization">)"
               R"(<TicketType Name="AAD" Version="1.0" Policy="MBI_SSL"></TicketType>)"
               R"(</wuws:WindowsUpdateTicketsToken></o:Security></s:Header>)"
               R"(<s:Body><GetExtendedUpdateInfo2 xmlns="http://www.microsoft.com/SoftwareDistribution/Server/ClientWebService">)"
               R"(<updateIDs><UpdateIdentity><UpdateID>%4</UpdateID><RevisionNumber>1</RevisionNumber></UpdateIdentity></updateIDs>)"
               R"(<infoTypes><XmlUpdateFragmentType>FileUrl</XmlUpdateFragmentType></infoTypes>)"
               R"(<deviceAttributes>E:BranchReadinessLevel=CBB&amp;FlightRing=Retail&amp;App=WU&amp;OSArchitecture=AMD64&amp;)"
               R"(DeviceFamily=Windows.Desktop&amp;OSVersion=10.0.17134.472</deviceAttributes>)"
               R"(</GetExtendedUpdateInfo2></s:Body></s:Envelope>)")
        .arg(FE3_URL, fmt(now), fmt(now.addSecs(300)), updateId.toHtmlEscaped());
}

Installer::Installer(Store* store, const Version& version, QObject* parent) : QObject(parent), m_store(store), m_version(version) {}

void Installer::setLocalArchive(const QString& path)
{
    m_localArchive = path;
}

bool Installer::archiveMode() const
{
#ifdef Q_OS_WIN
    return !m_localArchive.isEmpty();
#else
    return true;
#endif
}

QString Installer::archiveReleaseUrl(const Version& v)
{
    const QString repo = QString::fromUtf8(BUILD_ARCHIVE_REPO).trimmed();
    if (repo.isEmpty())
        return {};
    return QString("https://api.github.com/repos/%1/releases/tags/%2").arg(repo, QString::fromUtf8(QUrl::toPercentEncoding(v.name)));
}

void Installer::resolveArchiveUrl()
{
    const QString api = archiveReleaseUrl(m_version);
    if (api.isEmpty())
        return finish(false, tr("Bedrock %1 is not installed, and no build archive repository is set "
                                "(BUILD_ARCHIVE_REPO in launcher/bedrock/BedrockInstaller.cpp).\n\n"
                                "Import a build archive from the instance's Version page instead.")
                                 .arg(m_version.name));

    emit progress(tr("Looking up the build archive for %1...").arg(m_version.name), 0, -1);
    QNetworkRequest req{ QUrl(api) };
    req.setRawHeader("Accept", "application/vnd.github+json");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(60000);
    m_reply = m_nam.get(req);
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply.data()] {
        reply->deleteLater();
        if (m_cancelled)
            return finish(false, tr("Cancelled."));
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (http == 404)
            return finish(false, tr("No build archive of %1 %2 has been published yet.\n\n"
                                    "Import a build archive from the instance's Version page instead.")
                                     .arg(m_version.displayChannel(), m_version.name));
        if (reply->error() != QNetworkReply::NoError)
            return finish(false, tr("Looking up the build archive failed: %1").arg(reply->errorString()));

        // Pick the .zip of this channel's package (the release also carries a loose Minecraft.Windows.exe).
        const QString package = m_version.packageName() + "_";
        QString url;
        for (const auto& a : QJsonDocument::fromJson(reply->readAll()).object().value("assets").toArray()) {
            const auto asset = a.toObject();
            const QString name = asset.value("name").toString();
            if (name.startsWith(package, Qt::CaseInsensitive) && name.endsWith(".zip", Qt::CaseInsensitive)) {
                url = asset.value("browser_download_url").toString();
                break;
            }
        }
        if (url.isEmpty())
            return finish(false, tr("The %1 release has no %2 build archive.").arg(m_version.name, m_version.packageName()));
        download({ url }, 0);
    });
}

QString Installer::downloadPath() const
{
    if (archiveMode())
        return QDir(m_store->downloadsDir()).filePath(m_version.id() + ".zip");
    return QDir(m_store->downloadsDir()).filePath(m_version.id() + (m_version.kind == PackageKind::Gdk ? ".msixvc" : ".appx"));
}

void Installer::start()
{
    if (archiveMode()) {
        if (!m_localArchive.isEmpty())
            return extractArchive(m_localArchive, false);
        if (QFileInfo(downloadPath()).size() > 0)
            return extractArchive(downloadPath(), true);
        // UWP-era .appx packages aren't encrypted: they are plain zips of the game folder, fetched straight from Microsoft.
        if (m_version.kind == PackageKind::Uwp)
            return resolveUwpUrl();
        return resolveArchiveUrl();
    }
    // A finished download from an earlier, failed attempt is reused (only complete files lose the .part suffix).
    if (QFileInfo(downloadPath()).size() > 0) {
        extract();
        return;
    }
    if (m_version.kind == PackageKind::Gdk)
        download(m_version.gdkUrls, 0);
    else
        resolveUwpUrl();
}

void Installer::cancel()
{
    m_cancelled = true;
    if (m_reply)
        m_reply->abort();
}

void Installer::finish(bool ok, const QString& error)
{
    if (m_done)
        return;
    m_done = true;
    emit finished(ok, error);
}

void Installer::resolveUwpUrl()
{
    emit progress(tr("Asking Microsoft for the download link..."), 0, -1);
    QNetworkRequest req{ QUrl(FE3_URL) };
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/soap+xml; charset=utf-8");
    m_reply = m_nam.post(req, fe3Request(m_version.uwpUpdateId).toUtf8());
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply.data()] {
        reply->deleteLater();
        if (m_cancelled)
            return finish(false, tr("Cancelled."));
        if (reply->error() != QNetworkReply::NoError)
            return finish(false, tr("Windows Update request failed: %1").arg(reply->errorString()));

        QString url;
        QXmlStreamReader xml(reply->readAll());
        while (!xml.atEnd() && url.isEmpty()) {
            if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == QLatin1String("Url")) {
                const QString u = xml.readElementText();
                if (u.startsWith("http://tlu.dl.delivery.mp.microsoft.com/"))
                    url = u;
            }
        }
        if (url.isEmpty())
            return finish(false, tr("Windows Update did not return a download link for %1.").arg(m_version.name));
        download({ url }, 0);
    });
}

void Installer::download(const QStringList& urls, int index)
{
    if (index >= urls.size())
        return finish(false, tr("No download link for %1 is available.").arg(m_version.name));

    const QString part = downloadPath() + ".part";
    m_file.setFileName(part);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return finish(false, tr("Cannot write %1: %2").arg(part, m_file.errorString()));

    const QString status = tr("Downloading %1 %2...").arg(m_version.displayChannel(), m_version.name);
    emit progress(status, 0, -1);

    QNetworkRequest req{ QUrl(urls[index]) };
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(60000);  // abort when no data arrives for a minute
    m_reply = m_nam.get(req);
    m_reply->setReadBufferSize(4 * 1024 * 1024);
    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        if (m_file.write(m_reply->readAll()) < 0)
            m_reply->abort();
    });
    connect(m_reply, &QNetworkReply::downloadProgress, this,
            [this, status](qint64 done, qint64 total) { emit progress(status, done, total > 0 ? total : -1); });
    connect(m_reply, &QNetworkReply::finished, this, [this, urls, index, part, reply = m_reply.data()] {
        reply->deleteLater();
        m_file.write(reply->readAll());
        const bool writeOk = m_file.error() == QFileDevice::NoError;
        const QString writeErr = m_file.errorString();
        m_file.close();

        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (m_cancelled) {
            QFile::remove(part);
            return finish(false, tr("Cancelled."));
        }
        if (!writeOk) {
            QFile::remove(part);
            return finish(false, tr("Writing the download failed: %1").arg(writeErr));
        }
        if (reply->error() != QNetworkReply::NoError || http >= 400) {
            QFile::remove(part);
            if (index + 1 < urls.size())
                return download(urls, index + 1);  // try the next mirror
            return finish(false, tr("Download failed: %1").arg(reply->errorString()));
        }
        QFile::remove(downloadPath());
        if (!QFile::rename(part, downloadPath()))
            return finish(false, tr("Could not finalize the download."));
        extract();
    });
}

void Installer::extract()
{
    if (m_cancelled)
        return finish(false, tr("Cancelled."));
    if (archiveMode())
        return extractArchive(downloadPath(), true);
    const bool gdk = m_version.kind == PackageKind::Gdk;
    emit progress(gdk ? tr("Installing %1 (staging, decrypting and copying - this can take several minutes)...").arg(m_version.name)
                      : tr("Extracting %1...").arg(m_version.name),
                  0, -1);

    const QString dest = QDir::toNativeSeparators(QDir(m_store->versionsDir()).filePath(m_version.id()));
    Store::runPowerShell(this, gdk ? gdkExtractScript() : uwpExtractScript(), [this, dest](const PsResult& r) {
        if (!r.ok)
            return finish(false, r.err.isEmpty() ? tr("Installation failed.") : r.err);
        if (!Store::writeVersionInfo(dest, m_version))
            return finish(false, tr("Could not write version info into %1.").arg(dest));
        QFile::remove(downloadPath());  // packages are ~1 GB; the extracted folder is all that's needed
        finish(true);
    });
}

void Installer::extractArchive(const QString& archive, bool removeArchive)
{
    emit progress(tr("Extracting %1...").arg(m_version.name), 0, -1);
    const QString dest = QDir(m_store->versionsDir()).filePath(m_version.id());
    const Version version = m_version;

    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, archive, removeArchive] {
        watcher->deleteLater();
        const QString error = watcher->result();
        if (m_cancelled)
            return finish(false, tr("Cancelled."));
        if (!error.isEmpty())
            return finish(false, error);
        if (removeArchive)
            QFile::remove(archive);  // ~1 GB; the extracted folder is all that's needed
        finish(true);
    });
    watcher->setFuture(QtConcurrent::run([archive, dest, version]() -> QString {
        const QString tmp = dest + ".partial";
        QDir(tmp).removeRecursively();
        if (!QDir().mkpath(tmp))
            return QObject::tr("Cannot create %1.").arg(tmp);
        if (auto r = MMCZip::extractDir(archive, tmp); !r) {
            QDir(tmp).removeRecursively();
            return QObject::tr("Extracting %1 failed: %2").arg(QFileInfo(archive).fileName(), r.error());
        }
        // The game may sit at the archive root or inside one folder.
        QString root;
        QDirIterator it(tmp, { "Minecraft.Windows.exe" }, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext() && root.isEmpty()) {
            const QDir dir = QFileInfo(it.next()).dir();
            if (dir.exists("AppxManifest.xml") || dir.exists("appxmanifest.xml"))
                root = dir.absolutePath();
        }
        if (root.isEmpty()) {
            QDir(tmp).removeRecursively();
            return QObject::tr("%1 is not a Bedrock build: it has no Minecraft.Windows.exe next to an AppxManifest.xml.")
                .arg(QFileInfo(archive).fileName());
        }
        QDir(dest).removeRecursively();
        if (!QDir().rename(root, dest)) {
            QDir(tmp).removeRecursively();
            return QObject::tr("Could not move the build into %1.").arg(dest);
        }
        QDir(tmp).removeRecursively();
        if (!Store::writeVersionInfo(dest, version))
            return QObject::tr("Could not write version info into %1.").arg(dest);
        return {};
    }));
}

QString Installer::uwpExtractScript() const
{
    const QString dest = QDir::toNativeSeparators(QDir(m_store->versionsDir()).filePath(m_version.id()));
    return QStringLiteral(R"PS(
$file = %1
$dest = %2
$tmp = $dest + '.partial'
if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
New-Item -ItemType Directory -Path $tmp | Out-Null
& (Join-Path $env:SystemRoot 'System32\tar.exe') -xf $file -C $tmp
if ($LASTEXITCODE -ne 0) { throw "Extracting the package failed (tar exit code $LASTEXITCODE). The download may be corrupt." }
# Unsigned layout so Windows accepts it as a developer-mode registration.
Remove-Item -LiteralPath (Join-Path $tmp 'AppxSignature.p7x') -Force -ErrorAction SilentlyContinue
if (-not (Test-Path -LiteralPath (Join-Path $tmp 'AppxManifest.xml'))) { throw 'The package has no AppxManifest.xml.' }
Move-Item -LiteralPath $tmp -Destination $dest
)PS")
        .arg(Store::psQuote(QDir::toNativeSeparators(downloadPath())), Store::psQuote(dest));
}

QString Installer::gdkExtractScript() const
{
    // GDK packages are encrypted XVC containers. Windows (Gaming Services) can only decrypt them for an account that
    // has the Store license, so we let Windows stage the package, copy the decrypted game out, then unstage it.
    // Approach from MCMrARM/mc-w10-version-launcher (GPL-3.0).
    const QString dest = QDir::toNativeSeparators(QDir(m_store->versionsDir()).filePath(m_version.id()));
    // CDN file name is the package full name, e.g. MICROSOFT.MINECRAFTUWP_1.21.12004.0_x64__8wekyb3d8bbwe.msixvc
    const QString fullName = QFileInfo(QUrl(m_version.gdkUrls.value(0)).path()).completeBaseName();
    const QString pkgVersion = fullName.section('_', 1, 1);
    const QString park = m_store->uwpDataParkingDir(m_version.packageFamily());

    return QStringLiteral(R"PS(
$file = %1
$dest = %2
$pkgName = %3
$fam = %4
$fullName = %5
$pkgVersion = %6
$tmp = $dest + '.partial'
if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }

# Staging conflicts with any registered build of the same package.
%7

try {
  Add-AppxPackage -Path $file -Stage
} catch {
  throw ("Windows could not stage the package. Make sure you own Minecraft and have installed " +
         $(if ($pkgName -like '*Beta') { 'Minecraft Preview' } else { 'Minecraft' }) +
         " from the Microsoft Store / Xbox app at least once (that installs the decryption license).`n`n" + $_.Exception.Message)
}

try {
  # Locate the staged files.
  $loc = $null
  $p = Get-AppxPackage -Name $pkgName -PackageTypeFilter Main | Where-Object { $_.PackageFullName -ieq $fullName } | Select-Object -First 1
  if ($p) { $loc = $p.InstallLocation }
  if (-not $loc) {
    try {
      $null = [Windows.Management.Deployment.PackageManager, Windows.Management.Deployment, ContentType = WindowsRuntime]
      $pp = (New-Object Windows.Management.Deployment.PackageManager).FindPackage($fullName)
      if ($pp) { $loc = $pp.InstalledLocation.Path }
    } catch {}
  }
  if (-not $loc) {
    foreach ($drive in Get-PSDrive -PSProvider FileSystem) {
      foreach ($game in Get-ChildItem -LiteralPath (Join-Path $drive.Root 'XboxGames') -Directory -ErrorAction SilentlyContinue) {
        $candidate = Join-Path $game.FullName 'Content'
        $cm = Join-Path $candidate 'AppxManifest.xml'
        if (Test-Path -LiteralPath $cm) {
          [xml]$x = Get-Content -LiteralPath $cm -Raw
          if ($x.Package.Identity.Name -ieq $pkgName -and $x.Package.Identity.Version -eq $pkgVersion) { $loc = $candidate }
        }
      }
    }
  }
  if (-not $loc) { throw 'The package was staged but its files could not be found (looked in <drive>:\XboxGames).' }
  $item = Get-Item -LiteralPath $loc
  if ($item.LinkType -and $item.Target) { $loc = @($item.Target)[0] }

  $srcExe = Join-Path $loc 'Minecraft.Windows.exe'
  if (-not (Test-Path -LiteralPath $srcExe)) { throw "Minecraft.Windows.exe not found in $loc" }
  [xml]$sm = Get-Content -LiteralPath (Join-Path $loc 'AppxManifest.xml') -Raw
  $appId = @($sm.Package.Applications.Application)[0].Id

  # The exe is only readable decrypted from inside the package's own context.
  $tmpExe = Join-Path $env:TEMP ('PrismBedrock_' + [guid]::NewGuid().ToString() + '.exe')
  $doneFile = $tmpExe + '.done'
  $cmdArgs = '/c copy /y "' + $srcExe + '" "' + $tmpExe + '" & echo done> "' + $doneFile + '"'
  Invoke-CommandInDesktopPackage -PackageFamilyName $fam -AppId $appId -Command (Join-Path $env:SystemRoot 'System32\cmd.exe') -Args $cmdArgs
  $deadline = (Get-Date).AddMinutes(3)
  while (-not (Test-Path -LiteralPath $doneFile) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 250 }
  Remove-Item -LiteralPath $doneFile -Force -ErrorAction SilentlyContinue
  if (-not (Test-Path -LiteralPath $tmpExe) -or (Get-Item -LiteralPath $tmpExe).Length -eq 0) {
    throw ('Could not decrypt Minecraft.Windows.exe. This usually means the game license is not installed for your Windows account - ' +
           'install Minecraft from the Microsoft Store / Xbox app once, then try again.')
  }

  # Copy everything else (these files are readable directly), then the decrypted exe.
  & robocopy $loc $tmp /E /XF Minecraft.Windows.exe /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
  if ($LASTEXITCODE -ge 8) { throw "Copying the game files failed (robocopy exit code $LASTEXITCODE)." }
  Move-Item -LiteralPath $tmpExe -Destination (Join-Path $tmp 'Minecraft.Windows.exe') -Force

  # Make the manifest registrable as a loose development package.
  $mf = Join-Path $tmp 'AppxManifest.xml'
  [xml]$m = Get-Content -LiteralPath $mf -Raw
  $ns = New-Object Xml.XmlNamespaceManager $m.NameTable
  $ns.AddNamespace('f', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10')
  $ns.AddNamespace('r', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities')
  foreach ($a in $m.SelectNodes('//f:Applications/f:Application', $ns)) {
    if ($a.GetAttribute('Executable') -ieq 'GameLaunchHelper.exe') { $a.SetAttribute('Executable', 'Minecraft.Windows.exe') }
  }
  foreach ($n in @($m.SelectNodes('/f:Package/f:Extensions', $ns))) { [void]$n.ParentNode.RemoveChild($n) }
  foreach ($n in @($m.SelectNodes('//r:Capability[@Name="customInstallActions"]', $ns))) { [void]$n.ParentNode.RemoveChild($n) }
  $settings = New-Object Xml.XmlWriterSettings
  $settings.Encoding = New-Object Text.UTF8Encoding($false)
  $settings.Indent = $true
  $w = [Xml.XmlWriter]::Create($mf, $settings)
  try { $m.Save($w) } finally { $w.Close() }
  Remove-Item -LiteralPath (Join-Path $tmp 'AppxSignature.p7x') -Force -ErrorAction SilentlyContinue

  Move-Item -LiteralPath $tmp -Destination $dest
} finally {
  # Unstage so the XboxGames copy doesn't linger.
  try { Remove-AppxPackage -Package $fullName } catch {}
}
)PS")
        .arg(Store::psQuote(QDir::toNativeSeparators(downloadPath())), Store::psQuote(dest), Store::psQuote(m_version.packageName()),
             Store::psQuote(m_version.packageFamily()), Store::psQuote(fullName), Store::psQuote(pkgVersion),
             Store::psUnregisterSnippet(m_version.packageName(), m_version.packageFamily(), park));
}

}  // namespace Bedrock

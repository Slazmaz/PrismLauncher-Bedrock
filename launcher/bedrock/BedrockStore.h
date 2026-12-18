// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] On-disk layout, Windows package management and launching.
#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

#include "BedrockVersion.h"

namespace Bedrock {

/// Linux: marker file in a version folder once `bedrock-on-linux setup` has prepared it.
constexpr auto BOL_PREPARED_MARKER = ".prism-bol-prepared";
constexpr auto BOL_RELEASES = "https://github.com/Wyze3306/BedrockOnLinux/releases/latest";

/// A version extracted into <root>/versions/<id>/ (described by bedrock-version.json).
struct InstalledVersion {
    QString id;
    QString name;
    bool preview = false;
    PackageKind kind = PackageKind::Uwp;
    QString dir;
    QDateTime installedAt;

    QString packageName() const { return preview ? "Microsoft.MinecraftWindowsBeta" : "Microsoft.MinecraftUWP"; }
    QString packageFamily() const { return packageName() + "_8wekyb3d8bbwe"; }
};

/// What Windows currently has registered for a package family.
struct RegisteredPackage {
    bool present = false;
    QString fullName;
    QString location;
    QString version;
    bool developmentMode = false;  ///< false => installed from the Store / Xbox app
};

struct PsResult {
    bool ok = false;
    QString out;
    QString err;
};
using PsCallback = std::function<void(const PsResult&)>;

class Store : public QObject {
    Q_OBJECT
   public:
    explicit Store(const QString& root, QObject* parent = nullptr);

    QString root() const { return m_root; }
    QString versionsDir() const;
    QString downloadsDir() const;
    QString cacheDir() const;
    /// Linux: data folder of the BedrockOnLinux copy Prism drives (BOL_HOME), shared by all Bedrock instances.
    QString bolHome() const;
    /// Linux: the bedrock-on-linux executable (saved choice, else from PATH). Empty if unknown.
    QString bolExecutable() const;
    void setBolExecutable(const QString& path);
    /// Linux: makes BedrockOnLinux run `v` on its next setup/play.
    bool pointBolAt(const InstalledVersion& v, QString* error) const;

    /// UWP worlds are parked here while another build of the same package is registered.
    QString uwpDataParkingDir(const QString& family) const;

    QList<InstalledVersion> installed() const;
    const InstalledVersion* findInstalled(const QList<InstalledVersion>& list, const QString& id) const;
    static bool writeVersionInfo(const QString& dir, const Version& v);

    /// Asynchronously asks Windows which build of `packageName` is registered.
    void queryRegistered(const QString& packageName, std::function<void(RegisteredPackage)> cb);
    /// Registers `v` (unregistering whatever build of its package is present) and starts it.
    void activateAndLaunch(const InstalledVersion& v, PsCallback cb);
    /// Unregisters `v` if active, then deletes its files.
    void removeVersion(const InstalledVersion& v, PsCallback cb);

    /// Runs a PowerShell script (Windows PowerShell 5.1) without a console window.
    static void runPowerShell(QObject* ctx, const QString& script, PsCallback cb);
    /// Single-quoted PowerShell literal.
    static QString psQuote(const QString& s);
    /// Shared PowerShell snippet: parks UWP world data, then removes the registered package.
    static QString psUnregisterSnippet(const QString& packageName, const QString& family, const QString& parkingDir);

   private:
    QString m_root;
};

}  // namespace Bedrock

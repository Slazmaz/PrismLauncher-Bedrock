// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] Fetches the community-maintained Bedrock version databases.
#pragma once

#include <QList>
#include <QNetworkAccessManager>
#include <QObject>

#include "BedrockVersion.h"

namespace Bedrock {

class VersionList : public QObject {
    Q_OBJECT
   public:
    /// UWP-era (.appx) ids: [[name, updateId, type(0=release,1=beta,2=preview)], ...]
    static constexpr auto UWP_DB_URL = "https://raw.githubusercontent.com/ddf8196/mc-w10-versiondb-auto-update/master/versions.json.min";
    /// GDK-era (.msixvc) links: {"release": {name: [urls]}, "preview": {...}}
    static constexpr auto GDK_DB_URL = "https://raw.githubusercontent.com/MinecraftBedrockArchiver/GdkLinks/refs/heads/master/urls.min.json";
    /// GDK-era links with release timestamps: {"releaseVersions": [{"version": "Release 1.21.120.04", "urls": [...], "timestamp": ...}], ...}
    static constexpr auto GDK_DATED_DB_URL =
        "https://raw.githubusercontent.com/LiteLDev/minecraft-windows-gdk-version-db/refs/heads/main/historical_versions.json";

    explicit VersionList(const QString& cacheDir, QObject* parent = nullptr);

    const QList<Version>& versions() const { return m_versions; }
    const Version* find(const QString& id) const;

    /// Loads cached databases (instant), then refreshes from the network.
    void loadCache();
    void refresh();

   signals:
    void updated();
    void refreshFailed(const QString& error);

   private:
    void rebuild();
    void fetch(const QString& url, const QString& cacheFile);

    QString m_cacheDir;
    QNetworkAccessManager m_nam;
    QByteArray m_uwpData;
    QByteArray m_gdkData;
    QByteArray m_gdkDatedData;
    int m_pending = 0;
    QStringList m_errors;
    QList<Version> m_versions;
};

}  // namespace Bedrock

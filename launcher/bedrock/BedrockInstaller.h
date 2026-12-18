// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] Downloads and extracts one Bedrock version into the store.
#pragma once

#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>

#include "BedrockStore.h"
#include "BedrockVersion.h"

class QNetworkReply;

namespace Bedrock {

class Installer : public QObject {
    Q_OBJECT
   public:
    Installer(Store* store, const Version& version, QObject* parent = nullptr);

    /// Installs from a build archive on disk instead of downloading.
    void setLocalArchive(const QString& path);
    /// Whether this build comes from a build archive (always on Linux) rather than from Microsoft.
    bool archiveMode() const;
    /// Address of the GitHub API entry for the release holding `v`'s build archive, empty if none is configured.
    static QString archiveReleaseUrl(const Version& v);

    void start();
    void cancel();
    const Version& version() const { return m_version; }

   signals:
    /// total < 0 => indeterminate
    void progress(const QString& status, qint64 done, qint64 total);
    void finished(bool ok, const QString& error);

   private:
    void resolveUwpUrl();
    void resolveArchiveUrl();
    void download(const QStringList& urls, int index);
    void extract();
    void extractArchive(const QString& archive, bool removeArchive);
    void finish(bool ok, const QString& error = {});

    QString downloadPath() const;
    QString uwpExtractScript() const;
    QString gdkExtractScript() const;

    Store* m_store;
    Version m_version;
    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_reply;
    QFile m_file;
    QString m_localArchive;
    bool m_cancelled = false;
    bool m_done = false;
};

}  // namespace Bedrock

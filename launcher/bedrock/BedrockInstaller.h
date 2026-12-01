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

    void start();
    void cancel();
    const Version& version() const { return m_version; }

   signals:
    /// total < 0 => indeterminate
    void progress(const QString& status, qint64 done, qint64 total);
    void finished(bool ok, const QString& error);

   private:
    void resolveUwpUrl();
    void download(const QStringList& urls, int index);
    void extract();
    void finish(bool ok, const QString& error = {});

    QString downloadPath() const;
    QString uwpExtractScript() const;
    QString gdkExtractScript() const;

    Store* m_store;
    Version m_version;
    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_reply;
    QFile m_file;
    bool m_cancelled = false;
    bool m_done = false;
};

}  // namespace Bedrock

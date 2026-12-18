// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockVersionList.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTimeZone>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace Bedrock {

static constexpr auto UWP_CACHE = "versions_uwp.json";
static constexpr auto GDK_CACHE = "versions_gdk.json";
static constexpr auto GDK_DATED_CACHE = "versions_gdk_dated.json";

namespace {
/// "Release 1.21.120.04" -> "1.21.120.4"
QString normalizeName(QString s)
{
    s = s.section(' ', -1);
    QStringList parts = s.split('.');
    for (auto& p : parts)
        p = QString::number(p.toInt());
    return parts.join('.');
}

const QHash<QString, QDate>& uwpReleaseDates()
{
    static const QHash<QString, QDate> dates = [] {
        QHash<QString, QDate> result;
        QFile f(":/bedrock/uwp-release-dates.json");
        if (f.open(QIODevice::ReadOnly)) {
            const auto o = QJsonDocument::fromJson(f.readAll()).object();
            for (auto it = o.begin(); it != o.end(); ++it)
                result.insert(it.key(), QDate::fromString(it.value().toString(), Qt::ISODate));
        }
        return result;
    }();
    return dates;
}
}  // namespace

VersionList::VersionList(const QString& cacheDir, QObject* parent) : QObject(parent), m_cacheDir(cacheDir)
{
    QDir().mkpath(m_cacheDir);
}

const Version* VersionList::find(const QString& id) const
{
    for (const auto& v : m_versions)
        if (v.id() == id)
            return &v;
    return nullptr;
}

void VersionList::loadCache()
{
    auto read = [this](const char* name) {
        QFile f(QDir(m_cacheDir).filePath(name));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    m_uwpData = read(UWP_CACHE);
    m_gdkData = read(GDK_CACHE);
    m_gdkDatedData = read(GDK_DATED_CACHE);
    rebuild();
}

void VersionList::refresh()
{
    if (m_pending > 0)
        return;
    m_errors.clear();
    m_pending = 3;
    fetch(UWP_DB_URL, UWP_CACHE);
    fetch(GDK_DB_URL, GDK_CACHE);
    fetch(GDK_DATED_DB_URL, GDK_DATED_CACHE);
}

void VersionList::fetch(const QString& url, const QString& cacheFile)
{
    QNetworkRequest req{ QUrl(url) };
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    req.setTransferTimeout(60000);  // abort when no data arrives for a minute
    auto* reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, cacheFile] {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        const bool valid = reply->error() == QNetworkReply::NoError && !QJsonDocument::fromJson(data).isNull();
        if (valid) {
            QByteArray& target = cacheFile == UWP_CACHE ? m_uwpData : cacheFile == GDK_CACHE ? m_gdkData : m_gdkDatedData;
            target = data;
            QSaveFile f(QDir(m_cacheDir).filePath(cacheFile));
            if (f.open(QIODevice::WriteOnly)) {
                f.write(data);
                f.commit();
            }
        } else {
            m_errors << QString("%1: %2").arg(reply->url().toString(), reply->errorString());
        }
        if (--m_pending == 0) {
            rebuild();
            if (!m_errors.isEmpty())
                emit refreshFailed(m_errors.join('\n'));
        }
    });
}

void VersionList::rebuild()
{
    QList<Version> result;
    QHash<QString, int> index;  // id -> position in result
    auto add = [&](const Version& v) {
        if (index.contains(v.id()))
            return;
        index.insert(v.id(), result.size());
        result << v;
    };

    // GDK-era (1.21.120+): the dated database first, then anything only the other one has.
    const auto dated = QJsonDocument::fromJson(m_gdkDatedData).object();
    for (const char* key : { "releaseVersions", "previewVersions" }) {
        for (const auto& entryVal : dated.value(key).toArray()) {
            const auto e = entryVal.toObject();
            Version v;
            v.name = normalizeName(e.value("version").toString());
            v.preview = QString(key) == "previewVersions";
            v.kind = PackageKind::Gdk;
            for (const auto& u : e.value("urls").toArray())
                v.gdkUrls << u.toString();
            if (const auto ts = e.value("timestamp").toInteger(); ts > 0)
                v.released = QDateTime::fromSecsSinceEpoch(ts, QTimeZone::UTC).date();
            if (!v.name.isEmpty() && !v.gdkUrls.isEmpty())
                add(v);
        }
    }
    const auto gdk = QJsonDocument::fromJson(m_gdkData).object();
    for (const char* channel : { "release", "preview" }) {
        const auto obj = gdk.value(channel).toObject();
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            Version v;
            v.name = normalizeName(it.key());
            v.preview = QString(channel) == "preview";
            v.kind = PackageKind::Gdk;
            for (const auto& u : it.value().toArray())
                v.gdkUrls << u.toString();
            if (!v.gdkUrls.isEmpty())
                add(v);
        }
    }

    // UWP-era (.appx); dates come from a bundled table since that era is frozen.
    for (const auto& entryVal : QJsonDocument::fromJson(m_uwpData).array()) {
        const auto e = entryVal.toArray();
        if (e.size() < 3)
            continue;
        const int type = e[2].toInt();
        if (type == 1)  // Xbox Insider "beta" builds need an insider MSA token; not supported
            continue;
        Version v;
        v.name = e[0].toString();
        v.preview = type == 2;
        v.kind = PackageKind::Uwp;
        v.uwpUpdateId = e[1].toString();
        v.released = uwpReleaseDates().value(v.id());
        if (!v.name.isEmpty() && !v.uwpUpdateId.isEmpty())
            add(v);
    }

    std::sort(result.begin(), result.end(), [](const Version& a, const Version& b) {
        const int c = compareVersionNames(a.name, b.name);
        return c != 0 ? c > 0 : (!a.preview && b.preview);
    });
    m_versions = result;
    emit updated();
}

}  // namespace Bedrock

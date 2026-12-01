// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork]
#pragma once

#include <QDate>
#include <QList>
#include <QString>
#include <QStringList>

namespace Bedrock {

/// How a version is distributed by Microsoft.
enum class PackageKind {
    Uwp,  ///< .appx from the Windows Update (FE3) service, unencrypted; up to ~1.21.11x
    Gdk,  ///< encrypted .msixvc from the Xbox CDN; 1.21.120+ (needs Store license to decrypt)
};

struct Version {
    QString name;           ///< e.g. "1.21.120.4"
    bool preview = false;   ///< Minecraft Preview (separate package, separate data)
    PackageKind kind = PackageKind::Uwp;
    QString uwpUpdateId;    ///< FE3 update id (Uwp only)
    QStringList gdkUrls;    ///< CDN mirrors (Gdk only)
    QDate released;         ///< may be invalid (unknown)

    QString packageName() const { return preview ? "Microsoft.MinecraftWindowsBeta" : "Microsoft.MinecraftUWP"; }
    QString packageFamily() const { return packageName() + "_8wekyb3d8bbwe"; }
    QString displayChannel() const { return preview ? QStringLiteral("Preview") : QStringLiteral("Release"); }
    QString displayKind() const { return kind == PackageKind::Gdk ? QStringLiteral("GDK") : QStringLiteral("UWP"); }
    /// Folder name used under the versions directory.
    QString id() const { return (preview ? "preview-" : "release-") + name; }
};

/// Numeric comparison of dotted versions ("1.21.120.4" > "1.21.60.21").
inline int compareVersionNames(const QString& a, const QString& b)
{
    const auto pa = a.split('.');
    const auto pb = b.split('.');
    for (int i = 0; i < std::max(pa.size(), pb.size()); ++i) {
        const int x = i < pa.size() ? pa[i].toInt() : 0;
        const int y = i < pb.size() ? pb[i].toInt() : 0;
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

}  // namespace Bedrock

// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockIntegration.h"

#include <QDir>
#include <QFileDialog>
#include <QMessageBox>

#include "Application.h"
#include "ui/pages/instance/LogPage.h"
#include "ui/pages/instance/NotesPage.h"

#include "BedrockInstance.h"
#include "BedrockPages.h"
#include "BedrockStore.h"
#include "BedrockVersionList.h"

// Registers bedrock.qrc (icon + date table). Launcher_logic is a static library, so the resource must be
// pulled in explicitly; this object file is always linked because InstanceList references loadInstance().
static void initBedrockResources()
{
    Q_INIT_RESOURCE(bedrock);
}
static const int s_resourcesInitialized = (initBedrockResources(), 0);

namespace Bedrock {

Store* store()
{
    static Store* s_store = new Store(QDir(APPLICATION->dataRoot()).filePath("bedrock"), APPLICATION);
    return s_store;
}

VersionList* versionList()
{
    static VersionList* s_list = [] {
        auto* list = new VersionList(store()->cacheDir(), APPLICATION);
        list->loadCache();
        list->refresh();
        return list;
    }();
    return s_list;
}

std::unique_ptr<MinecraftInstance> loadInstance(SettingsObject* globalSettings, std::unique_ptr<SettingsObject> settings, const QString& root)
{
    return std::make_unique<BedrockInstance>(globalSettings, std::move(settings), root);
}

bool isBedrockInstance(const MinecraftInstance* inst)
{
    return dynamic_cast<const BedrockInstance*>(inst) != nullptr;
}

QList<BasePage*> instancePages(MinecraftInstance* inst)
{
    auto* bedrock = static_cast<BedrockInstance*>(inst);
    return { new LogPage(inst), new InstanceVersionPage(bedrock), new NotesPage(inst) };
}

BasePage* createNewInstancePage(NewInstanceDialog* dialog)
{
    return new NewInstancePage(dialog);
}

QString ensureBolExecutable(QWidget* parent)
{
    QString bol = store()->bolExecutable();
    if (!bol.isEmpty())
        return bol;
    QMessageBox::information(parent, QObject::tr("BedrockOnLinux needed"),
                             QObject::tr("Bedrock runs on Linux through BedrockOnLinux (WineGDK).\n\n"
                                         "Download its AppImage from %1, then select it in the next window.")
                                 .arg(BOL_RELEASES));
    bol = QFileDialog::getOpenFileName(parent, QObject::tr("Select bedrock-on-linux"), QDir::homePath(),
                                       QObject::tr("BedrockOnLinux (*.AppImage *.pyz bedrock-on-linux);;All files (*)"));
    if (bol.isEmpty())
        return {};
    QFile::setPermissions(bol, QFile::permissions(bol) | QFileDevice::ExeOwner);
    store()->setBolExecutable(bol);
    return bol;
}

void confirmReplacingStoreInstall(QWidget* parent, bool preview, std::function<void(bool)> done)
{
    const QString pkgName = preview ? "Microsoft.MinecraftWindowsBeta" : "Microsoft.MinecraftUWP";
    store()->queryRegistered(pkgName, [parent, preview, done](const RegisteredPackage& p) {
        bool managed = false;
        for (const auto& iv : store()->installed())
            managed |= QDir::cleanPath(QDir::fromNativeSeparators(iv.dir))
                           .compare(QDir::cleanPath(QDir::fromNativeSeparators(p.location)), Qt::CaseInsensitive) == 0;
        if (!p.present || p.developmentMode || managed)
            return done(true);

        const QString product = preview ? QObject::tr("Minecraft Preview") : QObject::tr("Minecraft");
        const auto answer = QMessageBox::warning(
            parent, QObject::tr("Replace Store installation?"),
            QObject::tr("%1 %2 is installed from the Microsoft Store.\n\n"
                        "Windows can only have one build of it installed at a time, so it will be uninstalled first. "
                        "Your worlds are kept.\n\n"
                        "You can reinstall it from the Store at any time.\n\nContinue?")
                .arg(product, p.version),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        done(answer == QMessageBox::Yes);
    });
}

}  // namespace Bedrock

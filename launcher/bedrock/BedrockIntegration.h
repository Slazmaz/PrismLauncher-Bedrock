// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] The only header upstream Prism files include. Keep this surface tiny.
#pragma once

#include <QList>
#include <QString>

#include <functional>
#include <memory>

class BasePage;
class MinecraftInstance;
class NewInstanceDialog;
class QWidget;
class SettingsObject;

namespace Bedrock {
class Store;
class VersionList;

constexpr auto INSTANCE_TYPE = "Bedrock";

/// InstanceList hook: builds a Bedrock instance from an instance.cfg with InstanceType=Bedrock.
std::unique_ptr<MinecraftInstance> loadInstance(SettingsObject* globalSettings, std::unique_ptr<SettingsObject> settings, const QString& root);

/// NewInstanceDialog hook: the "Bedrock" page in Add Instance.
BasePage* createNewInstancePage(NewInstanceDialog* dialog);

/// InstancePageProvider hook.
bool isBedrockInstance(const MinecraftInstance* inst);
QList<BasePage*> instancePages(MinecraftInstance* inst);

/// Shared state (game files are shared between all Bedrock instances).
Store* store();
VersionList* versionList();

/// Linux: the bedrock-on-linux executable, asking the user to pick it if it isn't known yet. Empty if they cancel.
QString ensureBolExecutable(QWidget* parent);

/// If Windows has the Store/Xbox-app build of the package installed, asks before it gets replaced.
void confirmReplacingStoreInstall(QWidget* parent, bool preview, std::function<void(bool proceed)> done);
}  // namespace Bedrock

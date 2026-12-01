// SPDX-License-Identifier: GPL-3.0-only
// [bedrock-fork] An instance that launches a Bedrock Edition version instead of Java.
#pragma once

#include "minecraft/MinecraftInstance.h"

#include "BedrockVersion.h"

class BedrockInstance : public MinecraftInstance {
    Q_OBJECT
   public:
    BedrockInstance(SettingsObject* globalSettings, std::unique_ptr<SettingsObject> settings, const QString& rootDir);
    ~BedrockInstance() override = default;

    /// e.g. "release-1.21.120.4" (folder name under <data>/bedrock/versions)
    QString versionId() const;
    QString versionName() const;
    bool isPreview() const;
    Bedrock::PackageKind packageKind() const;
    void setVersion(const Bedrock::Version& v);

    void loadSpecificSettings() override;
    void saveNow() override {}
    QSet<QString> traits() const override { return { "bedrock" }; }
    bool canExport() const override { return false; }
    void populateLaunchMenu(QMenu*) override {}
    QList<Task::Ptr> createUpdateTask() override { return {}; }
    LaunchTask* createLaunchTask(AuthSessionPtr account, MinecraftTarget::Ptr targetToJoin) override;
    QStringList verboseDescription(AuthSessionPtr session, MinecraftTarget::Ptr targetToJoin) override;
    QString getStatusbarDescription() override;
    QStringList getLogFileSearchPaths() override { return {}; }
    QStringList extraArguments() override { return {}; }
};

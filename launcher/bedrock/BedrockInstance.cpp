// SPDX-License-Identifier: GPL-3.0-only
#include "BedrockInstance.h"

#include "launch/LaunchTask.h"
#include "launch/steps/TextPrint.h"

#include "BedrockIntegration.h"
#include "BedrockLaunchSteps.h"

BedrockInstance::BedrockInstance(SettingsObject* globalSettings, std::unique_ptr<SettingsObject> settings, const QString& rootDir)
    : MinecraftInstance(globalSettings, std::move(settings), rootDir)
{
    m_settings->registerSetting("BedrockVersionName", "");
    m_settings->registerSetting("BedrockPreview", false);
    m_settings->registerSetting("BedrockKind", "gdk");
    if (m_settings->get("InstanceType").toString() != Bedrock::INSTANCE_TYPE)
        m_settings->set("InstanceType", Bedrock::INSTANCE_TYPE);
}

void BedrockInstance::loadSpecificSettings()
{
    if (isSpecificSettingsLoaded())
        return;
    // The Java instance settings are registered so shared UI keeps working; they are simply unused.
    MinecraftInstance::loadSpecificSettings();
    // ...but MinecraftInstance stamps its own type on the instance, so put ours back.
    if (m_settings->get("InstanceType").toString() != Bedrock::INSTANCE_TYPE)
        m_settings->set("InstanceType", Bedrock::INSTANCE_TYPE);
}

QString BedrockInstance::versionName() const
{
    return m_settings->get("BedrockVersionName").toString();
}

bool BedrockInstance::isPreview() const
{
    return m_settings->get("BedrockPreview").toBool();
}

Bedrock::PackageKind BedrockInstance::packageKind() const
{
    return m_settings->get("BedrockKind").toString() == "uwp" ? Bedrock::PackageKind::Uwp : Bedrock::PackageKind::Gdk;
}

QString BedrockInstance::versionId() const
{
    return (isPreview() ? "preview-" : "release-") + versionName();
}

void BedrockInstance::setVersion(const Bedrock::Version& v)
{
    m_settings->set("BedrockVersionName", v.name);
    m_settings->set("BedrockPreview", v.preview);
    m_settings->set("BedrockKind", v.kind == Bedrock::PackageKind::Uwp ? "uwp" : "gdk");
}

LaunchTask* BedrockInstance::createLaunchTask(AuthSessionPtr, MinecraftTarget::Ptr)
{
    auto process = LaunchTask::create(this);
    auto* pptr = process.get();
    process->appendStep(makeShared<TextPrint>(
        pptr, tr("Minecraft: Bedrock Edition %1 (%2)\n").arg(versionName(), isPreview() ? tr("Preview") : tr("Release")),
        MessageLevel::Launcher));
    process->appendStep(makeShared<Bedrock::InstallStep>(pptr, this));
    process->appendStep(makeShared<Bedrock::RunStep>(pptr, this));

    m_launchProcess = std::move(process);
    emit launchTaskChanged(m_launchProcess.get());
    return m_launchProcess.get();
}

QStringList BedrockInstance::verboseDescription(AuthSessionPtr, MinecraftTarget::Ptr)
{
    return { tr("Minecraft: Bedrock Edition %1 (%2, %3)")
                 .arg(versionName(), isPreview() ? tr("Preview") : tr("Release"),
                      packageKind() == Bedrock::PackageKind::Gdk ? "GDK" : "UWP") };
}

QString BedrockInstance::getStatusbarDescription()
{
    return tr("Bedrock %1%2").arg(versionName(), isPreview() ? tr(" (Preview)") : QString());
}

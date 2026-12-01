# [bedrock-fork] Minecraft Bedrock Edition support (Windows only).
# Kept in its own file so upstream merges only ever touch one include() line.
if(WIN32)
    list(APPEND LAUNCHER_SOURCES
        bedrock/BedrockIntegration.h
        bedrock/BedrockIntegration.cpp
        bedrock/BedrockInstance.h
        bedrock/BedrockInstance.cpp
        bedrock/BedrockLaunchSteps.h
        bedrock/BedrockLaunchSteps.cpp
        bedrock/BedrockPages.h
        bedrock/BedrockPages.cpp
        bedrock/BedrockVersion.h
        bedrock/BedrockVersionList.h
        bedrock/BedrockVersionList.cpp
        bedrock/BedrockStore.h
        bedrock/BedrockStore.cpp
        bedrock/BedrockInstaller.h
        bedrock/BedrockInstaller.cpp
        bedrock/bedrock.qrc
    )
endif()

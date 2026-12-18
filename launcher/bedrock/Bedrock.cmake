# [bedrock-fork] Minecraft Bedrock Edition support (Windows, and Linux through BedrockOnLinux).
# Kept in its own file so upstream merges only ever touch one include() line.
if(WIN32 OR (UNIX AND NOT APPLE))
    add_compile_definitions(PRISM_BEDROCK)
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

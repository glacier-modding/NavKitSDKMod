# 007 First Light's mod SDK (https://github.com/OrfeasZ/ZKntSDK). Mods use only its headers; the SDK installed in the game
# provides the rest at runtime. If ZKNTSDK_DIR is set to a checkout of it, use that. Otherwise, download the SDK at
# ZKNTSDK_COMMIT from GitHub.
if (NOT DEFINED ZKNTSDK_DIR)
    include(FetchContent)
    cmake_policy(SET CMP0135 NEW)
    FetchContent_Declare(
        ZKntSDK
        URL https://github.com/OrfeasZ/ZKntSDK/archive/${ZKNTSDK_COMMIT}.zip
        # The SDK's own CMakeLists builds the whole SDK, which the mod does not need.
        SOURCE_SUBDIR do-not-build
    )

    FetchContent_MakeAvailable(ZKntSDK)
    set(ZKNTSDK_DIR "${zkntsdk_SOURCE_DIR}")
endif ()

if (NOT EXISTS "${ZKNTSDK_DIR}/ZKntSdk/Include/IPluginInterface.hpp")
    message(FATAL_ERROR "ZKNTSDK_DIR is '${ZKNTSDK_DIR}', which is not a checkout of https://github.com/OrfeasZ/ZKntSDK.")
endif ()

find_package(spdlog CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(implot CONFIG REQUIRED)
find_path(CR_INCLUDE_DIRS "cr.h" REQUIRED)

add_library(NavKitZKntSdk INTERFACE)

target_include_directories(NavKitZKntSdk INTERFACE
    "${ZKNTSDK_DIR}/ZKntSdk/Include"
    "${CR_INCLUDE_DIRS}"
)

target_link_libraries(NavKitZKntSdk INTERFACE
    spdlog::spdlog_header_only
    imgui::imgui
    implot::implot
)

# Copies the mod to the game's mods folder on install, when GAME_INSTALL_PATH is the game's install folder.
function(navkitsdkmod_install_to_game MOD_NAME)
    if (EXISTS "${GAME_INSTALL_PATH}/Retail")
        install(FILES $<TARGET_FILE:${MOD_NAME}> DESTINATION "${GAME_INSTALL_PATH}/Retail/mods")
    endif ()
endfunction()

# Hitman: Absolution's mod SDK (https://github.com/pavledev/HitmanAbsolutionSDK), which is 32-bit. Mods build against its
# development package, DevPkg-HitmanAbsolutionSDK, which has the SDK's headers and import library. If HMASDK_DIR is set
# to an extracted copy of it, use that. Otherwise, download it from the SDK's HMASDK_VER release on GitHub.
if (NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Hitman: Absolution is 32-bit, so its mod has to be built for x86. Use an x86 preset.")
endif ()

if (NOT DEFINED HMASDK_DIR)
    if (NOT HMASDK_VER)
        message(FATAL_ERROR
            "Set HMASDK_DIR to an extracted DevPkg-HitmanAbsolutionSDK, from a release or a CI build of "
            "https://github.com/pavledev/HitmanAbsolutionSDK, or set HMASDK_VER to a release that has one."
        )
    endif ()

    include(FetchContent)
    cmake_policy(SET CMP0135 NEW)
    FetchContent_Declare(
        HitmanAbsolutionSDK
        URL https://github.com/pavledev/HitmanAbsolutionSDK/releases/download/${HMASDK_VER}/DevPkg-HitmanAbsolutionSDK.zip
        # The package's CMakeLists only declares the SDK's library, which is done below with the paths this build uses.
        SOURCE_SUBDIR do-not-add
    )

    FetchContent_MakeAvailable(HitmanAbsolutionSDK)
    set(HMASDK_DIR "${hitmanabsolutionsdk_SOURCE_DIR}")
endif ()

if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(HMASDK_LIB "${HMASDK_DIR}/debug/lib/HitmanAbsolutionSDK.lib")
else ()
    set(HMASDK_LIB "${HMASDK_DIR}/release/lib/HitmanAbsolutionSDK.lib")
endif ()

if (NOT EXISTS "${HMASDK_DIR}/include/IModInterface.h" OR NOT EXISTS "${HMASDK_LIB}")
    message(FATAL_ERROR
        "HMASDK_DIR is '${HMASDK_DIR}', which is not an extracted DevPkg-HitmanAbsolutionSDK with ${HMASDK_LIB}."
    )
endif ()

find_package(spdlog CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(implot CONFIG REQUIRED)
find_package(directxtk CONFIG REQUIRED)

add_library(NavKitHitmanAbsolutionSDK INTERFACE)

target_include_directories(NavKitHitmanAbsolutionSDK INTERFACE "${HMASDK_DIR}/include")

target_link_libraries(NavKitHitmanAbsolutionSDK INTERFACE
    "${HMASDK_LIB}"
    spdlog::spdlog_header_only
    imgui::imgui
    implot::implot
    Microsoft::DirectXTK
    dinput8
    dxguid
    winmm
)

# Copies the mod to the game's mods folder on install, when GAME_INSTALL_PATH is the game's folder (the one with
# HMA.exe).
function(navkitsdkmod_install_to_game MOD_NAME)
    if (EXISTS "${GAME_INSTALL_PATH}/HMA.exe")
        install(FILES $<TARGET_FILE:${MOD_NAME}> DESTINATION "${GAME_INSTALL_PATH}/mods")
    endif ()
endfunction()

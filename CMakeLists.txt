cmake_minimum_required(VERSION 3.15)

# The game to build the mod for. Each game has its own mod SDK, so each needs a build of its own.
set(NAVKIT_GAME "HM3" CACHE STRING "The game to build the mod for: HM3 (HITMAN 3), KNT (007 First Light) or HMA (Hitman: Absolution).")
set_property(CACHE NAVKIT_GAME PROPERTY STRINGS HM3 KNT HMA)

if (NOT NAVKIT_GAME MATCHES "^(HM3|KNT|HMA)$")
    message(FATAL_ERROR "NAVKIT_GAME is '${NAVKIT_GAME}'. Set it to HM3, KNT or HMA.")
endif ()

# The vcpkg packages that only one game's SDK headers need. This must be set before project(), which installs them.
if (NAVKIT_GAME STREQUAL "KNT")
    list(APPEND VCPKG_MANIFEST_FEATURES "first-light")
elseif (NAVKIT_GAME STREQUAL "HMA")
    list(APPEND VCPKG_MANIFEST_FEATURES "absolution")
endif ()

# The release workflow updates this version from the conventional commits since the last release.
project(NavKitSDKMod VERSION 1.11.2 LANGUAGES CXX)

# Set C++ standard to C++23.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(NAVKITSDKMOD_COMMON_SOURCES
    src/GameInfo.h
    src/GameLogging.h
    src/JsonHelpers.h
    src/NavKitGame.h
    src/NavKitServer.cpp
    src/NavKitServer.h
)

# HITMAN 3 and 007 First Light share most of their engine, so they share the scene export.
set(NAVKITSDKMOD_GLACIER2_SOURCES
    src/EntityNameCompare.h
    src/EntityTree.cpp
    src/EntityTreeNode.h
    src/Game.h
    src/NavKitScene.h
    src/NavKitSDKMod.cpp
    src/NavKitSDKMod.h
    src/ResourceLib.cpp
    src/ResourceLib.h
    src/SceneExport.cpp
    src/SceneJson.cpp
    src/SceneJson.h
)

# The First Light SDK has no free camera.
set(NAVKITSDKMOD_HM3_SOURCES
    src/CameraView.cpp
    src/CameraView.h
)

set(NAVKITSDKMOD_ABSOLUTION_SOURCES
    src/Absolution/AbsolutionScene.cpp
    src/Absolution/AbsolutionScene.h
    src/Absolution/NavKitSDKMod.cpp
    src/Absolution/NavKitSDKMod.h
)

if (NAVKIT_GAME STREQUAL "HMA")
    add_library(NavKitSDKMod SHARED ${NAVKITSDKMOD_COMMON_SOURCES} ${NAVKITSDKMOD_ABSOLUTION_SOURCES})
else ()
    add_library(NavKitSDKMod SHARED ${NAVKITSDKMOD_COMMON_SOURCES} ${NAVKITSDKMOD_GLACIER2_SOURCES})

    if (NAVKIT_GAME STREQUAL "HM3")
        target_sources(NavKitSDKMod PRIVATE ${NAVKITSDKMOD_HM3_SOURCES})
    endif ()
endif ()

# Let the mod report its version and game to NavKit.
target_compile_definitions(NavKitSDKMod PRIVATE
    NAVKITSDKMOD_VERSION="v${PROJECT_VERSION}"
    NAVKIT_GAME_${NAVKIT_GAME}
    NOMINMAX
    # Keeps windows.h, which the Absolution SDK's headers include first, from bringing in winsock.h, which clashes with
    # the winsock2.h the WebSocket server uses.
    $<$<STREQUAL:${NAVKIT_GAME},HMA>:WIN32_LEAN_AND_MEAN>
)

# Set UTF-8 flag.
target_compile_options(NavKitSDKMod PRIVATE /utf-8)

if (NAVKIT_GAME STREQUAL "HM3")
    # Find latest version at https://github.com/OrfeasZ/ZHMModSDK/releases
    # Set ZHMMODSDK_DIR variable to a local directory to use a local copy of the ZHMModSDK.
    set(ZHMMODSDK_VER "v4.2.1")
    include(cmake/setup-zhmmodsdk.cmake)
    set(NAVKITSDKMOD_SDK_TARGET ZHMModSDK)
elseif (NAVKIT_GAME STREQUAL "KNT")
    # ZKntSDK has no releases, so the mod builds against a commit of https://github.com/OrfeasZ/ZKntSDK.
    # Set ZKNTSDK_DIR variable to a local directory to use a local checkout of the ZKntSDK.
    set(ZKNTSDK_COMMIT "e4af60005b340b6b36c6fc3d532766b5396de7f8")
    include(cmake/setup-zkntsdk.cmake)
    set(NAVKITSDKMOD_SDK_TARGET NavKitZKntSdk)
else ()
    # Find latest version at https://github.com/pavledev/HitmanAbsolutionSDK/releases (one with DevPkg-HitmanAbsolutionSDK.zip)
    # Set HMASDK_DIR variable to a local directory with an extracted DevPkg-HitmanAbsolutionSDK to use a local copy.
    set(HMASDK_VER "v2.1.0")
    include(cmake/setup-hmasdk.cmake)
    set(NAVKITSDKMOD_SDK_TARGET NavKitHitmanAbsolutionSDK)
endif ()

# Add SDK, DX headers and WebSocket server dependencies.
find_package(directx-headers CONFIG REQUIRED)
find_package(libuv CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(simdjson CONFIG REQUIRED)

find_path(UWEBSOCKETS_INCLUDE_DIRS "uwebsockets/App.h" REQUIRED)

set(VCPKG_BUILD_ROOT "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
set(USOCKETS_SEARCH_PATH "${VCPKG_BUILD_ROOT}/lib")

if ("${CMAKE_BUILD_TYPE}" STREQUAL "Debug")
    set(USOCKETS_SEARCH_PATH "${VCPKG_BUILD_ROOT}/debug/lib")
endif ()

find_library(USOCKETS_LIB
    NAMES uSockets
    PATHS "${USOCKETS_SEARCH_PATH}"
    NO_DEFAULT_PATH
    REQUIRED
)

target_include_directories(NavKitSDKMod PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${UWEBSOCKETS_INCLUDE_DIRS}
)

target_link_libraries(NavKitSDKMod PRIVATE
    ${NAVKITSDKMOD_SDK_TARGET}
    Microsoft::DirectX-Guids
    Microsoft::DirectX-Headers
    ws2_32
    $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
    ZLIB::ZLIB
    "${USOCKETS_LIB}"
    simdjson::simdjson
)

if (NAVKIT_GAME STREQUAL "HM3")
    # The released SDK's plugin interface uses ImPlot, so link it when the SDK package has it. A local SDK build has
    # none.
    get_target_property(ZHMMODSDK_LINK_DIRS ZHMModSDK INTERFACE_LINK_DIRECTORIES)
    find_library(ZHMMODSDK_IMPLOT_LIB NAMES implot PATHS ${ZHMMODSDK_LINK_DIRS} NO_DEFAULT_PATH)

    if (ZHMMODSDK_IMPLOT_LIB)
        target_link_libraries(NavKitSDKMod PRIVATE "${ZHMMODSDK_IMPLOT_LIB}")
    endif ()
endif ()

install(TARGETS NavKitSDKMod
    RUNTIME DESTINATION bin
)

# Install the mod to the game folder when the `GAME_INSTALL_PATH` variable is set.
if (NAVKIT_GAME STREQUAL "HM3")
    zhmmodsdk_install(NavKitSDKMod)
else ()
    navkitsdkmod_install_to_game(NavKitSDKMod)
endif ()

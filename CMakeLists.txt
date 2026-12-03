cmake_minimum_required(VERSION 3.15)

# The release workflow updates this version from the conventional commits since the last release.
project(NavKitSDKMod VERSION 1.0.1 LANGUAGES CXX)

# Find latest version at https://github.com/OrfeasZ/ZHMModSDK/releases
# Set ZHMMODSDK_DIR variable to a local directory to use a local copy of the ZHMModSDK.
set(ZHMMODSDK_VER "v4.2.1")
include(cmake/setup-zhmmodsdk.cmake)

# Set C++ standard to C++23.
set(CMAKE_CXX_STANDARD 23)

# Create the NavKitSDKMod mod library.
add_library(NavKitSDKMod SHARED
    src/EntityNameCompare.h
    src/EntityTree.cpp
    src/EntityTreeNode.h
    src/JsonHelpers.h
    src/NavKitScene.h
    src/NavKitSDKMod.cpp
    src/NavKitSDKMod.h
    src/NavKitServer.cpp
    src/NavKitServer.h
    src/ResourceLib.cpp
    src/ResourceLib.h
    src/SceneExport.cpp
)

# Let the mod report its version to NavKit.
target_compile_definitions(NavKitSDKMod PRIVATE NAVKITSDKMOD_VERSION="v${PROJECT_VERSION}")

# Set UTF-8 flag.
set_target_properties(NavKitSDKMod PROPERTIES COMPILE_FLAGS "/utf-8")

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

target_link_libraries(NavKitSDKMod
    ZHMModSDK
    Microsoft::DirectX-Guids
    Microsoft::DirectX-Headers
    ws2_32
    $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
    ZLIB::ZLIB
    "${USOCKETS_LIB}"
    simdjson::simdjson
)

# The released SDK's plugin interface uses ImPlot, so link it when the SDK package has it. A local SDK build has none.
get_target_property(ZHMMODSDK_LINK_DIRS ZHMModSDK INTERFACE_LINK_DIRECTORIES)
find_library(ZHMMODSDK_IMPLOT_LIB NAMES implot PATHS ${ZHMMODSDK_LINK_DIRS} NO_DEFAULT_PATH)

if (ZHMMODSDK_IMPLOT_LIB)
    target_link_libraries(NavKitSDKMod "${ZHMMODSDK_IMPLOT_LIB}")
endif ()

install(TARGETS NavKitSDKMod
    RUNTIME DESTINATION bin
)

# Install the mod to the game folder when the `GAME_INSTALL_PATH` variable is set.
zhmmodsdk_install(NavKitSDKMod)

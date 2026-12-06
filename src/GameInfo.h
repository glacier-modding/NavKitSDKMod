#pragma once

// The game this build of the mod is for. NavKit reads the ID from the welcome message and from the scene, to tell the
// games apart.
#if defined(NAVKIT_GAME_HM3)
constexpr const char* c_NavKitGameId = "HM3";
constexpr const char* c_NavKitGameName = "HITMAN 3";
#elif defined(NAVKIT_GAME_KNT)
constexpr const char* c_NavKitGameId = "KNT";
constexpr const char* c_NavKitGameName = "007 First Light";
#elif defined(NAVKIT_GAME_HMA)
constexpr const char* c_NavKitGameId = "HMA";
constexpr const char* c_NavKitGameName = "Hitman: Absolution";
#else
#error "Define one of NAVKIT_GAME_HM3, NAVKIT_GAME_KNT and NAVKIT_GAME_HMA. Set the NAVKIT_GAME CMake option."
#endif

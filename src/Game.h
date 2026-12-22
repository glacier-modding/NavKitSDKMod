#pragma once

// The game this build of the mod is for, chosen with the NAVKIT_GAME CMake option. HITMAN 3 and 007 First Light share
// most of their engine, so they share the scene export, and this header covers where their SDKs differ. Hitman:
// Absolution has a scene export of its own, under src/Absolution.

#if defined(NAVKIT_GAME_HM3) + defined(NAVKIT_GAME_KNT) + defined(NAVKIT_GAME_HMA) != 1
#error "Define exactly one of NAVKIT_GAME_HM3, NAVKIT_GAME_KNT and NAVKIT_GAME_HMA. Set the NAVKIT_GAME CMake option."
#endif

#if defined(NAVKIT_GAME_HMA)
#error "Hitman: Absolution does not use the HITMAN 3 scene export."
#endif

#include "GameInfo.h"

#if defined(NAVKIT_GAME_HM3)

#include <Common.h>
#include <Functions.h>
#include <Globals.h>
#include <Hooks.h>
#include <IPluginInterface.h>
#include <Logging.h>

#include <Glacier/EntityFactory.h>
#include <Glacier/Enums.h>
#include <Glacier/SGameUpdateEvent.h>
#include <Glacier/TArray.h>
#include <Glacier/ZAIAreaEntity.h>
#include <Glacier/ZActor.h>
#include <Glacier/ZCameraEntity.h>
#include <Glacier/ZEntity.h>
#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZGeomEntity.h>
#include <Glacier/ZMath.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZPhysics.h>
#include <Glacier/ZRender.h>
#include <Glacier/ZResource.h>
#include <Glacier/ZRoom.h>
#include <Glacier/ZScene.h>
#include <Glacier/ZSpatialEntity.h>

using NavKitPluginBase = IPluginInterface;

#define NK_GLOBALS() (&g_NavKitHm3Globals)
#define NK_FUNCTIONS() (&g_NavKitHm3Functions)
#define NK_HOOKS() (&g_NavKitHm3Hooks)

// HITMAN 3's SDK has namespaces of globals, functions and hooks where First Light's has objects, so these stand in for
// the objects, so both are reached the same way.
namespace NavKitHm3 {
    struct GlobalsView {
        decltype(Globals::MemoryManager)& MemoryManager = Globals::MemoryManager;
        decltype(Globals::ResourceContainer)& ResourceContainer = Globals::ResourceContainer;
        decltype(Globals::ResourceManager)& ResourceManager = Globals::ResourceManager;
        decltype(Globals::RoomManager)& RoomManager = Globals::RoomManager;
        decltype(Globals::GameLoopManager)& GameLoopManager = Globals::GameLoopManager;
    };

    struct FunctionsView {
        decltype(Functions::ZResourceContainer_GetResourceReferences)& ZResourceContainer_GetResourceReferences =
            Functions::ZResourceContainer_GetResourceReferences;
    };

    struct HooksView {
        decltype(Hooks::ZEntitySceneContext_LoadScene)& ZEntitySceneContext_LoadScene =
            Hooks::ZEntitySceneContext_LoadScene;
        decltype(Hooks::ZEntitySceneContext_ClearScene)& ZEntitySceneContext_ClearScene =
            Hooks::ZEntitySceneContext_ClearScene;
    };
}

inline NavKitHm3::GlobalsView g_NavKitHm3Globals;
inline NavKitHm3::FunctionsView g_NavKitHm3Functions;
inline NavKitHm3::HooksView g_NavKitHm3Hooks;

// The room manager, which lists the scene's rooms.
#define NK_ROOM_MANAGER() (*Globals::RoomManager)
// The index of the resource a ZResourcePtr points to.
#define NK_RESOURCE_INDEX(p_ResourcePtr) ((p_ResourcePtr).m_nResourceIndex)
// The name of a texture of a render material instance.
#define NK_MATI_TEXTURE_NAME(p_Mati, p_TextureInfo) ((p_TextureInfo).Name)
// The template entity blueprint factories of an aspect entity blueprint factory.
#define NK_ASPECT_FACTORIES(p_AspectFactory) ((p_AspectFactory)->m_aBlueprintFactories)
// The name the SDK gives a type in its reflection.
#define NK_TYPE_NAME(T) ZHMTypeName<T>

#elif defined(NAVKIT_GAME_KNT)

#include <Common.hpp>
#include <Functions.hpp>
#include <Globals.hpp>
#include <Hooks.hpp>
#include <IPluginInterface.hpp>
#include <Logging.hpp>

#include <Glacier/Reflection.hpp>
#include <Glacier/SGameUpdateEvent.hpp>
#include <Glacier/TArray.hpp>
#include <Glacier/ZAIAreaEntity.hpp>
#include <Glacier/ZBoundedEntity.hpp>
#include <Glacier/ZEntity.hpp>
#include <Glacier/ZGameLoopManager.hpp>
#include <Glacier/ZMath.hpp>
#include <Glacier/ZModule.hpp>
#include <Glacier/ZObject.hpp>
#include <Glacier/ZPhysics.hpp>
#include <Glacier/ZPlayer.hpp>
#include <Glacier/ZRender.hpp>
#include <Glacier/ZResource.hpp>
#include <Glacier/ZRoom.hpp>
#include <Glacier/ZScene.hpp>
#include <Glacier/ZSpatialEntity.hpp>

using NavKitPluginBase = zknt::IPluginInterface;

#define NK_GLOBALS() (SDK()->Globals())
#define NK_FUNCTIONS() (SDK()->Functions())
#define NK_HOOKS() (SDK()->Hooks())

#define NK_ROOM_MANAGER() (SDK()->Globals()->RoomManagerMain)
#define NK_RESOURCE_INDEX(p_ResourcePtr) ((p_ResourcePtr).m_ResourceIndex)
#define NK_MATI_TEXTURE_NAME(p_Mati, p_TextureInfo) ((p_Mati)->GetPropertyName((p_TextureInfo).nNameOffset))
#define NK_ASPECT_FACTORIES(p_AspectFactory) ((p_AspectFactory)->m_blueprintResources)
#define NK_TYPE_NAME(T) ZHMTypeName<T>

// First Light's SDK does not define the crowd enums; they are the same as HITMAN 3's.
enum class TeleportActionType {
    STAY = 0,
    TELEPORT = 1,
    LEAVE_CROWD = 2,
};

enum class ECrowdFlowCandidates {
    NONE = 0,
    EVERYONE = 1,
    SPAWNED_ON_FLOW = 2,
};

#endif

#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <Glacier/SGameUpdateEvent.h>
#include <Glacier/ZEntity.h>
#include <Glacier/ZResource.h>
#include <Glacier/ZScene.h>

#include <IModInterface.h>

#include "NavKitGame.h"
#include "NavKitServer.h"

#include "Absolution/AbsolutionScene.h"

// The mod for Hitman: Absolution. Its engine and SDK differ too much from HITMAN 3's to share their scene export, so it
// has its own, which sends the scene's geometry in the same format.
class NavKitSDKMod : public IModInterface, public INavKitGame {
public:
    NavKitSDKMod();
    ~NavKitSDKMod() override;

    void Initialize() override;
    void OnEngineInitialized() override;

    // INavKitGame
    void QueueTask(std::function<void()> p_Task) override;
    void RebuildEntityTree() override;
    void SendNavKitScene(bool p_OnlyCollidableMeshes, const SendFn& p_Send) override;
    std::string GetHitmanEntityJson() override;

    // The name of an entity of a template blueprint, as it was loaded, or an empty string when the blueprint was loaded
    // before the mod was.
    std::string GetBlueprintEntityName(uint64_t p_BlueprintId, int32_t p_Index) const;

private:
    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);

    DECLARE_THISCALL_MOD_DETOUR(
        NavKitSDKMod, void, ZEntitySceneContext_CreateScene, ZEntitySceneContext* th, const ZString& p_StreamingState
    );
    DECLARE_THISCALL_MOD_DETOUR(
        NavKitSDKMod, void, ZEntitySceneContext_ClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene
    );
    DECLARE_THISCALL_MOD_DETOUR(
        NavKitSDKMod, ZTemplateEntityBlueprintFactory*, ZTemplateEntityBlueprintFactory_ZTemplateEntityBlueprintFactory,
        ZTemplateEntityBlueprintFactory* th, STemplateEntityBlueprint* p_Blueprint, ZResourcePending& p_ResourcePending
    );

private:
    std::mutex m_TaskQueueMutex;
    std::vector<std::function<void()>> m_TaskQueue;

    // Blueprints are loaded on the resource threads.
    mutable std::mutex m_BlueprintNamesMutex;
    std::unordered_map<uint64_t, AbsolutionScene::BlueprintNames> m_BlueprintNames;

    // Only used on the update thread.
    AbsolutionScene m_Scene;

    // Declared last, so it shuts down before the scene and the task queue that its requests use.
    NavKitServer m_Server;
};

DECLARE_HMASDK_MOD(NavKitSDKMod)

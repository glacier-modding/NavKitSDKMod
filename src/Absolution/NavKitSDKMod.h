#pragma once

#include <atomic>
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
    std::string GetMissionPartsJson() override;
    void StartMissionPart(int32_t p_Part) override;
    void OnRequestQueued() override;
    void OnClientsGone() override;

    // The name of an entity of a template blueprint, as it was loaded, or an empty string when the blueprint was loaded
    // before the mod was.
    std::string GetBlueprintEntityName(uint64_t p_BlueprintId, int32_t p_Index) const;
    // The index of the entity that an entity of a template blueprint is a child of, or -1 when that is not known.
    int32_t GetBlueprintEntityParent(uint64_t p_BlueprintId, int32_t p_Index) const;

private:
    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);

    // Tells a window that isn't in front so, once it doesn't have to be kept active.
    void LetPause() const;

    // Starts a story mission from the checkpoint of this index, as the menu does. Needs m_SwitchToScene.
    void SwitchToScene(const std::string& p_Scene, int32_t p_CheckPoint);

    // Once the first scene, the main menu, has run for a moment, starts the auto_load_scene setting's mission from its
    // start, as the menu does when a story mission is picked.
    void UpdateAutoLoadScene();

    // A scene was created. ZEntitySceneContext::CreateScene says so, unless a mod before this one in mods.ini stops its
    // detours (the Camera mod does), so each frame also checks whether the loaded scene changed.
    void OnSceneCreated(const std::string& p_SceneResource);
    void DetectSceneChange();

    // Records where 47 starts the loaded mission: the first place he stays at for a moment once he is in the scene.
    void UpdateHitmanStart();
    void ResetHitmanStart();
    // 47's position and rotation, or false when he is not in the scene.
    static bool GetHitmanTransform(SVector3& p_Position, SVector4& p_Rotation);

    DECLARE_STDCALL_MOD_DETOUR(
        NavKitSDKMod, LRESULT, ZApplicationEngineWin32_MainWindowProc, ZApplicationEngineWin32* th, HWND p_Window,
        UINT p_Message, WPARAM p_WParam, LPARAM p_LParam
    );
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
    // The loaded root entity of the scene OnSceneCreated was last called for.
    void* m_CreatedScene = nullptr;
    bool m_SceneCreatePending = false;

    // The [general] auto_load_scene setting in mods/NavKitSDKMod.ini: the scene of a story mission to start once the
    // main menu is up, or empty.
    std::string m_AutoLoadScene;
    // Frames left to wait before starting it, counted from the first scene's creation; negative when not waiting.
    int m_AutoLoadSceneFrames = -1;
    bool m_AutoLoadSceneDone = false;
    // ZLevelManager::SwitchToScene, found in the game's code, or null.
    void* m_SwitchToScene = nullptr;

    // The part of the mission that StartMissionPart started, and whether its scene has still to be created.
    int32_t m_MissionPart = 0;
    bool m_MissionPartPending = false;

    // The game stops its updates while its window isn't in front, so it wouldn't answer a request or start
    // auto_load_scene. So its window isn't told that it left the front while a client is connected, and until that
    // mission has started.
    bool KeepsActive() const { return m_HasClients || m_AutoStarting; }
    std::atomic_bool m_HasClients = false;
    std::atomic_bool m_AutoStarting = false;
    // Whether the game has started up and drawn a frame.
    std::atomic_bool m_HasUpdated = false;

    // Where 47 started the loaded mission, as the entity JSON of a seed point, or empty until he has stood still there.
    std::string m_HitmanStart;
    SVector3 m_HitmanLastPosition;
    // How many frames in a row 47 has been at m_HitmanLastPosition.
    int m_HitmanStillFrames = 0;

    // Declared last, so it shuts down before the scene and the task queue that its requests use.
    NavKitServer m_Server;
};

DECLARE_HMASDK_MOD(NavKitSDKMod)

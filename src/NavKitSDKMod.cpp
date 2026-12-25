#include "NavKitSDKMod.h"

#include <cstring>
#include <format>
#include <sstream>

#include "SceneJson.h"

NavKitSDKMod::NavKitSDKMod() : m_Server(*this) {
#if defined(NAVKIT_GAME_HM3)
    // Keep the template entity blueprints that ZTemplateEntityBlueprintFactory frees once it has built its entities.
    // They hold the entity names, which name the rooms and room folders in the scene NavKit gets. The Editor mod
    // makes the same patch, so if it has already been made, the patterns are not found and there is nothing to do.
    uint8_t s_Nop[0x45] = {};
    memset(s_Nop, 0x90, sizeof(s_Nop));

    if (!SDK()->PatchCode(
        "\x48\x85\xDB\x74\x00\xE8\x00\x00\x00\x00\x48\x8B\x08\x48\x85\xC9\x75\x00\xE8\x00\x00\x00\x00\x48\x8B\x48\x10\x48\x8B\x01\xEB\x00\x48\x8B\x01\x48\x8B\xD3\xFF\x50\x48\x48\x8B\xC8\x48\x85\xC0\x74\x00\x48\x8B\x00\x48\x8B\xD3\xFF\x50\x48\x48\xC7\x86\xA0\x01\x00\x00",
        "xxxx?x????xxxxxxx?x????xxxxxxxx?xxxxxxxxxxxxxxxx?xxxxxxxxxxxxxxxx",
        s_Nop,
        sizeof(s_Nop),
        0
    )) {
        Logger::Debug(
            "[NavKitSDKMod] Could not patch ZTemplateEntityBlueprintFactory data freeing. The Editor mod may have "
            "patched it already."
        );
    }

    if (!SDK()->PatchCode(
        "\x48\x85\xFF\x74\x00\xE8\x00\x00\x00\x00\x48\x8B\x08\x48\x85\xC9\x75\x00\xE8\x00\x00\x00\x00\x48\x8B\x48\x10\x48\x8B\x01\xEB\x00\x48\x8B\x01\x48\x8B\xD7\xFF\x50\x48\x48\x8B\xC8\x48\x85\xC0\x74\x00\x48\x8B\x00\x48\x8B\xD7\xFF\x50\x48\x48\xC7\x83\xA0\x01\x00\x00",
        "xxxx?x????xxxxxxx?x????xxxxxxxx?xxxxxxxxxxxxxxxx?xxxxxxxxxxxxxxxx",
        s_Nop,
        sizeof(s_Nop),
        0
    )) {
        Logger::Debug(
            "[NavKitSDKMod] Could not patch ZTemplateEntityBlueprintFactory brick data freeing. The Editor mod may "
            "have patched it already."
        );
    }
#endif
}

NavKitSDKMod::~NavKitSDKMod() {
    const ZMemberDelegate<NavKitSDKMod, void(const SGameUpdateEvent&)> s_Delegate(this, &NavKitSDKMod::OnFrameUpdate);
    NK_GLOBALS()->GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdateAlways);
}

void NavKitSDKMod::Init() {
    Logger::Info("[NavKitSDKMod] Loading NavKitSDKMod {} for {}.", NAVKITSDKMOD_VERSION, c_NavKitGameName);

#if defined(NAVKIT_GAME_HM3)
    NK_HOOKS()->ZEntitySceneContext_LoadScene->AddDetour(this, &NavKitSDKMod::OnLoadScene);
#else
    NK_HOOKS()->ZEntitySceneContext_CreateScene->AddDetour(this, &NavKitSDKMod::OnCreateScene);
#endif
    NK_HOOKS()->ZEntitySceneContext_ClearScene->AddDetour(this, &NavKitSDKMod::OnClearScene);
}

void NavKitSDKMod::OnEngineInitialized() {
    const ZMemberDelegate<NavKitSDKMod, void(const SGameUpdateEvent&)> s_Delegate(this, &NavKitSDKMod::OnFrameUpdate);
    NK_GLOBALS()->GameLoopManager->RegisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdateAlways);
}

void NavKitSDKMod::OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent) {
    ProcessTasks();
#if defined(NAVKIT_GAME_HM3)
    m_CameraView.Update();
#endif
}

void NavKitSDKMod::QueueTask(std::function<void()> p_Task) {
    std::scoped_lock s_Lock(m_TaskQueueMutex);
    m_TaskQueue.push_back(std::move(p_Task));
}

void NavKitSDKMod::ProcessTasks() {
    std::vector<std::function<void()>> s_Tasks;

    {
        std::scoped_lock s_Lock(m_TaskQueueMutex);
        s_Tasks.swap(m_TaskQueue);
    }

    for (const auto& s_Task : s_Tasks) {
        s_Task();
    }
}

void NavKitSDKMod::SendNavKitScene(const bool p_OnlyCollidableMeshes, const SendFn& p_Send) {
    SceneJson::SendNavKitScene(p_OnlyCollidableMeshes, p_Send);
}

std::string NavKitSDKMod::GetHitmanEntityJson() {
#if defined(NAVKIT_GAME_HM3)
    const auto s_LocalHitman = SDK()->GetLocalPlayer();

    if (!s_LocalHitman || !s_LocalHitman.m_entityRef) {
        throw std::runtime_error("Failed to get local hitman entity.");
    }

    const ZEntityRef s_Entity = s_LocalHitman.m_entityRef;
#else
    const auto* s_LocalPlayerData = NK_GLOBALS()->LocalPlayerData;

    if (!s_LocalPlayerData || !s_LocalPlayerData->m_pCharacterImpl || !s_LocalPlayerData->m_pCharacterImpl->m_pCharacter) {
        throw std::runtime_error("Failed to get local player entity.");
    }

    // DynamicGameplaySpawner -> Player, as the Editor mod finds it.
    const ZEntityRef s_Entity =
        s_LocalPlayerData->m_pCharacterImpl->m_pCharacter.m_entityRef.GetLogicalParent().GetLogicalParent();

    if (!s_Entity) {
        throw std::runtime_error("Failed to get local player entity.");
    }
#endif

    std::ostringstream s_Stream;
    SceneJson::WriteEntityDetails(s_Stream, s_Entity);
    return s_Stream.str();
}

#if defined(NAVKIT_GAME_HM3)
void NavKitSDKMod::ShowCameraView(
    const std::array<float, 3>& p_Eye, const std::array<float, 3>& p_Target, const float p_FovDegrees,
    const std::string& p_ActorName
) {
    if (p_ActorName.empty() || !m_CameraView.ShowActor(p_ActorName, p_FovDegrees)) {
        m_CameraView.Show(
            { p_Eye[0], p_Eye[1], p_Eye[2], 1.f }, { p_Target[0], p_Target[1], p_Target[2], 1.f }, p_FovDegrees
        );
    }
}

void NavKitSDKMod::ResetCameraView() {
    m_CameraView.Reset();
}

DEFINE_PLUGIN_DETOUR(NavKitSDKMod, bool, OnLoadScene, ZEntitySceneContext* th, SSceneInitParameters& p_Parameters) {
    std::vector<std::string> s_Bricks;

    for (auto& s_Brick : p_Parameters.m_aAdditionalBrickResources) {
        s_Bricks.push_back(s_Brick.c_str());
    }

    m_Server.OnSceneLoading(p_Parameters.m_SceneResource.c_str(), s_Bricks);

    return { HookAction::Continue() };
}
#else
DEFINE_PLUGIN_DETOUR(NavKitSDKMod, void, OnCreateScene, ZEntitySceneContext* th) {
    // First Light names the scene's bricks by their runtime resource IDs only.
    std::vector<std::string> s_Bricks;

    if (th->m_SceneConfig) {
        for (const auto& s_Brick : th->m_SceneConfig->m_aMainBrickFactoryRIDs) {
            s_Bricks.push_back(std::format("{:016X}", s_Brick.GetID()));
        }
    }

    m_Server.OnSceneLoading(std::string(std::string_view(th->m_SceneResource)), s_Bricks);

    return { HookAction::Continue() };
}
#endif

DEFINE_PLUGIN_DETOUR(NavKitSDKMod, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene) {
    {
        std::scoped_lock s_Lock(m_EntityTreeMutex);
        m_EntityTree.reset();
        m_UnparentedEntitiesNode.reset();
        m_EntityTreeMap.clear();
        m_BlueprintFactoryMap.clear();
        m_TemplateFactoryMap.clear();
        m_SubEntitySlots.clear();
    }

#if defined(NAVKIT_GAME_HM3)
    m_CameraView.Forget();
#endif

    m_Server.OnSceneClearing(p_FullyUnloadScene);

    return { HookAction::Continue() };
}

#if defined(NAVKIT_GAME_HM3)
DEFINE_ZHM_PLUGIN(NavKitSDKMod);
#else
DEFINE_ZKNT_PLUGIN(NavKitSDKMod)
#endif

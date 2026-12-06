#include "Absolution/NavKitSDKMod.h"

#include <stdexcept>

#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZLevelManager.h>
#include <Glacier/ZRender.h>

#include <Globals.h>
#include <Hooks.h>
#include <Logging.h>

#include "GameInfo.h"

NavKitSDKMod::NavKitSDKMod() : m_Server(*this) {}

NavKitSDKMod::~NavKitSDKMod() {
    const ZMemberDelegate<NavKitSDKMod, void(const SGameUpdateEvent&)> s_Delegate(this, &NavKitSDKMod::OnFrameUpdate);
    Globals::GameLoopManager->UnregisterForFrameUpdate(s_Delegate);
}

void NavKitSDKMod::Initialize() {
    Logger::Info("[NavKitSDKMod] {} for {}.", NAVKITSDKMOD_VERSION, c_NavKitGameName);

    Hooks::ZEntitySceneContext_CreateScene->AddDetour(this, &NavKitSDKMod::ZEntitySceneContext_CreateScene);
    Hooks::ZEntitySceneContext_ClearScene->AddDetour(this, &NavKitSDKMod::ZEntitySceneContext_ClearScene);
    Hooks::ZTemplateEntityBlueprintFactory_ZTemplateEntityBlueprintFactory->AddDetour(
        this, &NavKitSDKMod::ZTemplateEntityBlueprintFactory_ZTemplateEntityBlueprintFactory
    );
}

void NavKitSDKMod::OnEngineInitialized() {
    const ZMemberDelegate<NavKitSDKMod, void(const SGameUpdateEvent&)> s_Delegate(this, &NavKitSDKMod::OnFrameUpdate);
    Globals::GameLoopManager->RegisterForFrameUpdate(s_Delegate, 1);
}

void NavKitSDKMod::OnFrameUpdate(const SGameUpdateEvent&) {
    std::vector<std::function<void()>> s_Tasks;

    {
        std::scoped_lock s_Lock(m_TaskQueueMutex);
        s_Tasks.swap(m_TaskQueue);
    }

    for (const auto& s_Task : s_Tasks) {
        s_Task();
    }
}

void NavKitSDKMod::QueueTask(std::function<void()> p_Task) {
    std::scoped_lock s_Lock(m_TaskQueueMutex);
    m_TaskQueue.push_back(std::move(p_Task));
}

void NavKitSDKMod::RebuildEntityTree() {
    m_Scene.Rebuild();

    if (m_Scene.IsBuilt()) {
        m_Server.OnEntityTreeRebuilt();
    }
}

void NavKitSDKMod::SendNavKitScene(const bool p_OnlyCollidableMeshes, const SendFn& p_Send) {
    // The scene may have changed since the tree was last built.
    p_Send("Rebuilding tree.");
    RebuildEntityTree();

    if (!m_Scene.IsBuilt()) {
        throw std::runtime_error("No scene is loaded.");
    }

    m_Scene.Send(p_OnlyCollidableMeshes, p_Send);
    p_Send("Done sending entities.");
}

std::string NavKitSDKMod::GetHitmanEntityJson() {
    ZHitman5* s_Hitman = Globals::LevelManager ? Globals::LevelManager->m_rHitman.m_pInterfaceRef : nullptr;
    const ZSpatialEntity* s_Spatial = s_Hitman ? s_Hitman->GetSpatialEntityPtr() : nullptr;

    if (!s_Spatial) {
        throw std::runtime_error("Failed to get local hitman entity.");
    }

    const auto s_Transform = s_Spatial->GetObjectToWorldMatrix().Decompose();
    const auto& s_Quat = s_Transform.m_Quaternion.m;

    return AbsolutionScene::WriteEntityJson(
        "", "Hitman", s_Transform.m_Position, SVector4(s_Quat.x, s_Quat.y, s_Quat.z, s_Quat.w), s_Transform.m_Scale
    );
}

std::string NavKitSDKMod::GetBlueprintEntityName(const uint64_t p_BlueprintId, const int32_t p_Index) const {
    std::scoped_lock s_Lock(m_BlueprintNamesMutex);
    const auto s_It = m_BlueprintNames.find(p_BlueprintId);

    if (s_It == m_BlueprintNames.end() || p_Index < 0 || static_cast<size_t>(p_Index) >= s_It->second.size()) {
        return {};
    }

    return s_It->second[p_Index].Name;
}

DEFINE_THISCALL_MOD_DETOUR(
    NavKitSDKMod, void, ZEntitySceneContext_CreateScene, ZEntitySceneContext* th, const ZString& p_StreamingState
) {
    const ZString& s_Scene = th->m_SceneInitParameters.m_SceneResource;
    m_Server.OnSceneLoading(std::string(s_Scene.ToCString(), s_Scene.Length()), {});

    return {HookAction::Continue()};
}

DEFINE_THISCALL_MOD_DETOUR(
    NavKitSDKMod, void, ZEntitySceneContext_ClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene
) {
    m_Scene.Clear();
    m_Server.OnSceneClearing(p_FullyUnloadScene);

    if (p_FullyUnloadScene) {
        // The blueprints of the scene's resource libraries are unloaded with it, and their IDs used again by the next.
        std::scoped_lock s_Lock(m_BlueprintNamesMutex);

        for (auto s_It = m_BlueprintNames.begin(); s_It != m_BlueprintNames.end();) {
            if (ZRuntimeResourceID(s_It->first).IsLibraryResource()) {
                s_It = m_BlueprintNames.erase(s_It);
            }
            else {
                ++s_It;
            }
        }
    }

    return {HookAction::Continue()};
}

// The factory does not keep the names of its entities, so they are copied from the blueprint it is made from.
DEFINE_THISCALL_MOD_DETOUR(
    NavKitSDKMod, ZTemplateEntityBlueprintFactory*, ZTemplateEntityBlueprintFactory_ZTemplateEntityBlueprintFactory,
    ZTemplateEntityBlueprintFactory* th, STemplateEntityBlueprint* p_Blueprint, ZResourcePending& p_ResourcePending
) {
    if (p_Blueprint && p_ResourcePending.m_pResource.m_pResourceStub) {
        const uint64_t s_BlueprintId = p_ResourcePending.m_pResource.m_pResourceStub->m_ridResource.GetID();
        AbsolutionScene::BlueprintNames s_Names;
        s_Names.reserve(p_Blueprint->entityTemplates.Size());

        for (size_t i = 0; i < p_Blueprint->entityTemplates.Size(); ++i) {
            const auto& s_SubEntity = p_Blueprint->entityTemplates[i];
            s_Names.push_back({
                std::string(s_SubEntity.entityName.ToCString(), s_SubEntity.entityName.Length()), s_SubEntity.parentIndex
            });
        }

        std::scoped_lock s_Lock(m_BlueprintNamesMutex);
        m_BlueprintNames.insert_or_assign(s_BlueprintId, std::move(s_Names));
    }

    return {HookAction::Continue()};
}

DEFINE_HMASDK_MOD(NavKitSDKMod);

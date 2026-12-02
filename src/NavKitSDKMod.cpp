#include "NavKitSDKMod.h"

#include <cstring>

#include <Logging.h>
#include <Globals.h>
#include <Hooks.h>

#include <Glacier/SGameUpdateEvent.h>
#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZScene.h>

NavKitSDKMod::NavKitSDKMod() {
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
}

NavKitSDKMod::~NavKitSDKMod() {
    const ZMemberDelegate<NavKitSDKMod, void(const SGameUpdateEvent&)> s_Delegate(this, &NavKitSDKMod::OnFrameUpdate);
    Globals::GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdateAlways);
}

void NavKitSDKMod::Init() {
    Logger::Info("[NavKitSDKMod] Loading NavKitSDKMod {}.", NAVKITSDKMOD_VERSION);

    Hooks::ZEntitySceneContext_LoadScene->AddDetour(this, &NavKitSDKMod::OnLoadScene);
    Hooks::ZEntitySceneContext_ClearScene->AddDetour(this, &NavKitSDKMod::OnClearScene);
}

void NavKitSDKMod::OnEngineInitialized() {
    const ZMemberDelegate<NavKitSDKMod, void(const SGameUpdateEvent&)> s_Delegate(this, &NavKitSDKMod::OnFrameUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdateAlways);
}

void NavKitSDKMod::OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent) {
    ProcessTasks();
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

DEFINE_PLUGIN_DETOUR(NavKitSDKMod, bool, OnLoadScene, ZEntitySceneContext* th, SSceneInitParameters& p_Parameters) {
    std::vector<std::string> s_Bricks;

    for (auto& s_Brick : p_Parameters.m_aAdditionalBrickResources) {
        s_Bricks.push_back(s_Brick.c_str());
    }

    m_Server.OnSceneLoading(p_Parameters.m_SceneResource.c_str(), s_Bricks);

    return { HookAction::Continue() };
}

DEFINE_PLUGIN_DETOUR(NavKitSDKMod, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene) {
    {
        std::scoped_lock s_Lock(m_EntityTreeMutex);
        m_EntityTree.reset();
        m_UnparentedEntitiesNode.reset();
        m_EntityTreeMap.clear();
    }

    m_Server.OnSceneClearing(p_FullyUnloadScene);

    return { HookAction::Continue() };
}

DEFINE_ZHM_PLUGIN(NavKitSDKMod);

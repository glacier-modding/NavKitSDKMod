#include "Absolution/NavKitSDKMod.h"

#include <cstring>
#include <stdexcept>
#include <vector>

#include <Windows.h>

#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZLevelManager.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZRender.h>

#include <Globals.h>
#include <Hooks.h>
#include <IModSDK.h>
#include <Logging.h>

#include "GameInfo.h"
#include "JsonHelpers.h"

namespace {
    // The start of ZLevelManager::SwitchToScene(ECheckpointGameMode, const ZString& sceneResource,
    // int nCheckpointIndex, const STokenID& sCheckpoint, STokenID BonusWeapon, STokenID BonusOutfit, bool bRestoring,
    // bool bUseSaveGame) in HMA.exe, with the relative call it makes masked. The SDK does not expose it. It sets the
    // level manager's scene transition data and the game's pending scene transition, which the engine then loads.
    constexpr uint8_t c_SwitchToScenePattern[] = {
        0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x56, 0x8B, 0xF1, 0x57, 0x8D, 0x7E, 0x04, 0x50, 0x8B, 0xCF,
        0xC6, 0x46, 0x34, 0x01, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x83, 0xBE, 0x84, 0x00, 0x00, 0x00, 0x19
    };
    constexpr char c_SwitchToSceneMask[] = "xxxxxxxxxxxxxxxxxxxxx????xxxxxxx";

    using SwitchToSceneFn = void(__thiscall*)(
        ZLevelManager* th, ECheckpointGameMode p_GameMode, const ZString& p_SceneResource, int32_t p_CheckpointIndex,
        const STokenID& p_Checkpoint, STokenID p_BonusWeapon, STokenID p_BonusOutfit, bool p_Restoring,
        bool p_UseSaveGame
    );

    // Each address in the executable's code where the pattern matches.
    std::vector<uint8_t*> FindInGameCode(const uint8_t* p_Pattern, const char* p_Mask) {
        std::vector<uint8_t*> s_Matches;
        auto* s_Base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
        const auto* s_Dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(s_Base);
        const auto* s_Nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(s_Base + s_Dos->e_lfanew);
        const IMAGE_SECTION_HEADER* s_Section = IMAGE_FIRST_SECTION(s_Nt);
        const size_t s_PatternSize = std::strlen(p_Mask);

        for (WORD i = 0; i < s_Nt->FileHeader.NumberOfSections; ++i, ++s_Section) {
            if (!(s_Section->Characteristics & IMAGE_SCN_MEM_EXECUTE) || s_Section->Misc.VirtualSize < s_PatternSize) {
                continue;
            }

            uint8_t* s_Start = s_Base + s_Section->VirtualAddress;
            const size_t s_Last = s_Section->Misc.VirtualSize - s_PatternSize;

            for (size_t s_Offset = 0; s_Offset <= s_Last; ++s_Offset) {
                bool s_Found = true;

                for (size_t j = 0; j < s_PatternSize; ++j) {
                    if (p_Mask[j] == 'x' && s_Start[s_Offset + j] != p_Pattern[j]) {
                        s_Found = false;
                        break;
                    }
                }

                if (s_Found) {
                    s_Matches.push_back(s_Start + s_Offset);
                }
            }
        }

        return s_Matches;
    }

    HWND FindGameWindow() {
        HWND s_Window = nullptr;
        EnumWindows(
            [](const HWND p_Window, const LPARAM p_Found) -> BOOL {
                DWORD s_ProcessId = 0;
                GetWindowThreadProcessId(p_Window, &s_ProcessId);

                if (s_ProcessId != GetCurrentProcessId() || !IsWindowVisible(p_Window)) {
                    return TRUE;
                }

                *reinterpret_cast<HWND*>(p_Found) = p_Window;
                return FALSE;
            },
            reinterpret_cast<LPARAM>(&s_Window)
        );
        return s_Window;
    }

    // How long the main menu runs before the mission is started: its loading has to finish first.
    constexpr int c_AutoLoadSceneDelayFrames = 120;

    // How long 47 has to stay in one place, within c_HitmanStillDistance, for it to count as where he starts.
    constexpr int c_HitmanStartStillFrames = 60;
    constexpr float c_HitmanStillDistance = 0.01f;

    // The name NavKit shows for the seed point at 47's start.
    constexpr const char* c_HitmanStartSeedPointName = "Hitman start";
}

NavKitSDKMod::NavKitSDKMod() : m_Server(*this) {}

NavKitSDKMod::~NavKitSDKMod() {
    const ZMemberDelegate<NavKitSDKMod, void(const SGameUpdateEvent&)> s_Delegate(this, &NavKitSDKMod::OnFrameUpdate);
    Globals::GameLoopManager->UnregisterForFrameUpdate(s_Delegate);
}

void NavKitSDKMod::Initialize() {
    Logger::Info("[NavKitSDKMod] {} for {}.", NAVKITSDKMOD_VERSION, c_NavKitGameName);

    ZString s_AutoLoadScene;
    SDK().GetModSetting(this, "general", "auto_load_scene", "", s_AutoLoadScene);
    m_AutoLoadScene = std::string(s_AutoLoadScene.ToCString(), s_AutoLoadScene.Length());

    if (const std::vector<uint8_t*> s_Matches = FindInGameCode(c_SwitchToScenePattern, c_SwitchToSceneMask);
        s_Matches.size() == 1) {
        m_SwitchToScene = s_Matches[0];

        if (!m_AutoLoadScene.empty()) {
            m_AutoStarting = true;
            Logger::Info("[NavKitSDKMod] Will start {} once the main menu is up.", m_AutoLoadScene);
        }
    }
    else {
        Logger::Error(
            "[NavKitSDKMod] Cannot start missions: found ZLevelManager::SwitchToScene {} times in the game.",
            s_Matches.size()
        );
    }

    Hooks::ZApplicationEngineWin32_MainWindowProc->AddDetour(
        this, &NavKitSDKMod::ZApplicationEngineWin32_MainWindowProc
    );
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
    m_HasUpdated = true;
    DetectSceneChange();
    UpdateAutoLoadScene();
    UpdateHitmanStart();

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

    // Absolution has no PF seed points, so the build is seeded from where 47 started, or failing that where he is.
    std::vector<std::string> s_SeedPoints;
    SVector3 s_Position;
    SVector4 s_Rotation;

    if (!m_HitmanStart.empty()) {
        s_SeedPoints.push_back(m_HitmanStart);
    }
    else if (GetHitmanTransform(s_Position, s_Rotation)) {
        s_SeedPoints.push_back(
            AbsolutionScene::WriteEntityJson("", c_HitmanStartSeedPointName, s_Position, s_Rotation, SVector3(1, 1, 1))
        );
    }

    if (s_SeedPoints.empty()) {
        Logger::Warn("[NavKitSDKMod] 47 is not in the scene, so it is sent without a seed point.");
    }

    m_Scene.Send(p_OnlyCollidableMeshes, s_SeedPoints, p_Send);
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

bool NavKitSDKMod::GetHitmanTransform(SVector3& p_Position, SVector4& p_Rotation) {
    ZHitman5* s_Hitman = Globals::LevelManager ? Globals::LevelManager->m_rHitman.m_pInterfaceRef : nullptr;
    const ZSpatialEntity* s_Spatial = s_Hitman ? s_Hitman->GetSpatialEntityPtr() : nullptr;

    if (!s_Spatial) {
        return false;
    }

    const auto s_Transform = s_Spatial->GetObjectToWorldMatrix().Decompose();
    const auto& s_Quat = s_Transform.m_Quaternion.m;
    p_Position = s_Transform.m_Position;
    p_Rotation = SVector4(s_Quat.x, s_Quat.y, s_Quat.z, s_Quat.w);
    return true;
}

void NavKitSDKMod::UpdateHitmanStart() {
    SVector3 s_Position;
    SVector4 s_Rotation;

    if (!m_HitmanStart.empty() || !GetHitmanTransform(s_Position, s_Rotation)) {
        return;
    }

    // Before the scene places him, 47 can be at the origin.
    if (s_Position.x == 0 && s_Position.y == 0 && s_Position.z == 0) {
        m_HitmanStillFrames = 0;
        return;
    }

    const float s_DeltaX = s_Position.x - m_HitmanLastPosition.x;
    const float s_DeltaY = s_Position.y - m_HitmanLastPosition.y;
    const float s_DeltaZ = s_Position.z - m_HitmanLastPosition.z;

    if (m_HitmanStillFrames == 0 || s_DeltaX * s_DeltaX + s_DeltaY * s_DeltaY + s_DeltaZ * s_DeltaZ >
        c_HitmanStillDistance * c_HitmanStillDistance) {
        m_HitmanLastPosition = s_Position;
        m_HitmanStillFrames = 1;
        return;
    }

    if (++m_HitmanStillFrames < c_HitmanStartStillFrames) {
        return;
    }

    m_HitmanStart = AbsolutionScene::WriteEntityJson(
        "", c_HitmanStartSeedPointName, m_HitmanLastPosition, s_Rotation, SVector3(1, 1, 1)
    );
    Logger::Info(
        "[NavKitSDKMod] 47 starts at ({}, {}, {}).", m_HitmanLastPosition.x, m_HitmanLastPosition.y,
        m_HitmanLastPosition.z
    );

    if (m_AutoLoadSceneDone && m_AutoStarting.exchange(false)) {
        LetPause();
    }
}

void NavKitSDKMod::ResetHitmanStart() {
    m_HitmanStart.clear();
    m_HitmanStillFrames = 0;
}

std::string NavKitSDKMod::GetBlueprintEntityName(const uint64_t p_BlueprintId, const int32_t p_Index) const {
    std::scoped_lock s_Lock(m_BlueprintNamesMutex);
    const auto s_It = m_BlueprintNames.find(p_BlueprintId);

    if (s_It == m_BlueprintNames.end() || p_Index < 0 || static_cast<size_t>(p_Index) >= s_It->second.size()) {
        return {};
    }

    return s_It->second[p_Index].Name;
}

int32_t NavKitSDKMod::GetBlueprintEntityParent(const uint64_t p_BlueprintId, const int32_t p_Index) const {
    std::scoped_lock s_Lock(m_BlueprintNamesMutex);
    const auto s_It = m_BlueprintNames.find(p_BlueprintId);

    if (s_It == m_BlueprintNames.end() || p_Index < 0 || static_cast<size_t>(p_Index) >= s_It->second.size()) {
        return -1;
    }

    return s_It->second[p_Index].ParentIndex;
}

DEFINE_THISCALL_MOD_DETOUR(
    NavKitSDKMod, void, ZEntitySceneContext_CreateScene, ZEntitySceneContext* th, const ZString& p_StreamingState
) {
    const ZString& s_Scene = th->m_SceneInitParameters.m_SceneResource;
    OnSceneCreated(std::string(s_Scene.ToCString(), s_Scene.Length()));
    // The scene's root entity is only set once the original has run; DetectSceneChange takes it from there.
    m_SceneCreatePending = true;

    return {HookAction::Continue()};
}

void NavKitSDKMod::OnSceneCreated(const std::string& p_SceneResource) {
    Logger::Info("[NavKitSDKMod] Scene {} created.", p_SceneResource);

    m_MissionPartPending = false;

    if (m_SwitchToScene && !m_AutoLoadScene.empty() && !m_AutoLoadSceneDone && m_AutoLoadSceneFrames < 0) {
        m_AutoLoadSceneFrames = c_AutoLoadSceneDelayFrames;
    }

    ResetHitmanStart();
    m_Server.OnSceneLoading(p_SceneResource, {});
}

void NavKitSDKMod::DetectSceneChange() {
    ZEntitySceneContext* s_SceneContext = Globals::Hitman5Module ? Globals::Hitman5Module->m_pSceneContext : nullptr;

    if (!s_SceneContext || !s_SceneContext->m_pLoadedScene.m_pEntityTypePtrPtr) {
        return;
    }

    void* s_LoadedScene = s_SceneContext->m_pLoadedScene.m_pEntityTypePtrPtr;

    if (s_LoadedScene == m_CreatedScene) {
        return;
    }

    m_CreatedScene = s_LoadedScene;

    if (m_SceneCreatePending) {
        // CreateScene already reported this scene.
        m_SceneCreatePending = false;
        return;
    }

    const ZString& s_Scene = s_SceneContext->m_SceneInitParameters.m_SceneResource;
    OnSceneCreated(std::string(s_Scene.ToCString(), s_Scene.Length()));
}

void NavKitSDKMod::UpdateAutoLoadScene() {
    if (m_AutoLoadSceneDone || m_AutoLoadSceneFrames < 0 || !Globals::LevelManager) {
        return;
    }

    if (m_AutoLoadSceneFrames > 0) {
        --m_AutoLoadSceneFrames;
        return;
    }

    m_AutoLoadSceneDone = true;
    Logger::Info("[NavKitSDKMod] Starting {}.", m_AutoLoadScene);

    SwitchToScene(m_AutoLoadScene, 0);
}

void NavKitSDKMod::SwitchToScene(const std::string& p_Scene, const int32_t p_CheckPoint) {
    m_MissionPart = p_CheckPoint;
    m_MissionPartPending = true;
    ResetHitmanStart();

    // As ZMenuManager::LoadScene does for a story mission picked from the menu.
    const ZString s_Scene(p_Scene);
    reinterpret_cast<SwitchToSceneFn>(m_SwitchToScene)(
        Globals::LevelManager, eCGM_STORYMODE, s_Scene, p_CheckPoint, STokenID(), STokenID(), STokenID(), false, true
    );
}

std::string NavKitSDKMod::GetMissionPartsJson() {
    ZEntitySceneContext* s_SceneContext = Globals::Hitman5Module ? Globals::Hitman5Module->m_pSceneContext : nullptr;

    if (!s_SceneContext) {
        throw std::runtime_error("No scene is loaded.");
    }

    // 47 stands still at his start only once the game has loaded the part of the mission.
    const bool s_Started = !m_MissionPartPending && !m_HitmanStart.empty();
    const ZString& s_Scene = s_SceneContext->m_SceneInitParameters.m_SceneResource;
    std::string s_Parts = "[]";

    if (s_Started) {
        if (!m_Scene.IsBuilt()) {
            m_Scene.Rebuild();
        }

        s_Parts = m_Scene.WriteMissionParts();
    }

    return std::format(
        R"("scene":{},"currentPart":{},"started":{},"parts":{})",
        write_json(std::string(s_Scene.ToCString(), s_Scene.Length())), write_json(m_MissionPart), write_json(s_Started),
        s_Parts
    );
}

void NavKitSDKMod::StartMissionPart(const int32_t p_Part) {
    ZEntitySceneContext* s_SceneContext = Globals::Hitman5Module ? Globals::Hitman5Module->m_pSceneContext : nullptr;

    if (!m_SwitchToScene || !Globals::LevelManager) {
        throw std::runtime_error("This version of the game's missions can't be started from here.");
    }

    // Starting it over while it loads crashes the game.
    if (!s_SceneContext || m_MissionPartPending || m_HitmanStart.empty()) {
        throw std::runtime_error("No mission has started yet.");
    }

    const ZString& s_Scene = s_SceneContext->m_SceneInitParameters.m_SceneResource;
    const std::string s_SceneName(s_Scene.ToCString(), s_Scene.Length());
    Logger::Info("[NavKitSDKMod] Starting part {} of {}.", p_Part, s_SceneName);
    SwitchToScene(s_SceneName, p_Part);
}

void NavKitSDKMod::OnRequestQueued() {
    m_HasClients = true;

    // The game may have stopped before the client came, which the window being in front doesn't rule out. This doesn't
    // bring it there. A game that is still starting up is left alone.
    if (const HWND s_Window = m_HasUpdated ? FindGameWindow() : nullptr) {
        PostMessageW(s_Window, WM_ACTIVATE, WA_ACTIVE, 0);
    }
}

void NavKitSDKMod::OnClientsGone() {
    m_HasClients = false;
    LetPause();
}

void NavKitSDKMod::LetPause() const {
    if (const HWND s_Window = FindGameWindow(); !KeepsActive() && s_Window && GetForegroundWindow() != s_Window) {
        PostMessageW(s_Window, WM_ACTIVATE, WA_INACTIVE, 0);
    }
}

DEFINE_STDCALL_MOD_DETOUR(
    NavKitSDKMod, LRESULT, ZApplicationEngineWin32_MainWindowProc, ZApplicationEngineWin32* th, HWND p_Window,
    UINT p_Message, WPARAM p_WParam, LPARAM p_LParam
) {
    if (KeepsActive() && p_Message == WM_ACTIVATE && LOWORD(p_WParam) == WA_INACTIVE) {
        return {HookAction::Return(), 0};
    }

    return {HookAction::Continue()};
}

DEFINE_THISCALL_MOD_DETOUR(
    NavKitSDKMod, void, ZEntitySceneContext_ClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene
) {
    m_Scene.Clear();
    ResetHitmanStart();
    // The next scene's root entity may be at the same address.
    m_CreatedScene = nullptr;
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

#include "navkitSdkMod.h"

#include <Logging.h>
#include <IconsMaterialDesign.h>
#include <Globals.h>

#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZScene.h>

void navkitSdkMod::OnEngineInitialized() {
    Logger::Info("navkitSdkMod has been initialized!");

    // Register a function to be called on every game frame while the game is in play mode.
    const ZMemberDelegate<navkitSdkMod, void(const SGameUpdateEvent&)> s_Delegate(this, &navkitSdkMod::OnFrameUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);

    // Install a hook to print the name of the scene every time the game loads a new one.
    Hooks::ZEntitySceneContext_LoadScene->AddDetour(this, &navkitSdkMod::OnLoadScene);
}

navkitSdkMod::~navkitSdkMod() {
    // Unregister our frame update function when the mod unloads.
    const ZMemberDelegate<navkitSdkMod, void(const SGameUpdateEvent&)> s_Delegate(this, &navkitSdkMod::OnFrameUpdate);
    Globals::GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdatePlayMode);
}

void navkitSdkMod::OnDrawMenu() {
    // Toggle our message when the user presses our button.
    if (ImGui::Button(ICON_MD_LOCAL_FIRE_DEPARTMENT " navkitSdkMod")) {
        m_ShowMessage = !m_ShowMessage;
    }
}

void navkitSdkMod::OnDrawUI(bool p_HasFocus) {
    if (m_ShowMessage) {
        // Show a window for our mod.
        if (ImGui::Begin("navkitSdkMod", &m_ShowMessage)) {
            // Only show these when the window is expanded.
            ImGui::Text("Hello from navkitSdkMod!");
        }
        ImGui::End();
    }
}

void navkitSdkMod::OnFrameUpdate(const SGameUpdateEvent &p_UpdateEvent) {
    // This function is called every frame while the game is in play mode.
}

DEFINE_PLUGIN_DETOUR(navkitSdkMod, bool, OnLoadScene, ZEntitySceneContext* th, SSceneInitParameters& p_Parameters) {
    Logger::Debug("Loading scene: {}", p_Parameters.m_SceneResource);
    return { HookAction::Continue() };
}

DECLARE_ZHM_PLUGIN(navkitSdkMod);

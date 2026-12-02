#pragma once

#include <IPluginInterface.h>

#include <Glacier/ZScene.h>

class navkitSdkMod : public IPluginInterface {
public:
    void OnEngineInitialized() override;
    ~navkitSdkMod() override;
    void OnDrawMenu() override;
    void OnDrawUI(bool p_HasFocus) override;

private:
    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    DECLARE_PLUGIN_DETOUR(navkitSdkMod, bool, OnLoadScene, ZEntitySceneContext* th, SSceneInitParameters& p_Parameters);

private:
    bool m_ShowMessage = false;
};

DEFINE_ZHM_PLUGIN(navkitSdkMod)

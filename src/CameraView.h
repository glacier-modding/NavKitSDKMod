#pragma once

#include "Game.h"

#include <optional>
#include <string>

// Looks at the scene of HITMAN 3 from anywhere, for the screenshots that NavKit takes of a mod's scene. It uses the
// engine's own free camera, as the SDK's FreeCam does, so the player stays where they are.
class CameraView {
public:
    // Shows the view from the eye to the target, both in the scene's coordinates.
    void Show(const float4& p_Eye, const float4& p_Target, float p_FovDegrees);

    // Shows the actor of this name, from the chest up to the front of them where nothing is in between, and stays with
    // them as they move. Returns false when the game has no such actor awake.
    bool ShowActor(const std::string& p_ActorName, float p_FovDegrees);

    // Back to the game's own camera.
    void Reset();

    // The scene is going, and its cameras and actors with it.
    void Forget();

    // Keeps up with the actor. Runs on the game's update thread, as all of these do.
    void Update();

private:
    struct FollowedActor {
        std::string Name;
        float4 EyeOffset; // from the actor's feet
        float4 TargetOffset;
    };

    void Place(const float4& p_Eye, const float4& p_Target);

    bool m_Active = false;
    ZEntityRef m_GameCamera;
    std::optional<FollowedActor> m_Actor;
};

#include "CameraView.h"

#include <cmath>
#include <numbers>
#include <stdexcept>

#include <Glacier/ZApplicationEngineWin32.h>
#include <Glacier/ZEngineAppCommon.h>
#include <Glacier/ZFreeCamera.h>

namespace {
    float4 Vector(const float p_X, const float p_Y, const float p_Z) {
        return { p_X, p_Y, p_Z, 0.f };
    }

    float4 Minus(const float4& p_A, const float4& p_B) {
        return Vector(p_A.x - p_B.x, p_A.y - p_B.y, p_A.z - p_B.z);
    }

    float4 Plus(const float4& p_A, const float4& p_B) {
        return Vector(p_A.x + p_B.x, p_A.y + p_B.y, p_A.z + p_B.z);
    }

    float4 Cross(const float4& p_A, const float4& p_B) {
        return Vector(
            p_A.y * p_B.z - p_A.z * p_B.y, p_A.z * p_B.x - p_A.x * p_B.z, p_A.x * p_B.y - p_A.y * p_B.x
        );
    }

    float4 Unit(const float4& p_Vector) {
        const float s_Length = std::sqrt(p_Vector.x * p_Vector.x + p_Vector.y * p_Vector.y + p_Vector.z * p_Vector.z);

        if (s_Length < 0.0001f) {
            throw std::runtime_error("A view needs two different points, one not right above the other.");
        }

        return Vector(p_Vector.x / s_Length, p_Vector.y / s_Length, p_Vector.z / s_Length);
    }

    float4 Point(const float4& p_Point) {
        return { p_Point.x, p_Point.y, p_Point.z, 1.f };
    }

    ZEngineAppCommon& EngineApp() {
        if (!*Globals::ApplicationEngineWin32) {
            throw std::runtime_error("The game has not started yet.");
        }

        return (*Globals::ApplicationEngineWin32)->m_pEngineAppCommon;
    }

    TEntityRef<IRenderDestinationEntity> RenderDestination() {
        TEntityRef<IRenderDestinationEntity> s_Destination;
        Functions::ZCameraManager_GetActiveRenderDestinationEntity->Call(Globals::CameraManager, &s_Destination);

        if (!s_Destination.m_pInterfaceRef) {
            throw std::runtime_error("The game shows no scene.");
        }

        return s_Destination;
    }

    bool IsClear(const float4& p_From, const float4& p_To) {
        if (!*Globals::CollisionManager) {
            return true;
        }

        const ZRayQueryInput s_Input { .m_vFrom = Point(p_From), .m_vTo = Point(p_To) };
        ZRayQueryOutput s_Output {};
        return !(*Globals::CollisionManager)->RayCastClosestHit(s_Input, &s_Output)
            || !s_Output.m_pBlockingSpatialEntity.m_pInterfaceRef;
    }

    // Asks the game's own switch for the HUD, HUDVisibility2 in the brick of its user interface.
    void ShowHud(const bool p_Visible) {
        constexpr uint64_t c_HudVisibilityId = 0x63ee23a910f41362;
        const auto s_SceneContext = Globals::Hitman5Module->m_pEntitySceneContext;

        if (!s_SceneContext) {
            return;
        }

        for (const auto& s_Brick : s_SceneContext->m_aLoadedBricks) {
            if (!s_Brick.m_EntityRef) {
                continue;
            }

            auto* s_Factory = s_Brick.m_EntityRef.GetBlueprintFactory();
            const int s_Index = s_Factory ? s_Factory->GetSubEntityIndex(c_HudVisibilityId) : -1;

            if (s_Index < 0) {
                continue;
            }

            ZEntityRef s_Controller(s_Factory->GetSubEntity(s_Brick.m_EntityRef.m_pObj, s_Index));

            if (s_Controller) {
                s_Controller.SetProperty(
                    "m_eCurrentRequest",
                    p_Visible ? ZHUDUIRoot_EHUDVisibility::eHV_INSTANT_ON : ZHUDUIRoot_EHUDVisibility::eHV_INSTANT_OFF
                );
                return;
            }
        }

        Logger::Warn("[NavKitSDKMod] Could not find the HUD to {} it.", p_Visible ? "show" : "hide");
    }

    std::optional<SMatrix> ActorTransform(const std::string& p_Name) {
        const ZActor* s_Actor = Globals::ActorManager->GetActorByName(ZString(p_Name));

        if (!s_Actor) {
            return std::nullopt;
        }

        ZEntityRef s_Entity;
        s_Actor->GetID(s_Entity);
        auto* s_Spatial = s_Entity.QueryInterface<ZSpatialEntity>();
        return s_Spatial ? std::optional(s_Spatial->GetObjectToWorldMatrix()) : std::nullopt;
    }
}

void CameraView::Show(const float4& p_Eye, const float4& p_Target, const float p_FovDegrees) {
    auto& s_App = EngineApp();

    if (!s_App.m_pFreeCamera01.m_pInterfaceRef) {
        Functions::ZEngineAppCommon_CreateFreeCameraAndControl->Call(&s_App);
    }

    if (!s_App.m_pFreeCamera01.m_pInterfaceRef) {
        throw std::runtime_error("The game has no free camera.");
    }

    m_Actor.reset();
    Place(p_Eye, p_Target);
    s_App.m_pFreeCamera01.m_entityRef.SetProperty("m_fFovYDeg", p_FovDegrees);

    if (!m_Active) {
        const auto s_Destination = RenderDestination();
        m_GameCamera = *s_Destination.m_pInterfaceRef->GetSource();
        s_Destination.m_pInterfaceRef->SetSource(&s_App.m_pFreeCamera01.m_entityRef);
        ShowHud(false);
        m_Active = true;
    }
}

bool CameraView::ShowActor(const std::string& p_ActorName, const float p_FovDegrees) {
    const auto s_Transform = ActorTransform(p_ActorName);

    if (!s_Transform) {
        return false;
    }

    const float4 s_Feet = s_Transform->Trans;
    const float4 s_Chest = Vector(0.f, 0.f, 1.4f);
    // People face along their negative Y axis.
    const float s_Front = std::atan2(-s_Transform->YAxis.y, -s_Transform->YAxis.x);
    float4 s_Best = Vector(std::cos(s_Front) * 1.2f, std::sin(s_Front) * 1.2f, 1.55f);

    for (const float s_Away : { 1.8f, 1.3f }) {
        bool s_Found = false;

        // Straight from the front first, then from further and further to the sides.
        for (const float s_Degrees : { 15.f, -15.f, 40.f, -40.f, 65.f, -65.f }) {
            const float s_Angle = s_Front + s_Degrees * std::numbers::pi_v<float> / 180.f;
            const float4 s_Direction = Vector(std::cos(s_Angle), std::sin(s_Angle), 0.f);
            const float4 s_Eye =
                Vector(s_Direction.x * s_Away, s_Direction.y * s_Away, 1.55f);
            // From outside the actor's own body.
            const float4 s_From = Vector(s_Direction.x * 0.6f, s_Direction.y * 0.6f, 1.4f);

            if (IsClear(Plus(s_Feet, s_From), Plus(s_Feet, s_Eye))) {
                s_Best = s_Eye;
                s_Found = true;
                break;
            }
        }

        if (s_Found) {
            break;
        }
    }

    Show(Plus(s_Feet, s_Best), Plus(s_Feet, s_Chest), p_FovDegrees);
    m_Actor = FollowedActor { p_ActorName, s_Best, s_Chest };
    return true;
}

void CameraView::Reset() {
    if (m_Active) {
        const auto s_Destination = RenderDestination();
        s_Destination.m_pInterfaceRef->SetSource(&m_GameCamera);
        ShowHud(true);
    }

    Forget();
}

void CameraView::Forget() {
    m_Active = false;
    m_GameCamera = {};
    m_Actor.reset();
}

void CameraView::Update() {
    if (!m_Active || !m_Actor) {
        return;
    }

    if (const auto s_Transform = ActorTransform(m_Actor->Name)) {
        Place(Plus(s_Transform->Trans, m_Actor->EyeOffset), Plus(s_Transform->Trans, m_Actor->TargetOffset));
    }
}

void CameraView::Place(const float4& p_Eye, const float4& p_Target) {
    // A camera looks along its negative Z axis, with its Y axis up.
    const float4 s_Back = Unit(Minus(p_Eye, p_Target));
    const float4 s_Right = Unit(Cross(Vector(0.f, 0.f, 1.f), s_Back));
    const float4 s_Up = Cross(s_Back, s_Right);
    EngineApp().m_pFreeCamera01.m_pInterfaceRef->SetObjectToWorldMatrixFromEditor(
        SMatrix(s_Right, s_Up, s_Back, Point(p_Eye))
    );
}

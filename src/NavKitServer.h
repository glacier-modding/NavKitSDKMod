#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "uwebsockets/App.h"

#include <Glacier/ZEntity.h>
#include <Glacier/ZMath.h>

// The WebSocket server NavKit connects to, to extract the loaded scene.
class NavKitServer {
public:
    struct SocketUserData {
        std::string ClientId;
        std::string Identifier;
    };

    using WebSocket = uWS::WebSocket<false, true, SocketUserData>;
    using SceneEntities = std::vector<std::tuple<std::vector<std::string>, Quat, ZEntityRef>>;

    NavKitServer();
    ~NavKitServer();

    void OnSceneLoading(const std::string& p_Scene, const std::vector<std::string>& p_Bricks);
    void OnSceneClearing(bool p_FullyUnloadScene);
    void OnEntityTreeRebuilt();

private:
    using EntityIndexMap = std::unordered_map<const void*, size_t>;

    struct CrowdVolumeIndices {
        EntityIndexMap Boxes;
        EntityIndexMap Spheres;
        EntityIndexMap Shapes;
    };

    struct CrowdsJson {
        std::vector<std::string> VolumeShapes;
        std::vector<std::string> Crowds;
    };

    void OnMessage(WebSocket* p_Socket, std::string_view p_Message) noexcept(false);
    void QueueRequest(const std::string& p_ClientId, std::optional<int64_t> p_MessageId, std::function<void()> p_Request);
    void DeferToClient(const std::string& p_ClientId, std::function<void(WebSocket*)> p_Send);
    void SendToClient(const std::string& p_ClientId, std::string p_Message);
    void PublishEvent(std::string p_Event);

    static void SendWelcome(WebSocket* p_Socket);
    void SendHitmanEntity(const std::string& p_ClientId, std::optional<int64_t> p_MessageId);
    void SendError(const std::string& p_ClientId, std::string p_Message, std::optional<int64_t> p_MessageId);
    void SendNavKitScene(const std::string& p_ClientId, bool p_OnlyCollidableMeshes);

    static bool SendEntitiesDetails(WebSocket* p_Socket, const SceneEntities& p_Entities);
    static void SendJsonList(WebSocket* p_Socket, const std::vector<std::string>& p_Items);
    static CrowdsJson WriteCrowdsJson(
        const SceneEntities& p_VolumeBoxEntities, const SceneEntities& p_VolumeSphereEntities
    );
    static std::vector<std::string> WriteUIControlsJson(const SceneEntities& p_UIControlEntities);
    static void WriteScatterMaterials(
        std::ostream& p_Stream, ZEntityRef p_Container, const std::vector<ZEntityRef>& p_SceneMaterials,
        const std::vector<ZEntityRef>& p_ScenePrimitives
    );
    static std::vector<std::string> WriteScattersJson(const SceneEntities& p_ScatterEntities);
    static std::vector<std::string> WriteVoxelSpacesJson(const SceneEntities& p_VoxelSpaceEntities);
    static std::string WriteCrowdEntity(ZEntityRef p_Crowd, const CrowdVolumeIndices& p_VolumeIndices);
    static std::string WriteVolumeShape(ZEntityRef p_Shape);
    static void WriteCrowdTeleport(std::ostream& p_Stream, ZEntityRef p_Teleport);
    static void WriteSplineFlow(std::ostream& p_Stream, ZEntityRef p_Spline);
    static void WriteCrowdGroupBox(
        std::ostream& p_Stream, ZEntityRef p_Group, const CrowdVolumeIndices& p_VolumeIndices
    );
    static void WriteVolume(std::ostream& p_Stream, ZEntityRef p_Volume);
    static void WriteControlPoints(std::ostream& p_Stream, ZEntityRef p_Entity);
    static void WriteMapSpaceBounds(std::ostream& p_Stream, ZEntityRef p_Config);
    static void WriteWorldMatrix(std::ostream& p_Stream, ZEntityRef p_Entity);
    static void WriteSVector3(std::ostream& p_Stream, const SVector3& p_Vector);
    static void WriteCrowdVolumeIndexArray(
        std::ostream& p_Stream,
        ZEntityRef p_Crowd,
        std::string_view p_Key,
        std::string_view p_PropertyName,
        const EntityIndexMap& p_Indices
    );
    static void WriteEntityTransforms(std::ostream& p_Stream, Quat p_Quat, ZEntityRef p_Entity);
    static void WriteEntityIdentity(std::ostream& p_Stream, ZEntityRef p_Entity);
    static void WriteEntityDetails(std::ostream& p_Stream, ZEntityRef p_Entity);
    static void WriteVector3(std::ostream& p_Stream, double p_X, double p_Y, double p_Z);
    static void WriteRotation(std::ostream& p_Stream, double p_Yaw, double p_Pitch, double p_Roll);
    static void WriteQuat(std::ostream& p_Stream, double p_x, double p_y, double p_z, double p_w);
    static void WriteTransform(std::ostream& p_Stream, SMatrix p_Transform);
    static void WritePropertyName(std::ostream& p_Stream, SPropertyData* p_Property);
    static void WriteProperty(std::ostream& p_Stream, ZEntityRef p_Entity, SPropertyData* p_Property);

    static bool IsPropertyValueTrue(const SPropertyData* p_Property, const ZEntityRef& p_Entity);
    static bool IsExcludedFromNavMeshExport(const ZEntityRef& p_Entity);

private:
    uint64_t m_LastClientId = 0;
    uWS::App* m_App = nullptr;
    uWS::Loop* m_Loop = nullptr;
    // Only used on the server thread.
    std::unordered_map<std::string, WebSocket*> m_Sockets;
    std::jthread m_ServerThread;
};

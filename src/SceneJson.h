#pragma once

#include <ostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Game.h"
#include "NavKitGame.h"
#include "NavKitScene.h"

// Writes the scene NavKit gets, and the entities in it, as JSON. HITMAN 3 and 007 First Light share it.
class SceneJson {
public:
    using SceneEntities = std::vector<std::tuple<std::vector<std::string>, Quat, ZEntityRef>>;

    // Runs on the game's update thread.
    static void SendNavKitScene(bool p_OnlyCollidableMeshes, const INavKitGame::SendFn& p_Send);

    static void WriteEntityDetails(std::ostream& p_Stream, ZEntityRef p_Entity);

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

    static std::string WriteEntitiesDetails(const SceneEntities& p_Entities);
    static std::string WriteJsonList(const std::vector<std::string>& p_Items);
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
    static std::vector<std::string> WriteLightsJson(const SceneEntities& p_LightEntities);
    static std::vector<std::string> WriteActorsJson(
        std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
        std::map<std::string, std::vector<std::string>>& p_PrimMatis
    );
    static std::vector<std::string> WriteTerrainsJson(const SceneEntities& p_TerrainEntities);
    static void WriteEntityProperties(std::ostream& p_Stream, ZEntityRef p_Entity);
    static std::string WriteCrowdEntity(ZEntityRef p_Crowd, const CrowdVolumeIndices& p_VolumeIndices);
    static std::string WriteVolumeShape(ZEntityRef p_Shape);
    static void WriteCrowdTeleport(std::ostream& p_Stream, ZEntityRef p_Teleport);
    static void WriteSplineFlow(std::ostream& p_Stream, ZEntityRef p_Spline);
    static void WriteCrowdGroupBox(
        std::ostream& p_Stream, ZEntityRef p_Group, const CrowdVolumeIndices& p_VolumeIndices
    );
    static void WriteVolume(std::ostream& p_Stream, ZEntityRef p_Volume);
    static void WriteControlPoints(std::ostream& p_Stream, ZEntityRef p_Entity);
    static void WriteGateRooms(std::ostream& p_Stream, const ZGateEntity& p_Gate);
    static std::vector<std::string> WriteRoomVolumesJson();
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
    static void WriteVector3(std::ostream& p_Stream, double p_X, double p_Y, double p_Z);
    static void WriteRotation(std::ostream& p_Stream, double p_Yaw, double p_Pitch, double p_Roll);
    static void WriteQuat(std::ostream& p_Stream, double p_x, double p_y, double p_z, double p_w);
    static void WriteTransform(std::ostream& p_Stream, SMatrix p_Transform);
    static void WritePropertyName(std::ostream& p_Stream, SPropertyData* p_Property);
    static void WriteProperty(std::ostream& p_Stream, ZEntityRef p_Entity, SPropertyData* p_Property);

    static bool IsPropertyValueTrue(const SPropertyData* p_Property, const ZEntityRef& p_Entity);
    static bool IsExcludedFromNavMeshExport(const ZEntityRef& p_Entity);
};

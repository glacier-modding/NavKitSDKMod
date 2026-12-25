#include "Absolution/AbsolutionScene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <optional>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include <Glacier/ZActor.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZRender.h>
#include <Glacier/ZResource.h>
#include <Glacier/ZScene.h>

#include <Globals.h>
#include <Logging.h>

#include "GameInfo.h"
#include "JsonHelpers.h"

#include "Absolution/NavKitSDKMod.h"

namespace {
    // A template inside a template inside a brick is deep already; this only stops a cycle.
    constexpr int c_MaxDepth = 64;

    bool IsTemplateFactory(const IEntityBlueprintFactory* p_Factory) {
        return p_Factory && *reinterpret_cast<void* const*>(p_Factory) == Globals::ZTemplateEntityBlueprintFactoryVFTbl;
    }

    bool IsAspectFactory(const IEntityBlueprintFactory* p_Factory) {
        return p_Factory && *reinterpret_cast<void* const*>(p_Factory) == Globals::ZAspectEntityBlueprintFactoryVFTbl;
    }

    /// The template an entity is built from: the factory itself, or the first factory of an aspect, followed through
    /// aspects of aspects. Null when it is not built from a template.
    ZTemplateEntityBlueprintFactory* TemplateFactoryOf(IEntityBlueprintFactory* p_Factory) {
        for (int i = 0; i < 16 && IsAspectFactory(p_Factory); ++i) {
            const auto s_AspectFactory = static_cast<ZAspectEntityBlueprintFactory*>(p_Factory);
            p_Factory = s_AspectFactory->m_aspectFactories.Size() > 0 ? s_AspectFactory->m_aspectFactories[0] : nullptr;
        }

        return IsTemplateFactory(p_Factory) ? static_cast<ZTemplateEntityBlueprintFactory*>(p_Factory) : nullptr;
    }

    // The runtime resource ID of a resource, in hex. NavKit finds the PRIM by it in the header libraries of the game's
    // install, which list a resource in a library by the same ID the game gives it: the library flag and the
    // resource's index in its high half, and the library in its low half, such as 80000292BA2C5E17.
    std::string ResourceHash(const ZRuntimeResourceID& p_Resource) {
        return std::format("{:016X}", p_Resource.GetID());
    }

    ZEntitySceneContext* GetSceneContext() {
        return Globals::Hitman5Module ? Globals::Hitman5Module->m_pSceneContext : nullptr;
    }

    // Reads a property of plain data, whose type is the size of T, into @p p_Value.
    bool ReadProperty(const ZEntityRef p_Entity, const SPropertyData& p_Property, void* p_Value, const size_t p_Size) {
        if (!p_Property.m_pInfo || !p_Property.m_pInfo->m_Type || !p_Property.m_pInfo->m_Type->pTypeInfo ||
            p_Property.m_pInfo->m_Type->pTypeInfo->m_nTypeSize != p_Size) {
            return false;
        }

        void* s_Address = reinterpret_cast<void*>(
            reinterpret_cast<uintptr_t>(p_Entity.m_pEntityTypePtrPtr) + p_Property.m_nPropertyOffset
        );

        if ((p_Property.m_pInfo->m_Flags & E_HAS_GETTER_SETTER) != 0 && p_Property.m_pInfo->m_PropetyGetter) {
            p_Property.m_pInfo->m_PropetyGetter(s_Address, p_Value, p_Property.m_pInfo->m_nExtraData);
        }
        else {
            std::memcpy(p_Value, s_Address, p_Size);
        }

        return true;
    }

    template <typename T>
    std::optional<T> ReadProperty(const ZEntityRef p_Entity, const std::string_view p_Name) {
        const SPropertyData* s_Property =
            (*p_Entity.m_pEntityTypePtrPtr)->GetPropertyData(hash::Crc32(p_Name.data(), p_Name.size()));
        // Aligned, as a getter may write the value with vector instructions.
        alignas(16) uint8_t s_Buffer[sizeof(T)] {};

        if (!s_Property || !ReadProperty(p_Entity, *s_Property, s_Buffer, sizeof(T))) {
            return std::nullopt;
        }

        T s_Value;
        std::memcpy(static_cast<void*>(&s_Value), s_Buffer, sizeof(T));
        return s_Value;
    }

    // The entities that a property lists, or null when there is no such property. The list stays the entity's.
    const TArray<TEntityRef<ZEntityImpl>>* ReadEntityList(const ZEntityRef p_Entity, const uint32_t p_PropertyId) {
        const SPropertyData* s_Property = (*p_Entity.m_pEntityTypePtrPtr)->GetPropertyData(p_PropertyId);

        if (!s_Property || !s_Property->m_pInfo || !s_Property->m_pInfo->m_Type ||
            !s_Property->m_pInfo->m_Type->pTypeInfo ||
            s_Property->m_pInfo->m_Type->pTypeInfo->m_nTypeSize != sizeof(TArray<TEntityRef<ZEntityImpl>>)) {
            return nullptr;
        }

        return reinterpret_cast<const TArray<TEntityRef<ZEntityImpl>>*>(
            reinterpret_cast<uintptr_t>(p_Entity.m_pEntityTypePtrPtr) + s_Property->m_nPropertyOffset
        );
    }

    const TArray<TEntityRef<ZEntityImpl>>* ReadEntityList(const ZEntityRef p_Entity, const std::string_view p_Name) {
        return ReadEntityList(p_Entity, hash::Crc32(p_Name.data(), p_Name.size()));
    }

    // The list of a checkpoint's jump points, which are spread over the part of the mission it starts. The game has only
    // the CRC32 of its name.
    constexpr uint32_t c_CheckPointJumpPointsProperty = 0x9CE02E29;

    // The list of the actors that a mission's target tracker, a ZTargetTrackerEntity, follows for the player: those that
    // 47 is to kill. The game has only the CRC32 of its name.
    constexpr uint32_t c_TargetTrackerActorsProperty = 0x534877A8;

    // The lid or door that a ZHM5BodyContainer opens. The game has only the CRC32 of its name.
    constexpr uint32_t c_BodyContainerLidProperty = 0x9149A266;

    // The places of a ZWaypointBehaviorEntity. The game has only the CRC32 of its name.
    constexpr uint32_t c_BehaviorWaypointsProperty = 0xFA1DDEFB;

    // The entity that a property refers to, or null.
    ZEntityRef ReadReference(const ZEntityRef p_Entity, const uint32_t p_PropertyId) {
        const SPropertyData* s_Property = (*p_Entity.m_pEntityTypePtrPtr)->GetPropertyData(p_PropertyId);
        TEntityRef<ZSpatialEntity> s_Reference {};

        if (!s_Property || (s_Property->m_pInfo && (s_Property->m_pInfo->m_Flags & E_HAS_GETTER_SETTER) != 0)) {
            return {};
        }

        // One to any entity, not to an interface of it, is only the reference.
        if (ZEntityRef s_Plain; ReadProperty(p_Entity, *s_Property, &s_Plain, sizeof(s_Plain))) {
            return s_Plain;
        }

        if (!ReadProperty(p_Entity, *s_Property, &s_Reference, sizeof(s_Reference))) {
            return {};
        }

        return s_Reference.m_entityRef;
    }

    ZEntityRef ReadReference(const ZEntityRef p_Entity, const std::string_view p_Name) {
        return ReadReference(p_Entity, hash::Crc32(p_Name.data(), p_Name.size()));
    }

    // An enum's value, or 0 when there is no such property.
    int32_t ReadEnum(const ZEntityRef p_Entity, const std::string_view p_Name) {
        return ReadProperty<int32_t>(p_Entity, p_Name).value_or(0);
    }

    std::string WriteVector3Json(const SVector3& p_Value) {
        return std::format(R"({{"x":{},"y":{},"z":{}}})", write_json(p_Value.x), write_json(p_Value.y), write_json(p_Value.z));
    }

    // ILightEntity.ELightType, which has the values it has in HITMAN 3.
    constexpr std::array c_LightTypes = {
        "LT_DIRECTIONAL", "LT_ENVIRONMENT", "LT_OMNI", "LT_SPOT", "LT_SQUARESPOT", "LT_CAPSULE",
    };

    // The value of a property as JSON, or empty for a type NavKit has no use for.
    std::string WritePropertyValue(const ZEntityRef p_Entity, const SPropertyData& p_Property) {
        const IType* s_Type = p_Property.m_pInfo->m_Type->pTypeInfo;
        const std::string_view s_TypeName = s_Type->pszTypeName ? s_Type->pszTypeName : "";

        if (s_Type->IsEnum()) {
            int32_t s_Value = 0;

            if (!ReadProperty(p_Entity, p_Property, &s_Value, sizeof(s_Value))) {
                return {};
            }

            // The game has no names for an enum's values; a light's type is the only one that NavKit needs the name of.
            if (s_TypeName == "ILightEntity.ELightType" && s_Value >= 0 &&
                static_cast<size_t>(s_Value) < c_LightTypes.size()) {
                return write_json(c_LightTypes[s_Value]);
            }

            return write_json(s_Value);
        }

        if (s_TypeName == "bool") {
            bool s_Value = false;
            return ReadProperty(p_Entity, p_Property, &s_Value, sizeof(s_Value)) ? write_json(s_Value) : std::string();
        }

        if (s_TypeName == "float32") {
            float s_Value = 0;
            return ReadProperty(p_Entity, p_Property, &s_Value, sizeof(s_Value)) ? write_json(s_Value) : std::string();
        }

        if (s_TypeName == "SVector2") {
            std::array<float, 2> s_Value {};
            return ReadProperty(p_Entity, p_Property, s_Value.data(), sizeof(s_Value))
                ? std::format(R"({{"x":{},"y":{}}})", write_json(s_Value[0]), write_json(s_Value[1]))
                : std::string();
        }

        if (s_TypeName == "SVector3") {
            SVector3 s_Value;
            return ReadProperty(p_Entity, p_Property, &s_Value, sizeof(s_Value)) ? WriteVector3Json(s_Value) : std::string();
        }

        if (s_TypeName == "SColorRGB") {
            std::array<float, 3> s_Value {};
            return ReadProperty(p_Entity, p_Property, s_Value.data(), sizeof(s_Value))
                ? std::format(
                    R"({{"r":{},"g":{},"b":{}}})", write_json(s_Value[0]), write_json(s_Value[1]), write_json(s_Value[2])
                )
                : std::string();
        }

        return {};
    }

    // The game has only the CRC32s of its properties' names. These are the light's that NavKit reads.
    constexpr std::array c_LightProperties = {
        "m_eLightType", "m_diffuseColor", "m_fDiffusePower", "m_vNearAttenuation", "m_vFarAttenuation",
        "m_vAngularAttenuation", "m_fAspectXByY", "m_fCapsuleHeight", "m_vBoxSize", "m_bVisible", "m_bGIOnlyLight",
        "m_bCutsceneLight", "m_bVolumetricOnlyLight",
    };
}

void AbsolutionScene::Clear() {
    m_Built = false;
    m_Entities.clear();
}

void AbsolutionScene::Rebuild() {
    Clear();

    const auto s_SceneCtx = GetSceneContext();

    if (!s_SceneCtx || !s_SceneCtx->m_pLoadedScene.m_pEntityTypePtrPtr) {
        Logger::Warn("[NavKitSDKMod] Cannot build the entity tree because no scene is loaded.");
        return;
    }

    const auto s_SceneFactory = s_SceneCtx->m_sceneBlueprintResource.GetRawPointer();

    if (!IsTemplateFactory(s_SceneFactory)) {
        Logger::Warn("[NavKitSDKMod] Cannot build the entity tree because the scene's blueprint is not loaded.");
        return;
    }

    Walk(s_SceneCtx->m_pLoadedScene, static_cast<ZTemplateEntityBlueprintFactory*>(s_SceneFactory), 0);
    m_Built = true;

    Logger::Info("[NavKitSDKMod] Built the entity tree ({} entities).", m_Entities.size());
}

// Like the Editor mod's AddChildren and AddReferencedChildren: each sub-entity of a template is found at its offset from
// the template's root entity, and a sub-entity built from another template (or an aspect of one) is the root of that
// template's entities. That includes the template's own root, which is often built from yet another template.
void AbsolutionScene::Walk(const ZEntityRef p_Root, ZTemplateEntityBlueprintFactory* p_Factory, const int p_Depth) {
    if (!p_Root.m_pEntityTypePtrPtr || !p_Factory || p_Depth > c_MaxDepth) {
        return;
    }

    const auto s_Count = p_Factory->m_blueprintResources.Size();

    if (p_Factory->m_aSubEntityOffsets.Size() < s_Count) {
        return;
    }

    for (uint32_t i = 0; i < s_Count; ++i) {
        const ZEntityRef s_SubEntity = p_Factory->GetSubEntity(p_Root.m_pEntityTypePtrPtr, static_cast<int32_t>(i));

        if (!s_SubEntity.m_pEntityTypePtrPtr || !*s_SubEntity.m_pEntityTypePtrPtr) {
            continue;
        }

        // The root of a template is the entity of the template that holds it, which was visited there, under the name
        // it is known by. Only the scene's root is visited as a root.
        if (i != static_cast<uint32_t>(p_Factory->m_rootEntityIndex) || p_Depth == 0) {
            const int32_t s_Parent = Mod()->GetBlueprintEntityParent(
                p_Factory->m_ridResource.GetID(), static_cast<int32_t>(i)
            );
            const ZEntityRef s_LogicalParent = s_Parent >= 0 && static_cast<uint32_t>(s_Parent) < s_Count
                ? ZEntityRef(p_Factory->GetSubEntity(p_Root.m_pEntityTypePtrPtr, s_Parent))
                : ZEntityRef();
            Visit(s_SubEntity, p_Factory, static_cast<int32_t>(i), s_LogicalParent);
        }

        if (ZTemplateEntityBlueprintFactory* s_SubFactory = TemplateFactoryOf(p_Factory->GetBlueprintResource(i))) {
            Walk(s_SubEntity, s_SubFactory, p_Depth + 1);
        }
    }
}

void AbsolutionScene::Visit(
    const ZEntityRef p_Entity, const ZTemplateEntityBlueprintFactory* p_Factory, const int32_t p_Index,
    const ZEntityRef p_LogicalParent
) {
    const uint64_t s_BlueprintId = p_Factory->m_ridResource.GetID();
    std::string s_Name = Mod()->GetBlueprintEntityName(s_BlueprintId, p_Index);

    if (s_Name.empty()) {
        // The blueprint was loaded before the mod, so its names were not seen.
        s_Name = std::format("Entity {}", p_Index);
    }

    m_Entities.push_back({p_Entity, s_BlueprintId, p_Index, std::move(s_Name), p_LogicalParent});
}

std::string AbsolutionScene::EntityId(const Entity& p_Entity) {
    // Absolution's blueprints index their entities instead of giving them IDs. The low half of the blueprint's runtime
    // resource ID and the index tell the entity apart from the others in the scene.
    return std::format("{:08x}{:08x}", static_cast<uint32_t>(p_Entity.BlueprintId), static_cast<uint32_t>(p_Entity.Index));
}

std::vector<AbsolutionScene::Mesh> AbsolutionScene::FindMeshes() const {
    std::vector<Mesh> s_Meshes;
    // The geometry, not the entity: a template that holds a mesh and the template's root are two entities of the tree
    // with the same geometry.
    std::unordered_set<const ZGeomEntity*> s_Seen;

    for (size_t i = 0; i < m_Entities.size(); ++i) {
        const auto& s_Entity = m_Entities[i];
        const auto s_Geom = s_Entity.Ref.QueryInterfacePtr<ZGeomEntity>();

        if (!s_Geom || !s_Seen.insert(s_Geom).second) {
            continue;
        }

        const ZResourcePtr s_Prim = s_Geom->GetResourcePtr();

        if (!s_Prim.m_pResourceStub) {
            continue;
        }

        const auto s_Transform = s_Geom->GetObjectToWorldMatrix().Decompose();
        const auto& s_Quat = s_Transform.m_Quaternion.m;

        Mesh s_Mesh;
        s_Mesh.EntityIndex = i;
        s_Mesh.PrimResource = ResourceHash(s_Prim.m_pResourceStub->m_ridResource);
        s_Mesh.Position = s_Transform.m_Position;
        s_Mesh.Rotation = SVector4(s_Quat.x, s_Quat.y, s_Quat.z, s_Quat.w);
        s_Mesh.Scale = s_Transform.m_Scale;
        // Static collision is an aspect of the geometry entity.
        s_Mesh.IsCollidable =
            s_Entity.Ref.HasInterface("ZStaticPhysicsAspect") || s_Entity.Ref.HasInterface("IStaticPhysics");
        s_Mesh.IsVisible = s_Geom->m_bVisible;
        s_Meshes.push_back(std::move(s_Mesh));
    }

    return s_Meshes;
}

std::vector<const AbsolutionScene::Entity*> AbsolutionScene::FindEntities(const std::string& p_TypeName) const {
    std::vector<const Entity*> s_Found;
    std::unordered_set<ZEntityType**> s_Seen;

    for (const auto& s_Entity : m_Entities) {
        if (s_Entity.Ref.HasInterface(p_TypeName) && s_Seen.insert(s_Entity.Ref.m_pEntityTypePtrPtr).second) {
            s_Found.push_back(&s_Entity);
        }
    }

    return s_Found;
}

AbsolutionScene::Rooms AbsolutionScene::FindRooms() const {
    Rooms s_Rooms;

    for (const Entity* s_Room : FindEntities("ZRoomEntity")) {
        s_Rooms.Entities.emplace(s_Room->Ref.m_pEntityTypePtrPtr, s_Room);
    }

    for (const auto& s_Entity : m_Entities) {
        if (s_Entity.LogicalParent.m_pEntityTypePtrPtr) {
            s_Rooms.LogicalParents.emplace(s_Entity.Ref.m_pEntityTypePtrPtr, s_Entity.LogicalParent);
        }
    }

    return s_Rooms;
}

const AbsolutionScene::Entity* AbsolutionScene::Rooms::Find(const ZEntityRef p_Room) const {
    const auto s_Room = Entities.find(p_Room.m_pEntityTypePtrPtr);
    return s_Room == Entities.end() ? nullptr : s_Room->second;
}

const AbsolutionScene::Entity* AbsolutionScene::Rooms::FindAround(const ZEntityRef p_Entity) const {
    ZEntityRef s_Entity = p_Entity;

    for (int i = 0; i < c_MaxDepth && s_Entity.m_pEntityTypePtrPtr; ++i) {
        const auto* s_Spatial = s_Entity.QueryInterfacePtr<ZSpatialEntity>();
        const ZEntityRef s_TransformParent = s_Spatial ? s_Spatial->m_transformParentID : ZEntityRef();

        if (const Entity* s_Room = Find(s_TransformParent)) {
            return s_Room;
        }

        const auto s_Logical = LogicalParents.find(s_Entity.m_pEntityTypePtrPtr);
        const ZEntityRef s_LogicalParent = s_Logical == LogicalParents.end() ? ZEntityRef() : s_Logical->second;

        if (const Entity* s_Room = Find(s_LogicalParent)) {
            return s_Room;
        }

        s_Entity = s_TransformParent.m_pEntityTypePtrPtr ? s_TransformParent : s_LogicalParent;
    }

    return nullptr;
}

namespace {
    DecomposedTransform WorldTransform(const ZEntityRef p_Entity) {
        return p_Entity.QueryInterfacePtr<ZSpatialEntity>()->GetObjectToWorldMatrix().Decompose();
    }

    std::string WriteMatrixJson(const SMatrix& p_Matrix) {
        return std::format(
            R"({{"x":{},"y":{},"z":{},"t":{}}})",
            WriteVector3Json(SVector3(p_Matrix.XAxis.x, p_Matrix.XAxis.y, p_Matrix.XAxis.z)),
            WriteVector3Json(SVector3(p_Matrix.YAxis.x, p_Matrix.YAxis.y, p_Matrix.YAxis.z)),
            WriteVector3Json(SVector3(p_Matrix.ZAxis.x, p_Matrix.ZAxis.y, p_Matrix.ZAxis.z)),
            WriteVector3Json(SVector3(p_Matrix.Trans.x, p_Matrix.Trans.y, p_Matrix.Trans.z))
        );
    }

    // "id", "name", "position" and "rotation", with a comma after them.
    std::string WriteIdentityJson(const std::string& p_Id, const std::string& p_Name, const ZEntityRef p_Entity) {
        const auto s_Transform = WorldTransform(p_Entity);
        const auto& s_Quat = s_Transform.m_Quaternion.m;
        return std::format(
            R"("id":{},"name":{},"position":{},"rotation":{{"x":{},"y":{},"z":{},"w":{}}},)", write_json(p_Id),
            write_json(p_Name), WriteVector3Json(s_Transform.m_Position), write_json(s_Quat.x), write_json(s_Quat.y),
            write_json(s_Quat.z), write_json(s_Quat.w)
        );
    }
}

ZEntityRef AbsolutionScene::Rooms::ParentOf(const ZEntityRef p_Entity) const {
    if (const auto* s_Spatial = p_Entity.QueryInterfacePtr<ZSpatialEntity>();
        s_Spatial && s_Spatial->m_transformParentID.m_pEntityTypePtrPtr) {
        return s_Spatial->m_transformParentID;
    }

    const auto s_Logical = LogicalParents.find(p_Entity.m_pEntityTypePtrPtr);
    return s_Logical == LogicalParents.end() ? ZEntityRef() : s_Logical->second;
}

const AbsolutionScene::Usables::Part* AbsolutionScene::Usables::Find(
    const ZEntityRef p_Mesh, const Rooms& p_Rooms
) const {
    ZEntityRef s_Entity = p_Mesh;

    for (int i = 0; i < c_MaxDepth && s_Entity.m_pEntityTypePtrPtr; ++i) {
        if (const auto s_Part = Parts.find(s_Entity.m_pEntityTypePtrPtr); s_Part != Parts.end()) {
            return &s_Part->second;
        }

        s_Entity = p_Rooms.ParentOf(s_Entity);
    }

    return nullptr;
}

AbsolutionScene::Usables AbsolutionScene::FindUsables(const Rooms& p_Rooms) const {
    Usables s_Usables;
    std::unordered_map<ZEntityType**, size_t> s_Indices;

    for (size_t i = 0; i < m_Entities.size(); ++i) {
        s_Indices.emplace(m_Entities[i].Ref.m_pEntityTypePtrPtr, i);
    }

    const auto s_WriteStart = [&](const size_t p_Index, const char* p_Type) {
        const Entity& s_Entity = m_Entities[p_Index];
        return std::format(
            R"({{"id":{},"name":{},"treeIndex":{},"type":"{}","transform":{})", write_json(EntityId(s_Entity)),
            write_json(s_Entity.Name), write_json(static_cast<uint32_t>(p_Index)), p_Type,
            WriteMatrixJson(s_Entity.Ref.QueryInterfacePtr<ZSpatialEntity>()->GetObjectToWorldMatrix())
        );
    };

    const auto s_WritePlace = [](const ZEntityRef p_Entity) {
        const auto s_Place = WorldTransform(p_Entity).m_Position;
        return WriteVector3Json(s_Place);
    };

    // A container's template has both what bodies are put in and what 47 hides in, one in the other, and its root has
    // the interfaces of what is in it.
    struct Container {
        ZEntityRef Lid;
        std::optional<int32_t> ClosetType;
    };

    std::vector<ZEntityRef> s_Roots;
    std::unordered_map<ZEntityType**, Container> s_Containers;

    for (const char* s_Type : {"ZHM5BodyContainer", "ZHM5Closet"}) {
        for (const Entity* s_Entity : FindEntities(s_Type)) {
            ZEntityRef s_Root;
            ZEntityRef s_Climbed = s_Entity->Ref;

            for (int i = 0; i < c_MaxDepth && s_Climbed.m_pEntityTypePtrPtr; ++i) {
                if ((s_Climbed.HasInterface("ZHM5BodyContainer") || s_Climbed.HasInterface("ZHM5Closet")) &&
                    s_Climbed.QueryInterfacePtr<ZSpatialEntity>() &&
                    s_Indices.contains(s_Climbed.m_pEntityTypePtrPtr)) {
                    s_Root = s_Climbed;
                }

                s_Climbed = p_Rooms.ParentOf(s_Climbed);
            }

            if (!s_Root.m_pEntityTypePtrPtr) {
                continue;
            }

            const auto [s_Found, s_IsNew] = s_Containers.try_emplace(s_Root.m_pEntityTypePtrPtr);

            if (s_IsNew) {
                s_Roots.push_back(s_Root);
            }

            if (const ZEntityRef s_Lid = ReadReference(s_Entity->Ref, c_BodyContainerLidProperty);
                s_Lid.m_pEntityTypePtrPtr && s_Lid.QueryInterfacePtr<ZSpatialEntity>()) {
                s_Found->second.Lid = s_Lid;
            }

            if (const auto s_ClosetType = ReadProperty<int32_t>(s_Entity->Ref, "m_eClosetType")) {
                s_Found->second.ClosetType = s_ClosetType;
            }
        }
    }

    for (const ZEntityRef s_Root : s_Roots) {
        const Container& s_Container = s_Containers[s_Root.m_pEntityTypePtrPtr];
        const size_t s_Index = s_Indices[s_Root.m_pEntityTypePtrPtr];
        // ZHM5Closet.EClosetType: 0 is one that 47 stands in, and 2 a dumpster or crate.
        std::string s_Json = s_WriteStart(s_Index, s_Container.ClosetType == 0 ? "closet" : "bodyContainer");

        if (s_Container.Lid.m_pEntityTypePtrPtr) {
            s_Json += R"(,"lid":)" + s_WritePlace(s_Container.Lid);
        }

        s_Usables.Json.push_back(s_Json + "}");
        s_Usables.Parts[s_Root.m_pEntityTypePtrPtr] = {s_Index, 0};
    }

    // A double door is a single one too.
    for (const Entity* s_Door : FindEntities("ZHM5SingleDoor")) {
        const auto s_Index = s_Indices.find(s_Door->Ref.m_pEntityTypePtrPtr);
        const std::array s_Leaves = {
            ReadReference(s_Door->Ref, "m_rDoorFrame1"), ReadReference(s_Door->Ref, "m_rDoorFrame2")
        };

        if (s_Index == s_Indices.end() || !s_Door->Ref.QueryInterfacePtr<ZSpatialEntity>() ||
            !s_Leaves[0].m_pEntityTypePtrPtr || !s_Leaves[0].QueryInterfacePtr<ZSpatialEntity>()) {
            continue;
        }

        std::string s_Json = s_WriteStart(s_Index->second, "door") + std::format(
            R"(,"angle":{},"openDirection":{},"initialState":{},"leaves":[)",
            write_json(ReadProperty<float>(s_Door->Ref, "m_fRotAngle").value_or(90.f)),
            ReadEnum(s_Door->Ref, "m_OpenDir"), ReadEnum(s_Door->Ref, "m_InitialState")
        );

        for (size_t i = 0; i < s_Leaves.size(); ++i) {
            if (s_Leaves[i].m_pEntityTypePtrPtr && s_Leaves[i].QueryInterfacePtr<ZSpatialEntity>()) {
                s_Json += (i == 0 ? "" : ",") + s_WritePlace(s_Leaves[i]);
                s_Usables.Parts[s_Leaves[i].m_pEntityTypePtrPtr] = {s_Index->second, static_cast<int>(i) + 1};
            }
        }

        s_Usables.Json.push_back(s_Json + "]}");
    }

    return s_Usables;
}

std::unordered_set<size_t> AbsolutionScene::FindCarried(
    const std::vector<Mesh>& p_Meshes, const Rooms& p_Rooms
) const {
    std::unordered_set<ZEntityType**> s_People;
    std::vector<SVector3> s_Feet;

    for (const char* s_Type : {"ZActor", "ZHitman5"}) {
        for (const Entity* s_Person : FindEntities(s_Type)) {
            if (s_Person->Ref.QueryInterfacePtr<ZSpatialEntity>()) {
                s_People.insert(s_Person->Ref.m_pEntityTypePtrPtr);
                s_Feet.push_back(WorldTransform(s_Person->Ref).m_Position);
            }
        }
    }

    std::unordered_set<size_t> s_Carried;

    for (size_t i = 0; i < p_Meshes.size(); ++i) {
        const Mesh& s_Mesh = p_Meshes[i];
        ZEntityRef s_Entity = m_Entities[s_Mesh.EntityIndex].Ref;

        if (s_People.contains(s_Entity.m_pEntityTypePtrPtr)) {
            continue;
        }

        // What is on a bone has no transform parent, though its blueprint has it in something, such as a gun of an
        // actor's inventory or the mask that 47 has on. It is then where the person is.
        bool s_IsDetached = false;
        bool s_IsOfPerson = false;

        for (int k = 0; k < c_MaxDepth && s_Entity.m_pEntityTypePtrPtr && !s_IsOfPerson; ++k) {
            const auto* s_Spatial = s_Entity.QueryInterfacePtr<ZSpatialEntity>();
            const bool s_IsAttached = s_Spatial && s_Spatial->m_transformParentID.m_pEntityTypePtrPtr;
            s_Entity = p_Rooms.ParentOf(s_Entity);
            s_IsDetached |= !s_IsAttached && s_Entity.m_pEntityTypePtrPtr && p_Rooms.ParentOf(s_Entity).m_pEntityTypePtrPtr;
            s_IsOfPerson = s_People.contains(s_Entity.m_pEntityTypePtrPtr);
        }

        const bool s_IsOnPerson = s_IsDetached && std::ranges::any_of(s_Feet, [&](const SVector3& p_Foot) {
            const float s_Height = s_Mesh.Position.z - p_Foot.z;
            return std::hypot(s_Mesh.Position.x - p_Foot.x, s_Mesh.Position.y - p_Foot.y) < 0.7f && s_Height > 0.2f &&
                s_Height < 2.1f;
        });

        if (s_IsOfPerson || s_IsOnPerson) {
            s_Carried.insert(i);
        }
    }

    return s_Carried;
}

// The people as HITMAN 3's are sent, with what Absolution knows of them: it has no outfits that HITMAN 3 knows, and
// their meshes, which are those of the actors' own entities, are among the scene's.
std::vector<std::string> AbsolutionScene::WriteActors() const {
    std::unordered_set<ZEntityType**> s_Targets;

    for (const Entity* s_Tracker : FindEntities("ZTargetTrackerEntity")) {
        const auto* s_Actors = ReadEntityList(s_Tracker->Ref, c_TargetTrackerActorsProperty);

        for (uint32_t i = 0; s_Actors && i < s_Actors->Size(); ++i) {
            s_Targets.insert((*s_Actors)[i].m_entityRef.m_pEntityTypePtrPtr);
        }
    }

    std::vector<std::string> s_Found;

    for (const Entity* s_Entity : FindEntities("ZActor")) {
        const auto s_Actor = s_Entity->Ref.QueryInterfacePtr<ZActor>();
        const auto s_Spatial = s_Entity->Ref.QueryInterfacePtr<ZSpatialEntity>();

        if (!s_Actor || !s_Spatial) {
            continue;
        }

        const std::string s_Name(s_Actor->m_sActorName.ToCString(), s_Actor->m_sActorName.Length());
        std::ostringstream s_Stream;
        s_Stream << "{" << write_json("id") << ":" << write_json(EntityId(*s_Entity)) << "," << write_json("name")
            << ":" << write_json(s_Entity->Name) << R"(,"actorName":)" << write_json(s_Name) << R"(,"actorType":)"
            << write_json(static_cast<int32_t>(s_Actor->m_eActorType)) << R"(,"isTarget":)"
            << write_json(s_Targets.contains(s_Entity->Ref.m_pEntityTypePtrPtr)) << R"(,"transform":)"
            << WriteMatrixJson(s_Spatial->GetObjectToWorldMatrix()) << R"(,"meshes":[]})";
        s_Found.push_back(s_Stream.str());
    }

    return s_Found;
}

// Where 47 can leave a contract, which are the ways out of the mission too. Absolution's story missions have no exit of
// their own, only triggers that end a part of the mission.
std::vector<std::string> AbsolutionScene::WriteExits() const {
    std::vector<std::string> s_Found;

    for (const Entity* s_Start : FindEntities("ZContractExitStartEntity")) {
        // It is in the exit's template, whose root is at the foot of the door or whatever 47 leaves by.
        const Entity* s_Exit = FindEntity(s_Start->LogicalParent);
        const auto s_Spatial = s_Exit ? s_Exit->Ref.QueryInterfacePtr<ZSpatialEntity>() : nullptr;

        if (!s_Spatial) {
            continue;
        }

        s_Found.push_back(std::format(
            R"({{"id":{},"name":{},"transform":{}}})", write_json(EntityId(*s_Exit)), write_json(s_Exit->Name),
            WriteMatrixJson(s_Spatial->GetObjectToWorldMatrix())
        ));
    }

    return s_Found;
}

std::vector<std::string> AbsolutionScene::WriteLights() const {
    std::vector<std::string> s_Lights;

    for (const Entity* s_Entity : FindEntities("ZLightEntity")) {
        const auto* s_Spatial = s_Entity->Ref.QueryInterfacePtr<ZSpatialEntity>();

        if (!s_Spatial) {
            continue;
        }

        ZEntityType* s_Type = *s_Entity->Ref.m_pEntityTypePtrPtr;
        std::ostringstream s_Stream;
        s_Stream << R"({"id":)" << write_json(EntityId(*s_Entity)) << R"(,"name":)" << write_json(s_Entity->Name)
            << R"(,"transform":)" << WriteMatrixJson(s_Spatial->GetObjectToWorldMatrix()) << R"(,"properties":{)";
        bool s_First = true;

        for (const std::string_view s_Name : c_LightProperties) {
            const SPropertyData* s_Property = s_Type->GetPropertyData(hash::Crc32(s_Name.data(), s_Name.size()));
            const std::string s_Value = s_Property && s_Property->m_pInfo && s_Property->m_pInfo->m_Type &&
                s_Property->m_pInfo->m_Type->pTypeInfo ? WritePropertyValue(s_Entity->Ref, *s_Property) : std::string();

            if (s_Value.empty()) {
                continue;
            }

            s_Stream << (s_First ? "" : ",") << write_json(s_Name) << R"(:{"type":)"
                << write_json(s_Property->m_pInfo->m_Type->pTypeInfo->pszTypeName) << R"(,"data":)" << s_Value << "}";
            s_First = false;
        }

        s_Stream << "}}";
        s_Lights.push_back(s_Stream.str());
    }

    return s_Lights;
}

namespace {
    // The resource that a property refers to, as NavKit finds it by in the game's install, or empty.
    std::string ReadResource(const ZEntityRef p_Entity, const std::string_view p_Name) {
        const SPropertyData* s_Property =
            (*p_Entity.m_pEntityTypePtrPtr)->GetPropertyData(hash::Crc32(p_Name.data(), p_Name.size()));
        ZResourcePtr s_Resource;

        if (!s_Property || !s_Property->m_pInfo || !s_Property->m_pInfo->m_Type ||
            !s_Property->m_pInfo->m_Type->pTypeInfo ||
            s_Property->m_pInfo->m_Type->pTypeInfo->m_nTypeSize != sizeof(ZResourcePtr)) {
            return {};
        }

        void* s_Address = reinterpret_cast<void*>(
            reinterpret_cast<uintptr_t>(p_Entity.m_pEntityTypePtrPtr) + s_Property->m_nPropertyOffset
        );

        if ((s_Property->m_pInfo->m_Flags & E_HAS_GETTER_SETTER) != 0 && s_Property->m_pInfo->m_PropetyGetter) {
            s_Property->m_pInfo->m_PropetyGetter(s_Address, &s_Resource, s_Property->m_pInfo->m_nExtraData);
            return s_Resource.m_pResourceStub ? ResourceHash(s_Resource.m_pResourceStub->m_ridResource) : std::string();
        }

        const auto* s_Stub = static_cast<const ZResourcePtr*>(s_Address)->m_pResourceStub;
        return s_Stub ? ResourceHash(s_Stub->m_ridResource) : std::string();
    }

    // The properties of @p p_Entity among @p p_Names, as "name":{"type":...,"data":...}.
    template <typename T>
    std::string WritePropertiesJson(const ZEntityRef p_Entity, const T& p_Names) {
        std::string s_Json;

        for (const auto& [s_Name, s_Id] : p_Names) {
            const SPropertyData* s_Property = (*p_Entity.m_pEntityTypePtrPtr)->GetPropertyData(s_Id);
            const std::string s_Value = s_Property && s_Property->m_pInfo && s_Property->m_pInfo->m_Type &&
                s_Property->m_pInfo->m_Type->pTypeInfo ? WritePropertyValue(p_Entity, *s_Property) : std::string();

            if (!s_Value.empty()) {
                s_Json += std::format(
                    R"({}{}:{{"type":{},"data":{}}})", s_Json.empty() ? "" : ",", write_json(s_Name),
                    write_json(s_Property->m_pInfo->m_Type->pTypeInfo->pszTypeName), s_Value
                );
            }
        }

        return s_Json;
    }

    struct NamedProperty {
        std::string_view Name;
        uint32_t Id;

        constexpr NamedProperty(const std::string_view p_Name) : Name(p_Name), Id(hash::Crc32(p_Name.data(), p_Name.size())) {}
        // One that the game has only the CRC32 of its name of.
        constexpr NamedProperty(const std::string_view p_Name, const uint32_t p_Id) : Name(p_Name), Id(p_Id) {}
    };

    // What of a ZRenderPostfilterParametersEntity HITMAN 3's has too, and what its colours and exposure are made of.
    constexpr std::array c_PostfilterProperties = {
        NamedProperty("m_bColorCorrectionEnabled"), NamedProperty("saturation", 0xEDF909E1),
        NamedProperty("m_bDepthRemapEnabled"), NamedProperty("m_fDepthRemapNearRange"),
        NamedProperty("m_fDepthRemapFarRange"), NamedProperty("m_bFogEnabled"), NamedProperty("m_bFogGlobal"),
        NamedProperty("m_fFogDensity"), NamedProperty("m_vFogNearDistances"), NamedProperty("m_FogColor"),
        NamedProperty("m_fFogTurbulenceOpacity"), NamedProperty("m_vFogTurbulenceNearScale"),
        NamedProperty("m_vFogTurbulenceVelocity"), NamedProperty("m_fFogTurbulenceChaos"),
        NamedProperty("m_vHDRAdaptationSpeed"), NamedProperty("m_vHDRAdaptationRange"),
        NamedProperty("m_fHDRMiddleGray"), NamedProperty("m_bHDRGlareEnabled"), NamedProperty("m_eHDRGlareType"),
        NamedProperty("m_fHDRBrightPassThreshold"), NamedProperty("m_fHDRBloomScale"),
        NamedProperty("m_fHDRStarScale"), NamedProperty("m_bHDRLensFlareEnabled"),
        NamedProperty("m_fHDRLensFlareAttenuation"), NamedProperty("m_HDRLensFlareColorA"),
        NamedProperty("m_fHDRLensFlareThresholdA"), NamedProperty("m_HDRLensFlareColorB"),
        NamedProperty("m_fHDRLensFlareThresholdB"), NamedProperty("m_HDRLensFlareColorC"),
        NamedProperty("m_fHDRLensFlareThresholdC"), NamedProperty("m_HDRLensFlareColorD"),
        NamedProperty("m_fHDRLensFlareThresholdD"), NamedProperty("m_bNoiseEnabled"),
        NamedProperty("m_fNoiseIntensity"), NamedProperty("m_fNoiseScale"), NamedProperty("m_bSSAOEnabled"),
        NamedProperty("m_fSSAOOcclusionRange"), NamedProperty("m_bVignetteEnabled"),
        NamedProperty("m_fVignetteStrength"), NamedProperty("m_VignetteColor"),
        NamedProperty("m_fVignetteGradientLightStrength"), NamedProperty("m_fVignetteGradientLightSize"),
        NamedProperty("m_vVignetteGradientLightColor"),
    };

    constexpr std::array c_GlobalLightProperties = {
        NamedProperty("m_AmbientColor", 0x843794A0), NamedProperty("m_fAmbientIntensity", 0xC2E95679),
        NamedProperty("m_GroundColor", 0x2D170AA5), NamedProperty("m_fGroundIntensity", 0x9543A0C6),
        NamedProperty("m_BackColor"), NamedProperty("m_fBackColorIntensity"),
    };

    constexpr std::array c_ColorCurves = {
        "m_Grey", "m_RedOfRed", "m_GreenOfRed", "m_BlueOfRed", "m_RedOfGreen", "m_GreenOfGreen", "m_BlueOfGreen",
        "m_RedOfBlue", "m_GreenOfBlue", "m_BlueOfBlue",
    };

    // The colour curves of a post filter, near and far.
    constexpr std::array c_ColorCurvesProperties = {
        NamedProperty("nearCurves", 0x91193544), NamedProperty("farCurves", 0x081064FE),
    };

    // A ZColorCorrectionCurvesEntity: each curve as its segments, of eight numbers each.
    std::string WriteColorCurvesJson(const ZEntityRef p_Curves) {
        std::string s_Json;

        for (const std::string_view s_Name : c_ColorCurves) {
            const SPropertyData* s_Property =
                (*p_Curves.m_pEntityTypePtrPtr)->GetPropertyData(hash::Crc32(s_Name.data(), s_Name.size()));
            using Segments = TArray<std::array<float, 8>>;

            if (!s_Property || !s_Property->m_pInfo || !s_Property->m_pInfo->m_Type ||
                !s_Property->m_pInfo->m_Type->pTypeInfo ||
                s_Property->m_pInfo->m_Type->pTypeInfo->m_nTypeSize != sizeof(Segments)) {
                continue;
            }

            // The entity has its curve elsewhere, so only the property's getter gives a copy of it.
            Segments s_Segments;

            if ((s_Property->m_pInfo->m_Flags & E_HAS_GETTER_SETTER) == 0 ||
                !ReadProperty(p_Curves, *s_Property, &s_Segments, sizeof(s_Segments))) {
                continue;
            }

            s_Json += std::format("{}{}:[", s_Json.empty() ? "" : ",", write_json(s_Name));

            for (uint32_t i = 0; i < s_Segments.Size(); ++i) {
                s_Json += i == 0 ? "[" : ",[";

                for (size_t k = 0; k < 8; ++k) {
                    s_Json += (k == 0 ? "" : ",") + write_json(s_Segments.GetStart()[i][k]);
                }

                s_Json += "]";
            }

            s_Json += "]";
        }

        return "{" + s_Json + "}";
    }

    // The entities that a property lists, whether by an interface of theirs or as a TArray<ZEntityRef>.
    std::vector<ZEntityRef> ReadEntities(const ZEntityRef p_Entity, const std::string_view p_Name) {
        const uint32_t s_Id = hash::Crc32(p_Name.data(), p_Name.size());
        const SPropertyData* s_Property = (*p_Entity.m_pEntityTypePtrPtr)->GetPropertyData(s_Id);
        const auto* s_List = ReadEntityList(p_Entity, s_Id);
        std::vector<ZEntityRef> s_Entities;

        if (!s_List) {
            return s_Entities;
        }

        const char* s_TypeName = s_Property->m_pInfo->m_Type->pTypeInfo->pszTypeName;

        if (s_TypeName && std::string_view(s_TypeName) == "TArray<ZEntityRef>") {
            for (const ZEntityRef s_Entity : *reinterpret_cast<const TArray<ZEntityRef>*>(s_List)) {
                s_Entities.push_back(s_Entity);
            }
        }
        else {
            for (const auto& s_Entity : *s_List) {
                s_Entities.push_back(s_Entity.m_entityRef);
            }
        }

        std::erase_if(s_Entities, [](const ZEntityRef p_Listed) { return !p_Listed.m_pEntityTypePtrPtr; });
        return s_Entities;
    }

    double ReadSeconds(const ZEntityRef p_Entity, const std::string_view p_Name) {
        const auto s_Time = ReadProperty<int64_t>(p_Entity, p_Name);
        return s_Time ? static_cast<double>(*s_Time) / 1024.0 / 1024.0 : 0.0;
    }
}

// The post filters that the scene looks through, not those that a game state, such as instinct, puts over them.
std::vector<std::string> AbsolutionScene::WritePostfilters() const {
    std::vector<std::string> s_Found;

    for (const Entity* s_Controller : FindEntities("ZRenderPostfilterControllerEntity")) {
        const ZEntityRef s_Filter = ReadReference(s_Controller->Ref, "m_PostfilterParametersEntity");
        const Entity* s_Entity = FindEntity(s_Filter);

        if (!s_Entity) {
            continue;
        }

        std::string s_Json = std::format(
            R"({{"id":{},"name":{},"properties":{{{}}})", write_json(EntityId(*s_Entity)), write_json(s_Entity->Name),
            WritePropertiesJson(s_Filter, c_PostfilterProperties)
        );

        for (const auto& [s_Name, s_Id] : c_ColorCurvesProperties) {
            if (const ZEntityRef s_Curves = ReadReference(s_Filter, s_Id); s_Curves.m_pEntityTypePtrPtr) {
                s_Json += std::format(R"(,{}:{})", write_json(s_Name), WriteColorCurvesJson(s_Curves));
            }
        }

        s_Found.push_back(s_Json + "}");
    }

    return s_Found;
}

std::vector<std::string> AbsolutionScene::WriteGlobalLights() const {
    std::vector<std::string> s_Found;

    for (const Entity* s_Light : FindEntities("ZGlobalLightEntity")) {
        s_Found.push_back(std::format(
            R"({{"id":{},"name":{},"properties":{{{}}}}})", write_json(EntityId(*s_Light)), write_json(s_Light->Name),
            WritePropertiesJson(s_Light->Ref, c_GlobalLightProperties)
        ));
    }

    return s_Found;
}

std::vector<std::string> AbsolutionScene::WriteFogBoxes() const {
    std::vector<std::string> s_Found;

    for (const Entity* s_Box : FindEntities("ZFogBoxEntity")) {
        const auto* s_Spatial = s_Box->Ref.QueryInterfacePtr<ZSpatialEntity>();
        const auto s_Size = ReadProperty<SVector3>(s_Box->Ref, "m_vGlobalSize");

        if (!s_Spatial || !s_Size) {
            continue;
        }

        s_Found.push_back(std::format(
            R"({{"id":{},"name":{},"transform":{},"size":{},"fadePositive":{},"fadeNegative":{},"isNegative":{}}})",
            write_json(EntityId(*s_Box)), write_json(s_Box->Name), WriteMatrixJson(s_Spatial->GetObjectToWorldMatrix()),
            WriteVector3Json(*s_Size),
            WriteVector3Json(ReadProperty<SVector3>(s_Box->Ref, "m_vFadeDistancePositive").value_or(SVector3(0, 0, 0))),
            WriteVector3Json(ReadProperty<SVector3>(s_Box->Ref, "m_vFadeDistanceNegative").value_or(SVector3(0, 0, 0))),
            write_json(ReadProperty<bool>(s_Box->Ref, "m_bIsNegativeFogBox").value_or(false))
        ));
    }

    return s_Found;
}

// What people do when nothing disturbs them: a behavior is a list of places, at each of which they act, and
// has conditions when the mission's story decides when it is done.
std::vector<std::string> AbsolutionScene::WriteBehaviors() const {
    std::unordered_map<ZEntityType**, const Entity*> s_Entities;
    std::unordered_map<ZEntityType**, std::vector<const Entity*>> s_Waypoints;

    for (const auto& s_Entity : m_Entities) {
        s_Entities.emplace(s_Entity.Ref.m_pEntityTypePtrPtr, &s_Entity);

        // A waypoint's template has another waypoint in it, which has its acts.
        if (s_Entity.Ref.HasInterface("ZWaypointEntity")) {
            s_Waypoints[s_Entity.LogicalParent.m_pEntityTypePtrPtr].push_back(&s_Entity);
        }
    }

    const auto s_Find = [&](const ZEntityRef p_Entity) -> const Entity* {
        const auto s_Entity = s_Entities.find(p_Entity.m_pEntityTypePtrPtr);
        return s_Entity == s_Entities.end() ? nullptr : s_Entity->second;
    };

    std::vector<std::string> s_Found;

    for (const Entity* s_Behavior : FindEntities("ZWaypointBehaviorEntity")) {
        const Entity* s_Actor = s_Find(ReadReference(s_Behavior->Ref, "m_pActor"));
        const auto* s_Places = ReadEntityList(s_Behavior->Ref, c_BehaviorWaypointsProperty);

        if (!s_Actor || !s_Places) {
            continue;
        }

        const auto* s_Conditions = ReadEntityList(s_Behavior->Ref, "m_conditions");
        bool s_IsInitial = true;
        std::string s_ConditionNames;

        for (uint32_t i = 0; s_Conditions && i < s_Conditions->Size(); ++i) {
            const ZEntityRef s_Condition = (*s_Conditions)[i].m_entityRef;

            if (s_Condition.m_pEntityTypePtrPtr) {
                const Entity* s_Entity = s_Find(s_Condition);
                s_IsInitial &= ReadProperty<bool>(s_Condition, "m_Value").value_or(true);
                s_ConditionNames +=
                    (s_ConditionNames.empty() ? "" : ",") + write_json(s_Entity ? s_Entity->Name : std::string());
            }
        }

        const Entity* s_Folder = s_Find(s_Behavior->LogicalParent);
        std::string s_Json = std::format(
            R"({{"id":{},"name":{},"folder":{},"actor":{},"isInitial":{},"conditions":[{}],"moveSpeed":{},"waypoints":[)",
            write_json(EntityId(*s_Behavior)), write_json(s_Behavior->Name),
            write_json(s_Folder ? s_Folder->Name : std::string()), write_json(EntityId(*s_Actor)),
            write_json(s_IsInitial), s_ConditionNames, ReadEnum(s_Behavior->Ref, "m_eMoveSpeed")
        );
        bool s_First = true;

        for (uint32_t i = 0; i < s_Places->Size(); ++i) {
            const ZEntityRef s_Place = (*s_Places)[i].m_entityRef;
            const auto* s_Spatial = s_Place.m_pEntityTypePtrPtr ? s_Place.QueryInterfacePtr<ZSpatialEntity>() : nullptr;

            if (!s_Spatial) {
                continue;
            }

            const Entity* s_Entity = s_Find(s_Place);
            std::vector<ZEntityRef> s_Acting = {s_Place};

            if (const auto s_Inner = s_Waypoints.find(s_Place.m_pEntityTypePtrPtr); s_Inner != s_Waypoints.end()) {
                for (const Entity* s_Waypoint : s_Inner->second) {
                    s_Acting.push_back(s_Waypoint->Ref);
                }
            }

            std::string s_Networks;

            for (const ZEntityRef s_Waypoint : s_Acting) {
                const auto* s_Acts = ReadEntityList(s_Waypoint, "m_Acts");

                for (uint32_t k = 0; s_Networks.empty() && s_Acts && k < s_Acts->Size(); ++k) {
                    if (const ZEntityRef s_Act = (*s_Acts)[k].m_entityRef; s_Act.m_pEntityTypePtrPtr) {
                        if (const std::string s_Network = ReadResource(s_Act, "m_RuntimeNetworkResourceID");
                            !s_Network.empty()) {
                            s_Networks = write_json(s_Network);
                        }
                    }
                }
            }

            s_Json += std::format(
                R"({}{{"id":{},"name":{},"transform":{},"delay":{},"alignRotation":{},"networks":[{}]}})",
                s_First ? "" : ",", write_json(s_Entity ? EntityId(*s_Entity) : std::string()),
                write_json(s_Entity ? s_Entity->Name : std::string()),
                WriteMatrixJson(s_Spatial->GetObjectToWorldMatrix()),
                write_json(ReadProperty<float>(s_Place, "m_fDelay").value_or(0.f)),
                ReadEnum(s_Place, "m_AlignRotation"), s_Networks
            );
            s_First = false;
        }

        s_Found.push_back(s_Json + "]}");
    }

    return s_Found;
}

// The scenes that people act out, with the animations of each of them.
std::vector<std::string> AbsolutionScene::WriteSequences() const {
    std::vector<std::string> s_Found;

    for (const Entity* s_Scene : FindEntities("ZActorsSequence")) {
        const ZEntityRef s_Sequence = ReadReference(s_Scene->Ref, "m_pSequence");
        const Entity* s_Entity = FindEntity(s_Sequence);

        if (!s_Entity) {
            continue;
        }

        std::string s_People;

        for (const ZEntityRef s_SequenceActor : ReadEntities(s_Scene->Ref, "m_aActors")) {
            const Entity* s_Actor = FindEntity(ReadReference(s_SequenceActor, "m_pActor"));
            std::string s_Clips;

            if (!s_Actor) {
                continue;
            }

            for (const ZEntityRef s_Group : ReadEntities(s_Sequence, "m_aTracksAndGroups")) {
                if (ReadReference(s_Group, "m_targetEntity") != s_SequenceActor) {
                    continue;
                }

                for (const ZEntityRef s_Track : ReadEntities(s_Group, "m_aTracksAndGroups")) {
                    if (!s_Track.HasInterface("ZMorphemeBoneTrack")) {
                        continue;
                    }

                    for (const ZEntityRef s_Item : ReadEntities(s_Track, "m_aItems")) {
                        const std::string s_Animation = ReadResource(s_Item, "m_animationResourceID");

                        if (s_Animation.empty()) {
                            continue;
                        }

                        s_Clips += std::format(
                            R"({}{{"animation":{},"start":{},"duration":{},"isUpperBody":{},"loop":{}}})",
                            s_Clips.empty() ? "" : ",", write_json(s_Animation), ReadSeconds(s_Item, "m_startTime"),
                            ReadSeconds(s_Item, "m_duration"),
                            write_json(ReadProperty<bool>(s_Track, "m_bUpperBody").value_or(false)),
                            write_json(ReadProperty<bool>(s_Item, "m_bLoop").value_or(false))
                        );
                    }
                }
            }

            if (!s_Clips.empty()) {
                s_People += std::format(
                    R"({}{{"actor":{},"clips":[{}]}})", s_People.empty() ? "" : ",", write_json(EntityId(*s_Actor)),
                    s_Clips
                );
            }
        }

        const Entity* s_Folder = FindEntity(s_Scene->LogicalParent);
        s_Found.push_back(std::format(
            R"({{"id":{},"name":{},"folder":{},"loopCount":{},"actors":[{}]}})", write_json(EntityId(*s_Entity)),
            write_json(s_Entity->Name), write_json(s_Folder ? s_Folder->Name : std::string()),
            ReadProperty<int32_t>(s_Sequence, "m_nLoopCount").value_or(1), s_People
        ));
    }

    return s_Found;
}

std::vector<std::string> AbsolutionScene::WriteRooms() const {
    std::vector<std::string> s_Rooms;

    for (const Entity* s_Entity : FindEntities("ZRoomEntity")) {
        const auto s_Min = ReadProperty<SVector3>(s_Entity->Ref, "m_vRoomMin");
        const auto s_Max = ReadProperty<SVector3>(s_Entity->Ref, "m_vRoomMax");

        if (!s_Min || !s_Max || !s_Entity->Ref.QueryInterfacePtr<ZSpatialEntity>()) {
            continue;
        }

        const auto s_IsOutside = ReadProperty<bool>(s_Entity->Ref, "m_bOutside");

        s_Rooms.push_back(
            "{" + WriteIdentityJson(EntityId(*s_Entity), s_Entity->Name, s_Entity->Ref) +
            (s_IsOutside ? R"("isOutside":)" + write_json(*s_IsOutside) + "," : std::string()) +
            R"("roomExtentMin":{"type":"SVector3","data":)" + WriteVector3Json(*s_Min) +
            R"(},"roomExtentMax":{"type":"SVector3","data":)" + WriteVector3Json(*s_Max) + "}}"
        );
    }

    return s_Rooms;
}

// The pathfinding boxes (ZPFBoxEntity) that shape the navmesh: those that include or exclude collision, and the regions
// whose area gets the box's region mask (ERegionMask), which SetPathRegionCost entities change the path cost of. Boxes
// that create collision or that the navmesh ignores are left out, as NavKit has no use for them.
std::vector<std::string> AbsolutionScene::WritePathfinderBoxes() const {
    // EPathFinderBoxType, by value, as HITMAN 3 names them.
    constexpr std::array<const char*, 5> c_BoxTypes = {
        "PFBT_INCLUDE_MESH_COLLISION", "PFBT_EXCLUDE_MESH_COLLISION", "", "PFBT_REGION", ""
    };
    std::vector<std::string> s_Boxes;

    for (const Entity* s_Entity : FindEntities("ZPFBoxEntity")) {
        const auto s_Size = ReadProperty<SVector3>(s_Entity->Ref, "m_vGlobalSize");
        const int32_t s_Type = ReadProperty<int32_t>(s_Entity->Ref, "m_eType").value_or(3);

        if (!s_Size || !s_Entity->Ref.QueryInterfacePtr<ZSpatialEntity>() || s_Type < 0 ||
            static_cast<size_t>(s_Type) >= c_BoxTypes.size() || !*c_BoxTypes[s_Type]) {
            continue;
        }

        std::string s_Mask;

        if (s_Type == 3) {
            s_Mask = R"(,"regionMask":)" +
                write_json(static_cast<uint32_t>(ReadProperty<int32_t>(s_Entity->Ref, "m_eRegionMask").value_or(1)));
        }

        s_Boxes.push_back(
            "{" + WriteIdentityJson(EntityId(*s_Entity), s_Entity->Name, s_Entity->Ref) +
            R"("type":{"type":"EPathFinderBoxType","data":)" + write_json(std::string(c_BoxTypes[s_Type])) +
            R"(},"scale":{"type":"SVector3","data":)" + WriteVector3Json(*s_Size) + "}" + s_Mask + "}"
        );
    }

    return s_Boxes;
}

// The boxes that add to a room (ZRoomIncludeEntity) or cut from it (ZRoomExcludeEntity), each a child of its room.
std::vector<std::string> AbsolutionScene::WriteRoomVolumes() const {
    const Rooms s_Rooms = FindRooms();
    std::vector<std::string> s_Volumes;

    for (const bool s_IsInclude : {true, false}) {
        for (const Entity* s_Entity : FindEntities(s_IsInclude ? "ZRoomIncludeEntity" : "ZRoomExcludeEntity")) {
            const auto s_Size = ReadProperty<SVector3>(s_Entity->Ref, "m_vGlobalSize");

            if (!s_Size || !s_Entity->Ref.QueryInterfacePtr<ZSpatialEntity>()) {
                continue;
            }

            const Entity* s_Room = s_Rooms.FindAround(s_Entity->Ref);

            if (!s_Room) {
                continue;
            }

            s_Volumes.push_back(
                "{" + WriteIdentityJson(EntityId(*s_Entity), s_Entity->Name, s_Entity->Ref) + R"("room":)" +
                write_json(EntityId(*s_Room)) + R"(,"isInclude":)" + write_json(s_IsInclude) + R"(,"size":)" +
                WriteVector3Json(*s_Size) + "}"
            );
        }
    }

    return s_Volumes;
}

std::vector<std::string> AbsolutionScene::WriteGates() const {
    const Rooms s_Rooms = FindRooms();
    std::vector<std::string> s_Gates;

    for (const Entity* s_Entity : FindEntities("ZGateEntity")) {
        auto* s_Spatial = s_Entity->Ref.QueryInterfacePtr<ZSpatialEntity>();

        if (!s_Spatial) {
            continue;
        }

        const float4 s_Center = s_Spatial->GetLocalCenter();
        const float4 s_HalfSize = s_Spatial->GetLocalHalfSize();
        std::ostringstream s_Stream;
        s_Stream << "{" << WriteIdentityJson(EntityId(*s_Entity), s_Entity->Name, s_Entity->Ref) << R"("bboxCenter":)"
            << WriteVector3Json(SVector3(s_Center.x, s_Center.y, s_Center.z)) << R"(,"bboxHalfSize":)"
            << WriteVector3Json(SVector3(s_HalfSize.x, s_HalfSize.y, s_HalfSize.z));

        for (const std::string s_Side : {"Left", "Right"}) {
            if (const auto s_Room = ReadProperty<ZEntityRef>(s_Entity->Ref, "m_Room" + s_Side)) {
                if (const Entity* s_RoomEntity = s_Rooms.Find(*s_Room)) {
                    s_Stream << ",\"room" << s_Side << "\":" << write_json(EntityId(*s_RoomEntity));
                }
            }

            if (const auto s_Angles = ReadProperty<SVector2>(s_Entity->Ref, "m_v" + s_Side + "FadeAngles")) {
                s_Stream << ",\"fadeAngles" << s_Side << R"(":{"x":)" << write_json(s_Angles->x) << R"(,"y":)"
                    << write_json(s_Angles->y) << "}";
            }

            if (const auto s_Length = ReadProperty<float>(s_Entity->Ref, "m_f" + s_Side + "FadeLength")) {
                s_Stream << ",\"fadeLength" << s_Side << "\":" << write_json(*s_Length);
            }

            if (const auto s_Start = ReadProperty<float>(s_Entity->Ref, "m_f" + s_Side + "FadeStart")) {
                s_Stream << ",\"fadeStart" << s_Side << "\":" << write_json(*s_Start);
            }
        }

        if (const auto s_DisableCulling = ReadProperty<bool>(s_Entity->Ref, "m_bDisableCulling")) {
            s_Stream << R"(,"disableCulling":)" << write_json(*s_DisableCulling);
        }

        s_Stream << "}";
        s_Gates.push_back(s_Stream.str());
    }

    return s_Gates;
}

// The crowds as HITMAN 3's are sent, as both games' crowds have the same properties, but for the size of the crowd, the
// share of it that stands still and its actors, which HITMAN 3's crowds have elsewhere.
AbsolutionScene::Crowds AbsolutionScene::WriteCrowds() const {
    Crowds s_Result;
    std::unordered_map<ZEntityType**, const Entity*> s_EntitiesByRef;

    for (const auto& s_Entity : m_Entities) {
        s_EntitiesByRef.emplace(s_Entity.Ref.m_pEntityTypePtrPtr, &s_Entity);
    }

    const auto s_IdOf = [&](const ZEntityRef p_Entity) {
        const auto s_Entity = s_EntitiesByRef.find(p_Entity.m_pEntityTypePtrPtr);
        return s_Entity == s_EntitiesByRef.end() ? std::string() : EntityId(*s_Entity->second);
    };

    const auto s_NameOf = [&](const ZEntityRef p_Entity) {
        const auto s_Entity = s_EntitiesByRef.find(p_Entity.m_pEntityTypePtrPtr);
        return s_Entity == s_EntitiesByRef.end() ? std::string() : s_Entity->second->Name;
    };

    // A box as its entity with its size as the scale, or empty when the entity is not a box.
    const auto s_WriteBox = [&](const ZEntityRef p_Box) -> std::string {
        if (!p_Box.m_pEntityTypePtrPtr || !p_Box.QueryInterfacePtr<ZSpatialEntity>()) {
            return {};
        }

        const auto s_Size = ReadProperty<SVector3>(p_Box, "m_vGlobalSize");

        if (!s_Size) {
            return {};
        }

        const auto s_Transform = WorldTransform(p_Box);
        const auto& s_Quat = s_Transform.m_Quaternion.m;
        return WriteEntityJson(
            s_IdOf(p_Box), s_NameOf(p_Box), s_Transform.m_Position,
            SVector4(s_Quat.x, s_Quat.y, s_Quat.z, s_Quat.w), *s_Size
        );
    };

    const auto s_WriteSphere = [&](const ZEntityRef p_Sphere) -> std::string {
        const auto s_Radius = p_Sphere.m_pEntityTypePtrPtr && p_Sphere.QueryInterfacePtr<ZSpatialEntity>()
            ? ReadProperty<float>(p_Sphere, "m_fRadius")
            : std::nullopt;

        return s_Radius ? "{" + WriteIdentityJson(s_IdOf(p_Sphere), s_NameOf(p_Sphere), p_Sphere) +
                R"("radius":{"type":"float32","data":)" + write_json(*s_Radius) + "}}"
                        : std::string();
    };

    // A list of volumes as the indices of those volumes in the scene's list of them, which gets those it doesn't have.
    const auto s_WriteIndices = [](const ZEntityRef p_Crowd, const std::string_view p_Property, const auto& p_Write,
                                    std::vector<std::string>& p_Volumes) {
        std::string s_Indices;
        const auto* s_List = ReadEntityList(p_Crowd, p_Property);

        for (uint32_t i = 0; s_List && i < s_List->Size(); ++i) {
            const std::string s_Volume = p_Write((*s_List)[i].m_entityRef);

            if (s_Volume.empty()) {
                continue;
            }

            const auto s_Found = std::ranges::find(p_Volumes, s_Volume);
            s_Indices += (s_Indices.empty() ? "" : ",") + std::to_string(s_Found - p_Volumes.begin());

            if (s_Found == p_Volumes.end()) {
                p_Volumes.push_back(s_Volume);
            }
        }

        return "[" + s_Indices + "]";
    };

    // TeleportActionType and ECrowdFlowCandidates have the values they have in HITMAN 3.
    constexpr std::array c_TeleportActions = {"STAY", "TELEPORT", "LEAVE_CROWD"};
    constexpr std::array c_FlowCandidates = {"NONE", "EVERYONE", "SPAWNED_ON_FLOW"};

    const auto s_WriteEnum = [](const ZEntityRef p_Entity, const std::string_view p_Property, const auto& p_Names) {
        const int32_t s_Value = ReadProperty<int32_t>(p_Entity, p_Property).value_or(0);
        return write_json(p_Names[s_Value >= 0 && static_cast<size_t>(s_Value) < p_Names.size() ? s_Value : 0]);
    };

    for (const Entity* s_Entity : FindEntities("ZCrowdEntity")) {
        const ZEntityRef s_Crowd = s_Entity->Ref;
        const auto* s_Spatial = s_Crowd.QueryInterfacePtr<ZSpatialEntity>();
        const auto s_Size = ReadProperty<SVector3>(s_Crowd, "m_vGlobalSize");

        if (!s_Spatial || !s_Size) {
            Logger::Warn("[NavKitSDKMod] Crowd '{}' has no place or size, skipping it.", s_Entity->Name);
            continue;
        }

        std::ostringstream s_Stream;
        s_Stream << R"({"id":)" << write_json(EntityId(*s_Entity)) << R"(,"name":)" << write_json(s_Entity->Name)
            << R"(,"transform":)" << WriteMatrixJson(s_Spatial->GetObjectToWorldMatrix()) << R"(,"globalSize":)"
            << WriteVector3Json(*s_Size) << R"(,"cellSize":)"
            << write_json(ReadProperty<float>(s_Crowd, "m_nGridCellSize").value_or(0.45f))
            << R"(,"navMeshShrink":0.0,"generatorOffset":)"
            << write_json(ReadProperty<float>(s_Crowd, "m_nGridGeneratorOffset").value_or(0.25f))
            << R"(,"smoothenExitFlows":)"
            << write_json(ReadProperty<bool>(s_Crowd, "m_bSmoothenExitFlows").value_or(true)) << R"(,"flowCandidates":)"
            << s_WriteEnum(s_Crowd, "m_eFlowCandidates", c_FlowCandidates);

        if (const auto s_CrowdSize = ReadProperty<uint32_t>(s_Crowd, "m_nCrowdSize")) {
            s_Stream << R"(,"crowdSize":)" << write_json(*s_CrowdSize);
        }

        if (const auto s_IdleRate = ReadProperty<float>(s_Crowd, "m_nCrowdIdleRate")) {
            s_Stream << R"(,"idleRate":)" << write_json(*s_IdleRate);
        }

        for (const auto& [s_Key, s_Property] : {
                 std::pair {"exclusionBoxes", "m_aCrowdExclusionBoxes"}, {"panicOnlyBoxes", "m_aCrowdPanicOnlyBoxes"},
                 {"flowBoxes", "m_aFlowBoxes"}, {"flowBoxesTwoWay", "m_aFlowBoxesTwoWay"}
             }) {
            s_Stream << ",\"" << s_Key << "\":" << s_WriteIndices(s_Crowd, s_Property, s_WriteBox, s_Result.VolumeBoxes);
        }

        s_Stream << R"(,"exclusionSpheres":)"
            << s_WriteIndices(s_Crowd, "m_aCrowdExclusionSpheres", s_WriteSphere, s_Result.VolumeSpheres)
            << R"(,"inclusionBoxes":[],"exclusionShapes":[],"inclusionShapes":[],"panicOnlyShapes":[],"splineFlows":[])"
            << R"(,"teleports":[)";
        bool s_First = true;
        const auto* s_Teleports = ReadEntityList(s_Crowd, "m_aCrowdTeleports");

        for (uint32_t i = 0; s_Teleports && i < s_Teleports->Size(); ++i) {
            const ZEntityRef s_Teleport = (*s_Teleports)[i].m_entityRef;

            if (!s_Teleport.m_pEntityTypePtrPtr) {
                continue;
            }

            s_Stream << (s_First ? "" : ",") << R"({"id":)" << write_json(s_IdOf(s_Teleport)) << R"(,"name":)"
                << write_json(s_NameOf(s_Teleport));

            for (const auto& [s_Key, s_Property] :
                 {std::pair {"exitZone", "m_rExitZone"}, {"enterZone", "m_rEnterZone"}}) {
                const auto s_Zone = ReadProperty<TEntityRef<ZEntityImpl>>(s_Teleport, s_Property);
                const std::string s_Box = s_Zone ? s_WriteBox(s_Zone->m_entityRef) : std::string();
                s_Stream << ",\"" << s_Key << "\":" << (s_Box.empty() ? "null" : s_Box);
            }

            s_Stream << R"(,"exitActionAmbient":)"
                << s_WriteEnum(s_Teleport, "m_eExitActionAmbient", c_TeleportActions) << R"(,"exitActionScared":)"
                << s_WriteEnum(s_Teleport, "m_eExitActionScared", c_TeleportActions) << "}";
            s_First = false;
        }

        s_Stream << R"(],"groupBoxes":[)";
        s_First = true;
        const auto* s_Groups = ReadEntityList(s_Crowd, "m_aCrowdGroupBoxes");

        for (uint32_t i = 0; s_Groups && i < s_Groups->Size(); ++i) {
            const ZEntityRef s_Group = (*s_Groups)[i].m_entityRef;
            std::string s_Box = s_WriteBox(s_Group);

            if (s_Box.empty()) {
                continue;
            }

            s_Box.pop_back();
            s_Stream << (s_First ? "" : ",") << s_Box << R"(,"groupSize":{"type":"uint32","data":)"
                << write_json(ReadProperty<uint32_t>(s_Group, "m_nGroupSize").value_or(0)) << "}}";
            s_First = false;
        }

        s_Stream << R"(],"actorTemplates":[)";
        s_First = true;
        const auto* s_Actors = ReadEntityList(s_Crowd, "m_aActorTemplates");

        for (uint32_t i = 0; s_Actors && i < s_Actors->Size(); ++i) {
            const ZEntityRef s_Actor = (*s_Actors)[i].m_entityRef;

            if (!s_Actor.m_pEntityTypePtrPtr) {
                continue;
            }

            s_Stream << (s_First ? "" : ",") << R"({"id":)" << write_json(s_IdOf(s_Actor)) << R"(,"name":)"
                << write_json(s_NameOf(s_Actor)) << R"(,"isMale":)"
                << write_json(ReadProperty<bool>(s_Actor, "m_bIsMale").value_or(true)) << "}";
            s_First = false;
        }

        s_Stream << "]}";
        s_Result.Crowds.push_back(s_Stream.str());
    }

    return s_Result;
}

std::string AbsolutionScene::WriteEntityJson(
    const std::string& p_Id, const std::string& p_Name, const SVector3& p_Position, const SVector4& p_Rotation,
    const SVector3& p_Scale
) {
    std::ostringstream s_Stream;
    s_Stream << "{" << write_json("id") << ":" << write_json(p_Id) << ",";
    s_Stream << write_json("name") << ":" << write_json(p_Name) << ",";
    s_Stream << write_json("position") << ":{" << write_json("x") << ":" << write_json(p_Position.x) << ","
        << write_json("y") << ":" << write_json(p_Position.y) << "," << write_json("z") << ":"
        << write_json(p_Position.z) << "},";
    s_Stream << write_json("rotation") << ":{" << write_json("x") << ":" << write_json(p_Rotation.x) << ","
        << write_json("y") << ":" << write_json(p_Rotation.y) << "," << write_json("z") << ":"
        << write_json(p_Rotation.z) << "," << write_json("w") << ":" << write_json(p_Rotation.w) << "},";
    s_Stream << write_json("scale") << ":{" << write_json("type") << ":" << write_json("SVector3") << ","
        << write_json("data") << ":{" << write_json("x") << ":" << write_json(p_Scale.x) << "," << write_json("y")
        << ":" << write_json(p_Scale.y) << "," << write_json("z") << ":" << write_json(p_Scale.z) << "}}";
    s_Stream << "}";
    return s_Stream.str();
}

void AbsolutionScene::Send(
    const bool p_OnlyCollidableMeshes, const std::vector<std::string>& p_SeedPoints, const INavKitGame::SendFn& p_Send
) const {
    const auto s_Meshes = FindMeshes();
    size_t s_CollidableCount = 0;

    for (const auto& s_Mesh : s_Meshes) {
        s_CollidableCount += s_Mesh.IsCollidable ? 1 : 0;
    }

    // Which geometry has collision is read from the aspects of its entity. If none was found, that reading does not
    // work for this scene, and all of the geometry is better than none.
    const bool s_FilterCollidable = p_OnlyCollidableMeshes && s_CollidableCount > 0;

    if (p_OnlyCollidableMeshes && s_CollidableCount == 0 && !s_Meshes.empty()) {
        Logger::Warn("[NavKitSDKMod] Found no geometry with collision, so sending all {} meshes.", s_Meshes.size());
    }

    Logger::Info(
        "[NavKitSDKMod] Sending {} of {} meshes ({} with collision).",
        s_FilterCollidable ? s_CollidableCount : s_Meshes.size(), s_Meshes.size(), s_CollidableCount
    );

    p_Send(std::string(R"({"version":1,"game":)") + write_json(c_NavKitGameId) + R"(,"meshes":[)");

    const Rooms s_Rooms = FindRooms();
    const Usables s_Usables = FindUsables(s_Rooms);
    const std::unordered_set<size_t> s_Carried = FindCarried(s_Meshes, s_Rooms);
    constexpr size_t c_BatchSize = 500;
    std::ostringstream s_Batch;
    size_t s_InBatch = 0;
    bool s_AnySent = false;

    const auto s_Flush = [&] {
        if (s_InBatch == 0) {
            return;
        }

        if (s_AnySent) {
            p_Send(",");
        }

        p_Send(s_Batch.str());
        s_Batch.str({});
        s_Batch.clear();
        s_InBatch = 0;
        s_AnySent = true;
    };

    for (size_t i = 0; i < s_Meshes.size(); ++i) {
        const auto& s_Mesh = s_Meshes[i];

        if (s_FilterCollidable && !s_Mesh.IsCollidable) {
            continue;
        }

        const auto& s_Entity = m_Entities[s_Mesh.EntityIndex];

        if (s_InBatch > 0) {
            s_Batch << ",";
        }

        // Absolution has no ALOC collision resources: the physics aspect of a mesh makes its collision from the PRIM.
        s_Batch << "{" << write_json("alocHash") << ":" << write_json("") << ",";

        if (s_CollidableCount > 0) {
            s_Batch << write_json("hasCollision") << ":" << write_json(s_Mesh.IsCollidable) << ",";
        }

        s_Batch << write_json("primHash") << ":" << write_json(s_Mesh.PrimResource) << ",";
        // Named as HITMAN 3's are, with the ID at the end.
        const Entity* s_Room = s_Rooms.FindAround(s_Entity.Ref);
        s_Batch << write_json("roomName") << ":"
            << write_json(s_Room ? std::format("{} ({})", s_Room->Name, EntityId(*s_Room)) : std::string()) << ",";
        s_Batch << write_json("roomFolderName") << ":" << write_json("") << ",";
        s_Batch << write_json("isWater") << ":false,";
        // Where the mesh is in the entity tree, which is the same whichever part of the mission is loaded. Its ID is not
        // enough to know it by, as a template can be in the scene many times.
        s_Batch << write_json("treeIndex") << ":" << write_json(static_cast<uint32_t>(s_Mesh.EntityIndex)) << ",";

        if (!s_Mesh.IsVisible) {
            s_Batch << write_json("visible") << ":false,";
        }

        if (s_Carried.contains(i)) {
            s_Batch << write_json("carried") << ":true,";
        }

        if (const Usables::Part* s_Part = s_Usables.Find(s_Entity.Ref, s_Rooms)) {
            s_Batch << write_json("usable") << ":" << write_json(static_cast<uint32_t>(s_Part->Usable)) << ",";

            if (s_Part->Leaf > 0) {
                s_Batch << write_json("leaf") << ":" << write_json(s_Part->Leaf) << ",";
            }
        }

        s_Batch << write_json("entity") << ":"
            << WriteEntityJson(EntityId(s_Entity), s_Entity.Name, s_Mesh.Position, s_Mesh.Rotation, s_Mesh.Scale);
        s_Batch << "}";

        if (++s_InBatch == c_BatchSize) {
            s_Flush();
        }
    }

    s_Flush();

    const std::vector<std::string> s_PfBoxes = WritePathfinderBoxes();
    p_Send("],\"pfBoxes\":[");

    for (size_t i = 0; i < s_PfBoxes.size(); ++i) {
        p_Send(i == 0 ? s_PfBoxes[i] : "," + s_PfBoxes[i]);
    }

    p_Send("],\"pfSeedPoints\":[");

    for (size_t i = 0; i < p_SeedPoints.size(); ++i) {
        p_Send(i == 0 ? p_SeedPoints[i] : "," + p_SeedPoints[i]);
    }

    const auto s_SendList = [&](const std::string& p_Key, const std::vector<std::string>& p_Items) {
        p_Send(std::format("],\"{}\":[", p_Key));

        for (size_t i = 0; i < p_Items.size(); ++i) {
            p_Send(i == 0 ? p_Items[i] : "," + p_Items[i]);
        }
    };

    s_SendList("gates", WriteGates());
    s_SendList("rooms", WriteRooms());
    s_SendList("roomVolumes", WriteRoomVolumes());
    s_SendList("lights", WriteLights());
    s_SendList("postfilters", WritePostfilters());
    s_SendList("globalLights", WriteGlobalLights());
    s_SendList("fogBoxes", WriteFogBoxes());
    s_SendList("actors", WriteActors());
    s_SendList("behaviors", WriteBehaviors());
    s_SendList("sequences", WriteSequences());
    s_SendList("exits", WriteExits());
    s_SendList("usables", s_Usables.Json);

    const Crowds s_Crowds = WriteCrowds();
    s_SendList("volumeBoxes", s_Crowds.VolumeBoxes);
    s_SendList("volumeSpheres", s_Crowds.VolumeSpheres);
    s_SendList("crowds", s_Crowds.Crowds);

    // The sections of HITMAN 3's scene that Absolution has no entities for, so the scene has the same shape.
    for (const char* s_Key : {
             "aiAreaWorld", "aiArea",
             "volumeShapes", "mapSpaceConfigs", "uiControls", "scatters", "voxelSpaces", "backdrops", "decorations",
             "matis", "primMatis"
         }) {
        p_Send(std::format("],\"{}\":[", s_Key));
    }

    p_Send("]}");
}

const AbsolutionScene::Entity* AbsolutionScene::FindEntity(const ZEntityRef p_Entity) const {
    if (!p_Entity.m_pEntityTypePtrPtr) {
        return nullptr;
    }

    for (const auto& s_Entity : m_Entities) {
        if (s_Entity.Ref == p_Entity) {
            return &s_Entity;
        }
    }

    return nullptr;
}

std::string AbsolutionScene::WriteMissionParts() const {
    std::ostringstream s_Json;
    s_Json << "[";
    int s_Index = 0;

    for (const Entity* s_Manager : FindEntities("ZCheckPointManagerEntity")) {
        const auto* s_CheckPoints = ReadEntityList(s_Manager->Ref, "m_aCheckPoints");

        for (uint32_t i = 0; s_CheckPoints && i < s_CheckPoints->Size(); ++i, ++s_Index) {
            const ZEntityRef s_CheckPoint = (*s_CheckPoints)[i].m_entityRef;

            if (!s_CheckPoint.m_pEntityTypePtrPtr) {
                continue;
            }

            const Entity* s_Entity = FindEntity(s_CheckPoint);
            s_Json << (s_Json.tellp() > 1 ? "," : "") << "{";
            s_Json << write_json("part") << ":" << write_json(s_Index) << ",";
            s_Json << write_json("name") << ":" << write_json(s_Entity ? s_Entity->Name : std::string()) << ",";
            s_Json << write_json("sections") << ":[";

            // The streaming state that the checkpoint needs lists the sections, its streaming roots.
            if (const auto s_State = ReadProperty<TEntityRef<ZEntityImpl>>(s_CheckPoint, "m_pRequiredStreamingState");
                s_State && s_State->m_entityRef.m_pEntityTypePtrPtr) {
                const auto* s_Roots = ReadEntityList(s_State->m_entityRef, "m_StreamingRoots");

                for (uint32_t j = 0; s_Roots && j < s_Roots->Size(); ++j) {
                    const Entity* s_Root = FindEntity((*s_Roots)[j].m_entityRef);
                    s_Json << (j > 0 ? "," : "")
                        << write_json(s_Root ? std::format("{} ({})", s_Root->Name, EntityId(*s_Root)) : std::string());
                }
            }

            s_Json << "]," << write_json("seedPoints") << ":[";
            const auto* s_JumpPoints = ReadEntityList(s_CheckPoint, c_CheckPointJumpPointsProperty);
            bool s_First = true;

            for (uint32_t j = 0; s_JumpPoints && j < s_JumpPoints->Size(); ++j) {
                const ZEntityRef s_JumpPoint = (*s_JumpPoints)[j].m_entityRef;
                const auto s_Spatial = s_JumpPoint.QueryInterfacePtr<ZSpatialEntity>();

                if (!s_Spatial) {
                    continue;
                }

                const Entity* s_Named = FindEntity(s_JumpPoint);
                const auto s_Transform = s_Spatial->GetObjectToWorldMatrix().Decompose();
                const auto& s_Quat = s_Transform.m_Quaternion.m;
                s_Json << (s_First ? "" : ",") << WriteEntityJson(
                    s_Named ? EntityId(*s_Named) : "", s_Named ? s_Named->Name : "Jump point", s_Transform.m_Position,
                    SVector4(s_Quat.x, s_Quat.y, s_Quat.z, s_Quat.w), SVector3(1, 1, 1)
                );
                s_First = false;
            }

            s_Json << "]}";
        }
    }

    s_Json << "]";
    return s_Json.str();
}

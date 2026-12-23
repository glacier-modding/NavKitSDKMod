#include "NavKitSDKMod.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <optional>
#include <queue>
#include <ranges>

#include "ResourceLib.h"

namespace {
    // Reads a copy of the property's value.
    template <typename T>
    std::optional<T> ReadPropertyValue(ZEntityRef p_Entity, const SPropertyData* p_Property) {
        const auto* s_PropertyInfo = p_Property->GetPropertyInfo();
        const auto s_PropertyAddress = reinterpret_cast<uintptr_t>(p_Entity.m_pObj) + p_Property->m_nPropertyOffset;
        const auto* s_TypeInfo = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo();

        auto* s_Data = (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->AllocateAligned(
            s_TypeInfo->m_nTypeSize, s_TypeInfo->m_nTypeAlignment
        );

        if (s_PropertyInfo->m_propertyInfo.m_Flags & E_HAS_GETTER_SETTER) {
            s_PropertyInfo->m_propertyInfo.m_PropertyGetter(
                reinterpret_cast<void*>(s_PropertyAddress), s_Data, s_PropertyInfo->m_propertyInfo.m_nExtraData
            );
        }
        else {
            s_TypeInfo->m_pTypeFunctions->placementCopyConstruct(s_Data, reinterpret_cast<void*>(s_PropertyAddress));
        }

        std::optional<T> s_Value = *static_cast<T*>(s_Data);

        s_TypeInfo->m_pTypeFunctions->destruct(s_Data);
        (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->Free(s_Data);

        return s_Value;
    }
}

std::string NavKitSDKMod::GetCollisionHash(ZEntityRef p_SelectedEntity) {
    if (const auto s_EntityType = p_SelectedEntity->GetType(); s_EntityType && s_EntityType->m_pPropertyData) {
        for (uint32_t i = 0; i < s_EntityType->m_pPropertyData->size(); ++i) {
            const SPropertyData* s_Property = &(*s_EntityType->m_pPropertyData)[i];
            const auto* s_PropertyInfo = s_Property->GetPropertyInfo();

            if (!s_PropertyInfo || !s_PropertyInfo->m_propertyInfo.m_Type)
                continue;

            const auto s_PropertyAddress =
                reinterpret_cast<uintptr_t>(p_SelectedEntity.m_pObj) + s_Property->m_nPropertyOffset;
            const uint16_t s_TypeSize = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeSize;
            const uint16_t s_TypeAlignment = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeAlignment;

            if (s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsResource() ||
                s_PropertyInfo->m_nPropertyID != s_Property->m_nPropertyID) {
                // Some properties don't have a name for some reason. Try to find using RL.
                if (const auto [s_data, s_size] =
                    RL_GetPropertyName(s_Property->m_nPropertyID); s_size > 0) {
                    if (const auto s_COLLISION_RESOURCE_ID_PROPERTY_NAME = "m_CollisionResourceID"; std::string(
                        s_data, s_size
                    ) != s_COLLISION_RESOURCE_ID_PROPERTY_NAME) {
                        continue;
                    }
                    // Get the value of the property.
                    auto* s_Data = (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->AllocateAligned(
                        s_TypeSize, s_TypeAlignment
                    );

                    if (s_PropertyInfo->m_propertyInfo.m_Flags & E_HAS_GETTER_SETTER) {
                        s_PropertyInfo->m_propertyInfo.m_PropertyGetter(
                            reinterpret_cast<void*>(s_PropertyAddress),
                            s_Data,
                            s_PropertyInfo->m_propertyInfo.m_nExtraData
                        );
                    }
                    else {
                        s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->placementCopyConstruct(
                            s_Data,
                            reinterpret_cast<void*>(s_PropertyAddress)
                        );
                    }
                    const auto* s_Resource = static_cast<ZResourcePtr*>(s_Data);
                    std::string s_ResourceName = "null";

                    if (s_Resource && NK_RESOURCE_INDEX(*s_Resource).val >= 0) {
                        s_ResourceName = fmt::format(
                            "{:08X}{:08X}", s_Resource->GetResourceInfo().rid.m_IDHigh,
                            s_Resource->GetResourceInfo().rid.m_IDLow
                        );
                    }

                    s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
                    (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->Free(s_Data);

                    if (std::strcmp(s_ResourceName.c_str(), "") != 0 && s_ResourceName.c_str() != nullptr &&
                        std::strcmp(s_ResourceName.c_str(), "null") != 0) {
                        return s_ResourceName;
                    }
                }
            }
        }
    }
    return "";
}

Quat NavKitSDKMod::GetQuatFromProperty(ZEntityRef p_Entity) {
    const std::string s_TransformPropertyName = "m_mTransform";
    const auto s_EntityType = p_Entity->GetType();

    for (uint32_t i = 0; i < s_EntityType->m_pPropertyData->size(); ++i) {
        const SPropertyData* s_Property = &(*s_EntityType->m_pPropertyData)[i];

        if (const auto* s_PropertyInfo = s_Property->GetPropertyInfo();
            s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsResource() ||
            s_PropertyInfo->m_nPropertyID != s_Property->m_nPropertyID) {
            // Some properties don't have a name for some reason. Try to find using RL.

            if (const auto [s_data, s_size] =
                RL_GetPropertyName(s_Property->m_nPropertyID); s_size > 0) {
                if (auto s_PropertyNameView = std::string_view(s_data, s_size);
                    s_PropertyNameView == s_TransformPropertyName) {
                    if (auto s_Data43 = ReadPropertyValue<SMatrix43>(p_Entity, s_Property)) {
                        auto s_Data = SMatrix(*s_Data43);
                        const auto s_Decomposed = s_Data.Decompose();
                        const auto s_Quat = s_Decomposed.Quaternion;
                        return s_Quat;
                    }
                }
            }
        }
        else if (s_PropertyInfo->m_pszPropertyName && s_PropertyInfo->m_pszPropertyName == s_TransformPropertyName) {
            if (auto s_Data43 = ReadPropertyValue<SMatrix43>(p_Entity, s_Property)) {
                auto s_Data = SMatrix(*s_Data43);
                const auto s_Decomposed = s_Data.Decompose();
                const auto s_Quat = s_Decomposed.Quaternion;
                return s_Quat;
            }
        }
    }

    return {};
}

Quat NavKitSDKMod::GetWorldQuat(const ZEntityRef p_Entity) {
    // The rotation of the world matrix the game draws the entity with, which the position NavKit gets comes from too.
    // Multiplying the m_mTransform of the entity and its m_eidParent ancestors misses what places an entity other than
    // its parent: a mesh on a ZBoneAttachAspect follows a bone of its animated parent, such as the buses of a cutscene.
    if (const auto* s_Spatial = p_Entity.QueryInterface<ZSpatialEntity>()) {
        return s_Spatial->GetObjectToWorldMatrix().Decompose().Quaternion;
    }

    return GetParentQuat(p_Entity) * GetQuatFromProperty(p_Entity);
}

Quat NavKitSDKMod::GetParentQuat(const ZEntityRef p_Entity) {
    const auto* s_Entity = p_Entity.QueryInterface<ZSpatialEntity>();

    if (!s_Entity) {
        return {};
    }

    std::vector<Quat> s_ParentQuats;

    while (s_Entity->m_eidParent != NULL) {
        const TEntityRef<ZSpatialEntity> s_EidParent = s_Entity->m_eidParent;

        if (s_Entity == s_EidParent.m_pInterfaceRef) {
            throw std::runtime_error("Circular reference found!");
        }

        s_Entity = s_EidParent.m_pInterfaceRef;
        s_ParentQuats.push_back(GetQuatFromProperty(s_EidParent.m_entityRef));
    }

    if (s_ParentQuats.empty()) {
        return {};
    }

    std::ranges::reverse(s_ParentQuats);
    auto s_QuatIter = s_ParentQuats.begin();
    Quat s_Quat = *s_QuatIter;

    while (s_QuatIter != s_ParentQuats.end()) {
        if (s_QuatIter != s_ParentQuats.begin()) {
            s_Quat = s_Quat * *s_QuatIter;
        }

        ++s_QuatIter;
    }

    return s_Quat;
}

// Needs m_EntityTreeMutex.
std::pair<std::string, std::string> NavKitSDKMod::FindRoomForEntity(
    const ZEntityRef p_Entity,
    const std::unordered_map<std::string, std::string>& p_RoomNameToFolderName
) {
    // ZEntityRef s_EntityRef = p_Entity.GetLogicalParent();
    auto s_EntityRef = p_Entity.GetProperty<TEntityRef<ZSpatialEntity>>("m_eidParent").Get().m_entityRef;

    // Climb up the parent hierarchy until we find a room entity
    while (s_EntityRef) {
        // The tree has only the scene's bricks, so a parent spawned at runtime is not in it.
        const auto s_ParentNode = m_EntityTreeMap.find(s_EntityRef);

        if (s_ParentNode == m_EntityTreeMap.end()) {
            break;
        }

        const std::string& s_EntityName = s_ParentNode->second->Name;

        if (p_RoomNameToFolderName.count(s_EntityName)) {
            return std::make_pair(s_EntityName, p_RoomNameToFolderName.at(s_EntityName));
        }

        s_EntityRef = s_EntityRef.GetProperty<TEntityRef<ZSpatialEntity>>("m_eidParent").Get().m_entityRef;
    }

    // No room has been found, either dynamic entity or non tied to a room (see Miami for ex). Default to the entity's parent.
    return std::make_pair(m_EntityTreeMap.at(p_Entity)->Parent.lock()->Name, "No_Room");
}

namespace {
    // Whether entities of this type are First Light's meshes that break into pieces, such as glass walls. They are sent
    // for its bricks only: the navmesh is built without them.
    bool IsBreakableMesh(const char* p_EntityType) {
#if defined(NAVKIT_GAME_KNT)
        return strcmp(p_EntityType, "ZLinkedEntity") == 0;
#else
        return false;
#endif
    }

    // Visible meshes at least this wide, in metres, are drawn around the level on the map.
    constexpr float c_BackdropWidth = 8.f;

    bool IsVisible(const ZEntityRef p_Entity) {
        const auto* s_Spatial = p_Entity.QueryInterface<ZSpatialEntity>();

#if defined(NAVKIT_GAME_HM3)
        return s_Spatial && s_Spatial->m_bVisible && !s_Spatial->m_bParentHidden;
#else
        // First Light's SDK does not map the visibility flags of ZSpatialEntity, so it is read from the properties of
        // the entity and its parents, which hide what is attached to them.
        if (!s_Spatial) {
            return false;
        }

        ZEntityRef s_Entity = p_Entity;

        for (int i = 0; i < 64 && s_Entity; ++i) {
            if (const auto s_Visible = s_Entity.GetProperty<bool>("m_bVisible"); !s_Visible.IsEmpty()) {
                if (const bool* s_IsVisible = s_Visible.As<bool>(); s_IsVisible && !*s_IsVisible) {
                    return false;
                }
            }

            const auto s_Parent = s_Entity.GetProperty<TEntityRef<ZSpatialEntity>>("m_eidParent");
            const auto* s_ParentRef = s_Parent.IsEmpty() ? nullptr : s_Parent.As<TEntityRef<ZSpatialEntity>>();

            if (!s_ParentRef) {
                break;
            }

            s_Entity = s_ParentRef->m_entityRef;
        }

        return true;
#endif
    }

    // Whether a visible mesh is at least c_BackdropWidth wide.
    bool IsBackdrop(const ZEntityRef p_Entity) {
        auto* s_Spatial = p_Entity.QueryInterface<ZSpatialEntity>();
        float4 s_Min, s_Max;

#if defined(NAVKIT_GAME_HM3)
        s_Spatial->CalculateBounds(s_Min, s_Max, 1, 0);
#else
        s_Spatial->CalculateBounds(s_Min, s_Max);
#endif
        const SMatrix s_Matrix = s_Spatial->GetObjectToWorldMatrix();
        const SVector3 s_Size(s_Max.x - s_Min.x, s_Max.y - s_Min.y, s_Max.z - s_Min.z);

        // The size of the box around it, along the world's axes.
        const float s_Width = std::abs(s_Matrix.XAxis.x) * s_Size.x + std::abs(s_Matrix.YAxis.x) * s_Size.y +
            std::abs(s_Matrix.ZAxis.x) * s_Size.z;
        const float s_Depth = std::abs(s_Matrix.XAxis.y) * s_Size.x + std::abs(s_Matrix.YAxis.y) * s_Size.y +
            std::abs(s_Matrix.ZAxis.y) * s_Size.z;

        // Skies are kilometres wide, and unset bounds are infinite.
        return std::max(s_Width, s_Depth) >= c_BackdropWidth && std::max(s_Width, s_Depth) < 20000.f;
    }
}

std::string NavKitSDKMod::CollectPrimMaterials(
    const ZResourceIndex p_PrimResourceIndex,
    std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
    std::map<std::string, std::vector<std::string>>& p_PrimMatis
) {
    const auto s_PrimResourceInfo =
        (*NK_GLOBALS()->ResourceContainer)->m_resources[p_PrimResourceIndex.val];
    const auto s_PrimResourceId = s_PrimResourceInfo.rid.GetID();
    std::string s_PrimHash{ std::format("{:016X}", s_PrimResourceId) };

    TArray<uint8_t> s_Flags;
    TArray<ZResourceIndex> s_Indices;
    std::vector<std::string> s_MatiTextures;
    NK_FUNCTIONS()->ZResourceContainer_GetResourceReferences->Call(
        *NK_GLOBALS()->ResourceContainer, p_PrimResourceIndex, s_Indices, s_Flags
    );
    std::vector<std::string> s_PrimMatis;

    for (auto s_MatiResourceIndex : s_Indices) {
        if (s_MatiResourceIndex.val == -1) {
            s_PrimMatis.push_back("");
            continue;
        }

        // A character's PRIM refers to more than its materials. The others keep their places, as the meshes' material
        // indices count them.
        const auto s_ReferenceType = (*NK_GLOBALS()->ResourceContainer)->m_resources[s_MatiResourceIndex.val].resourceType;

        if (s_ReferenceType != 'MATI' && s_ReferenceType != 'ITAM') {
            s_PrimMatis.push_back("");
            continue;
        }

        const ZRuntimeResourceID s_MatiRuntimeResourceID = (*NK_GLOBALS()->ResourceContainer)->m_resources[s_MatiResourceIndex.val].rid;
        TResourcePtr<ZRenderMaterialInstance> s_MatiResource;
        NK_GLOBALS()->ResourceManager->GetResourcePtr(s_MatiResource, s_MatiRuntimeResourceID, 0);
        const auto& s_RenderMaterialInstance = s_MatiResource.GetResource();

        std::string s_MatiHash = std::format("{:016X}", s_MatiRuntimeResourceID.GetID());
        std::string s_DiffuseTexturePropertyName;
        std::string s_NormalTexturePropertyName;
        std::string s_SpecularTexturePropertyName;
        NavKitMatiTextures s_MeshMatiTextures = NavKitMatiTextures();

        if (s_RenderMaterialInstance && s_RenderMaterialInstance->m_pEffect) {
            for (const auto& s_SemanticStringPair : s_RenderMaterialInstance->m_pEffect->m_SemanticStringPairs) {
                if (s_SemanticStringPair.m_ShaderParameterName == "mapDiffuse") {
                    s_DiffuseTexturePropertyName = s_SemanticStringPair.m_MaterialPropertyName;
                }

                if (s_SemanticStringPair.m_ShaderParameterName == "mapNormal") {
                    s_NormalTexturePropertyName = s_SemanticStringPair.m_MaterialPropertyName;
                }

                if (s_SemanticStringPair.m_ShaderParameterName == "mapSpecular") {
                    s_SpecularTexturePropertyName = s_SemanticStringPair.m_MaterialPropertyName;
                }
            }

            if (!s_RenderMaterialInstance->m_TextureInfo.empty()) {
                uint32_t s_NormalTextureReferenceIndex = -1;
                uint32_t s_SpecularTextureReferenceIndex = -1;
                uint32_t s_DiffuseTextureReferenceIndex = -1;
                const ZResourceContainer::SResourceInfo& s_MaterialInstanceResourceInfo = s_MatiResource.GetResourceInfo();

                for (const auto& s_TextureInfo : s_RenderMaterialInstance->m_TextureInfo) {
                    if (NK_MATI_TEXTURE_NAME(s_RenderMaterialInstance, s_TextureInfo) == s_DiffuseTexturePropertyName || NK_MATI_TEXTURE_NAME(s_RenderMaterialInstance, s_TextureInfo) == "mapTexture2D_01") {
                        s_DiffuseTextureReferenceIndex = s_TextureInfo.nResourceOffset;
                    }
                    else if (NK_MATI_TEXTURE_NAME(s_RenderMaterialInstance, s_TextureInfo) == s_NormalTexturePropertyName || NK_MATI_TEXTURE_NAME(s_RenderMaterialInstance, s_TextureInfo) == "mapTexture2DNormal_01") {
                        s_NormalTextureReferenceIndex = s_TextureInfo.nResourceOffset;
                    }
                    else if (NK_MATI_TEXTURE_NAME(s_RenderMaterialInstance, s_TextureInfo) == s_SpecularTexturePropertyName || NK_MATI_TEXTURE_NAME(s_RenderMaterialInstance, s_TextureInfo) == "mapTexture2D_03") {
                        s_SpecularTextureReferenceIndex = s_TextureInfo.nResourceOffset;
                    }
                }

                if (s_DiffuseTextureReferenceIndex != -1) {
                    const uint32_t s_DiffuseTextureResourceIndex = (*NK_GLOBALS()->ResourceContainer)->m_references[s_MaterialInstanceResourceInfo.firstReferenceIndex + s_DiffuseTextureReferenceIndex].index;
                    const ZRuntimeResourceID s_DiffuseTextureRuntimeResourceID = (*NK_GLOBALS()->ResourceContainer)->m_resources[s_DiffuseTextureResourceIndex].rid;
                    s_MeshMatiTextures.m_DiffuseTextureHash = std::format("{:016X}", s_DiffuseTextureRuntimeResourceID.GetID());
                }

                if (s_NormalTextureReferenceIndex != -1) {
                    const uint32_t s_NormalTextureResourceIndex = (*NK_GLOBALS()->ResourceContainer)->m_references[s_MaterialInstanceResourceInfo.firstReferenceIndex + s_NormalTextureReferenceIndex].index;
                    const ZRuntimeResourceID s_NormalTextureRuntimeResourceID = (*NK_GLOBALS()->ResourceContainer)->m_resources[s_NormalTextureResourceIndex].rid;
                    s_MeshMatiTextures.m_NormalTextureHash = std::format("{:016X}", s_NormalTextureRuntimeResourceID.GetID());
                }

                if (s_SpecularTextureReferenceIndex != -1) {
                    const uint32_t s_SpecularTextureResourceIndex = (*NK_GLOBALS()->ResourceContainer)->m_references[s_MaterialInstanceResourceInfo.firstReferenceIndex + s_SpecularTextureReferenceIndex].index;
                    const ZRuntimeResourceID s_SpecularTextureRuntimeResourceID = (*NK_GLOBALS()->ResourceContainer)->m_resources[s_SpecularTextureResourceIndex].rid;
                    s_MeshMatiTextures.m_SpecularTextureHash = std::format("{:016X}", s_SpecularTextureRuntimeResourceID.GetID());
                }
            }
        }

        p_MatiTextures[s_MatiHash] = s_MeshMatiTextures;
        s_PrimMatis.push_back(s_MatiHash);
    }

    p_PrimMatis[s_PrimHash] = s_PrimMatis;

    return s_PrimHash;
}

namespace {
    // Whether the entity is a part of 47, such as the sphere around him that shows how visible he is in vegetation. He
    // is no part of the level.
    bool IsPartOfPlayer(const ZEntityRef p_Entity) {
#if defined(NAVKIT_GAME_HM3)
        const auto s_Player = SDK()->GetLocalPlayer();

        if (!s_Player.m_entityRef) {
            return false;
        }

        ZEntityRef s_Entity = p_Entity;

        for (int i = 0; i < 32 && s_Entity; ++i, s_Entity = s_Entity.GetLogicalParent()) {
            if (s_Entity == s_Player.m_entityRef) {
                return true;
            }
        }
#endif
        return false;
    }
}

void NavKitSDKMod::FindZGeomEntityMesh(
    std::vector<NavKitMeshEntity>& p_Entities,
    const std::shared_ptr<EntityTreeNode>& p_Node,
    const TArray<SInterfaceData>& p_Interfaces,
    const std::unordered_map<std::string, std::string>& p_RoomNameToFolderName,
    std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
    std::map<std::string, std::vector<std::string>>& p_PrimMatis,
    bool p_OnlyCollidableMeshes
) {
    if (IsPartOfPlayer(p_Node->Entity)) {
        return;
    }

    bool s_IsWater = false;

    for (auto s_Interface : p_Interfaces) {
        if (s_Interface.m_Type->GetTypeInfo() != nullptr) {
            if (strcmp(s_Interface.m_Type->GetTypeInfo()->pszTypeName, "ZPureWaterAspect") == 0) {
                s_IsWater = true;
                break;
            }
        }
    }

    std::string s_AlocHash = GetCollisionHash(p_Node->Entity);

    // Water surfaces rarely have collision, but NavKit needs them even when it only asks for collidable meshes: it
    // keeps them out of the navmesh and draws them as water on the map.
    const bool s_IsCollidable = !s_AlocHash.empty() && s_AlocHash != "null";
    const bool s_IsVisible = IsVisible(p_Node->Entity);
    const bool s_IsBackdrop = s_IsVisible && IsBackdrop(p_Node->Entity);

    if (!s_IsWater && !s_IsBackdrop && p_OnlyCollidableMeshes && !s_IsCollidable) {
        return;
    }

    const ZGeomEntity* s_GeomEntity = p_Node->Entity.QueryInterface<ZGeomEntity>();

    if (ZResourceIndex s_GeomEntityResourceIndex(NK_RESOURCE_INDEX(s_GeomEntity->m_ResourceID));
        s_GeomEntityResourceIndex.val != -1) {
        std::string s_EntityID = std::format("{:016x}", p_Node->Entity->GetType()->m_nEntityID);

        std::string s_TbluHashString =
            std::format("<{:08X}{:08X}>", p_Node->BlueprintFactory.m_IDHigh, p_Node->BlueprintFactory.m_IDLow);

        const std::string s_PrimHash = CollectPrimMaterials(s_GeomEntityResourceIndex, p_MatiTextures, p_PrimMatis);

        Logger::Debug(
            "[NavKitSDKMod] Found {}. ID: {} TBLU: {} PRIM: {} ALOC: {}",
            s_IsWater ? "water" : "ALOC", s_EntityID, s_TbluHashString, s_PrimHash, s_AlocHash
        );

        Quat s_CombinedQuat;

        try {
            s_CombinedQuat = GetWorldQuat(p_Node->Entity);
        }
        catch (const std::runtime_error&) {
            Logger::Error(
                "[NavKitSDKMod] Circular reference found! Skipping entity with ID: {} TBLU: {} PRIM: {} ALOC: {}",
                s_EntityID, s_TbluHashString, s_PrimHash, s_AlocHash
            );
            return;
        }

        const auto [s_RoomName, s_FolderName] = FindRoomForEntity(p_Node->Entity, p_RoomNameToFolderName);
        auto s_Entity =
            NavKitMeshEntity(
                s_AlocHash,
                s_PrimHash,
                s_CombinedQuat,
                s_RoomName,
                s_FolderName,
                p_Node->Entity,
                s_IsWater,
                s_IsBackdrop,
                s_IsCollidable,
                s_IsVisible,
                IsBreakableMesh((*p_Node->Entity->GetType()->m_pInterfaceData)[0].m_Type->GetTypeInfo()->pszTypeName)
            );
        p_Entities.push_back(s_Entity);
    }
}

void NavKitSDKMod::FindZPrimitiveProxyEntityMesh(
    std::vector<NavKitMeshEntity>& p_Entities,
    const std::shared_ptr<EntityTreeNode>& p_Node,
    const TArray<SInterfaceData>& p_Interfaces,
    const std::unordered_map<std::string, std::string>& p_RoomNameToFolderName,
    std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
    std::map<std::string, std::vector<std::string>>& p_PrimMatis,
    bool p_OnlyCollidableMeshes
) {
    std::string s_Id = std::format("{:016x}", p_Node->Entity->GetType()->m_nEntityID);
    const std::string s_TbluHashString =
        std::format("<{:08X}{:08X}>", p_Node->BlueprintFactory.m_IDHigh, p_Node->BlueprintFactory.m_IDLow);

    // Proxies are collision only, so in HITMAN 3 they have no PRIM.
    std::string s_PrimHash;

#if defined(NAVKIT_GAME_KNT)
    // First Light draws whole walls and pillars with these, from a PRIM of their own.
    if (const auto* s_GeomEntity = p_Node->Entity.QueryInterface<ZGeomEntity>()) {
        if (const ZResourceIndex s_PrimResourceIndex(NK_RESOURCE_INDEX(s_GeomEntity->m_ResourceID));
            s_PrimResourceIndex.val != -1) {
            s_PrimHash = CollectPrimMaterials(s_PrimResourceIndex, p_MatiTextures, p_PrimMatis);
        }
    }
#endif

    bool s_IsWater = false;

    for (auto s_Interface : p_Interfaces) {
        if (s_Interface.m_Type->GetTypeInfo() != nullptr) {
            if (strcmp(s_Interface.m_Type->GetTypeInfo()->pszTypeName, "ZPureWaterAspect") == 0) {
                s_IsWater = true;
                break;
            }
        }
    }

    // Water surfaces are sent even without collision; see FindZGeomEntityMesh.
    if (std::string s_AlocHash = GetCollisionHash(p_Node->Entity);
        s_IsWater || !p_OnlyCollidableMeshes || (!s_AlocHash.empty() && s_AlocHash != "null")) {
        Logger::Debug(
            "[NavKitSDKMod] Found {}. ID: {} TBLU: {} PRIM: {} ALOC: {}", s_IsWater ? "water" : "ALOC", s_Id,
            s_TbluHashString, s_PrimHash, s_AlocHash
        );

        // s_NavKitMeshHashInfos.emplace_back(s_AlocHash, s_PrimHash);

        Quat s_CombinedQuat;

        try {
            s_CombinedQuat = GetWorldQuat(p_Node->Entity);
        }
        catch (const std::runtime_error&) {
            Logger::Error(
                "[NavKitSDKMod] Circular reference found! Skipping entity with ID: {} TBLU: {} PRIM: {} ALOC: {}",
                s_Id, s_TbluHashString, s_PrimHash, s_AlocHash
            );
            return;
        }

        const auto [s_RoomName, s_FolderName] = FindRoomForEntity(p_Node->Entity, p_RoomNameToFolderName);
        NavKitMeshEntity s_Entity =
            NavKitMeshEntity(
                s_AlocHash,
                s_PrimHash,
                s_CombinedQuat,
                s_RoomName,
                s_FolderName,
                p_Node->Entity,
                s_IsWater
            );
        p_Entities.push_back(s_Entity);
    }
}

void NavKitSDKMod::FindNavKitSceneMeshes(const bool p_OnlyCollidableMeshes, const MeshBatchCallback& p_SendMeshBatch) {
    std::vector<NavKitMeshEntity> s_Entities;
    std::map<std::string, NavKitMatiTextures> s_MatiTextures;
    std::map<std::string, std::vector<std::string>> s_PrimMatis;

    {
        std::shared_lock s_Lock(m_EntityTreeMutex);

        // Create a queue and add the root to it.
        std::queue<std::shared_ptr<EntityTreeNode>> s_NodeQueue;

        if (m_EntityTree) {
            s_NodeQueue.push(m_EntityTree);
        }

        // Rooms
        std::unordered_map<std::string, std::string> s_RoomNameToFolderName;
        // First Light leaves the slots of rooms it has streamed out empty.
        for (const auto& s_RoomEntity : NK_ROOM_MANAGER()->m_RoomEntities) {
            if (!s_RoomEntity) {
                continue;
            }

            ZEntityRef s_RoomEntityRef;
            s_RoomEntity->GetID(s_RoomEntityRef);

            const auto s_RoomNodeIt = m_EntityTreeMap.find(s_RoomEntityRef);

            if (s_RoomNodeIt == m_EntityTreeMap.end()) {
                continue;
            }

            const auto& s_RoomNode = s_RoomNodeIt->second;
            const auto s_ParentNode = s_RoomNode->Parent.lock();

            if (!s_ParentNode) {
                continue;
            }

            s_RoomNameToFolderName[s_RoomNode->Name] = s_ParentNode->Name;
        }

        // Keep iterating through the tree until we find all the ZGeomEntities.
        while (!s_NodeQueue.empty()) {
            // Send batches of 10 entities at a time so the client can start processing
            if (s_Entities.size() >= 10) {
                p_SendMeshBatch(s_Entities, s_MatiTextures, s_PrimMatis, false);
                // Once a batch has been sent, clear the entities vector to reduce memory usage
                s_Entities.clear();
            }

            auto s_Node = s_NodeQueue.front();
            s_NodeQueue.pop();

            const auto& s_Interfaces = *s_Node->Entity.GetEntity()->GetType()->m_pInterfaceData;

            const auto s_TypeInfo = s_Interfaces[0].m_Type->GetTypeInfo();

            if (!s_TypeInfo) {
                continue;
            }

            if (const char* s_EntityType = s_TypeInfo->pszTypeName;
                strcmp(s_EntityType, "ZGeomEntity") == 0 || IsBreakableMesh(s_EntityType)) {
                FindZGeomEntityMesh(
                    s_Entities, s_Node, s_Interfaces, s_RoomNameToFolderName, s_MatiTextures, s_PrimMatis,
                    p_OnlyCollidableMeshes
                );
            }
            else if (strcmp(s_EntityType, "ZPrimitiveProxyEntity") == 0) {
                FindZPrimitiveProxyEntityMesh(
                    s_Entities, s_Node, s_Interfaces, s_RoomNameToFolderName, s_MatiTextures, s_PrimMatis,
                    p_OnlyCollidableMeshes
                );
            }

            // Add children to the queue.
            for (const auto& s_ChildNode : s_Node->Children | std::views::values) {
                if (IsUnparentedEntitiesNode(s_ChildNode)) {
                    continue;
                }

                s_NodeQueue.push(s_ChildNode);
            }
        }
    }

    p_SendMeshBatch(s_Entities, s_MatiTextures, s_PrimMatis, true);
}

NavKitSDKMod::SceneEntities NavKitSDKMod::FindEntitiesByType(
    const std::string& p_EntityType, const std::string& p_Hash
) {
    std::shared_lock s_Lock(m_EntityTreeMutex);

    if (!m_EntityTree) {
        return {};
    }

    std::vector<std::tuple<std::vector<std::string>, Quat, ZEntityRef>> s_Entities;

    Logger::Info("[NavKitSDKMod] Getting {} entities.", p_EntityType);

    // Create a queue and add the root to it.
    std::queue<std::shared_ptr<EntityTreeNode>> s_NodeQueue;
    s_NodeQueue.push(m_EntityTree);

    // Keep iterating through the tree until we find the nodes we're looking for.
    while (!s_NodeQueue.empty()) {
        // Access the first node in the queue
        auto s_Node = s_NodeQueue.front();
        s_NodeQueue.pop();
        if (IsUnparentedEntitiesNode(s_Node)) {
            continue;
        }
        const auto& s_Interfaces = *s_Node->Entity.GetEntity()->GetType()->m_pInterfaceData;

        const auto s_TypeInfo = s_Interfaces[0].m_Type->GetTypeInfo();

        if (!s_TypeInfo) {
            continue;
        }

        if (const char* s_EntityType = s_TypeInfo->pszTypeName;
            strcmp(s_EntityType, p_EntityType.c_str()) == 0) {
            Quat s_CombinedQuat;

            try {
                s_CombinedQuat = GetWorldQuat(s_Node->Entity);
            }
            catch (const std::runtime_error&) {
                Logger::Error("[NavKitSDKMod] Circular reference found! Skipping entity.");
                continue;
            }

            s_Entities.emplace_back(
                std::vector{ p_Hash },
                s_CombinedQuat,
                s_Node->Entity
            );
        }

        // Add children to the queue.
        for (const auto& s_ChildNode : s_Node->Children | std::views::values) {
            s_NodeQueue.push(s_ChildNode);
        }
    }

    return s_Entities;
}

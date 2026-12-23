#include "SceneJson.h"

#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <queue>
#include <ranges>
#include <set>
#include <sstream>

#include "JsonHelpers.h"
#include "NavKitSDKMod.h"
#include "ResourceLib.h"

void SceneJson::SendNavKitScene(const bool p_OnlyCollidableMeshes, const INavKitGame::SendFn& p_Send) {
    // The scene may have changed since the tree was last built, for example by bricks that loaded later.
    p_Send("Rebuilding tree.");
    Plugin()->RebuildEntityTree();

    if (!Plugin()->HasEntityTree()) {
        throw std::runtime_error("No scene is loaded.");
    }

    p_Send(std::string(R"({"version":1,"game":)") + write_json(c_NavKitGameId) + R"(,"meshes":[)");

    bool s_AnyMeshSent = false;
    std::vector<std::string> s_Backdrops;
    std::vector<std::string> s_Decorations;
    int s_TotalMeshesSent = 0;
    int s_LastLoggedMilestone = 0;

    Logger::Info("[NavKitSDKMod] Sending Meshes...");

    Plugin()->FindNavKitSceneMeshes(
        p_OnlyCollidableMeshes,
        [&](
            const std::vector<NavKitMeshEntity>& p_Entities,
            const std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
            const std::map<std::string, std::vector<std::string>>& p_PrimMatis,
            const bool p_IsLastMeshBatch
        ) -> void {
            std::ostringstream s_BatchJson;
            bool s_IsFirstItemInBatch = true;

            if (!p_Entities.empty()) {
                s_TotalMeshesSent += static_cast<int>(p_Entities.size());
                const int s_CurrentMilestone = s_TotalMeshesSent / 1000;

                if (s_CurrentMilestone > s_LastLoggedMilestone) {
                    Logger::Info("[NavKitSDKMod] Meshes sent: {}", s_TotalMeshesSent);
                    s_LastLoggedMilestone = s_CurrentMilestone;
                }

                for (const auto& [s_AlocHash, s_PrimHash, s_Quat, s_RoomName, s_FolderName, s_Entity, s_IsWater,
                         s_IsBackdrop, s_IsCollidable, s_IsVisible, s_IsBreakable] : p_Entities) {
                    const auto s_WriteMesh = [&](std::ostream& p_Stream) {
                        p_Stream << "{";
                        p_Stream << write_json("alocHash") << ":" << write_json(s_AlocHash) << ",";
                        p_Stream << write_json("primHash") << ":" << write_json(s_PrimHash) << ",";
                        p_Stream << write_json("roomName") << ":" << write_json(s_RoomName) << ",";
                        p_Stream << write_json("roomFolderName") << ":" << write_json(s_FolderName) << ",";
                        p_Stream << write_json("isWater") << ":" << (s_IsWater ? "true" : "false") << ",";

                        // What only blocks light, sight or movement, or shows up later.
                        if (!s_IsVisible) {
                            p_Stream << write_json("visible") << ":false,";
                        }

                        // The template and blueprint the mesh's entity is made from, which a Glacier brick needs.
                        if (const auto [s_FactoryId, s_BlueprintId] = Plugin()->GetEntityFactoryResourceIds(s_Entity);
                            s_FactoryId != 0 && s_BlueprintId != 0) {
                            p_Stream << write_json("factory") << ":" << write_json(std::format("{:016X}", s_FactoryId))
                                << ",";
                            p_Stream << write_json("blueprint") << ":"
                                << write_json(std::format("{:016X}", s_BlueprintId)) << ",";
                        }

                        p_Stream << write_json("entity") << ":";

                        WriteEntityTransforms(p_Stream, s_Quat, s_Entity);
                        p_Stream << "}";
                    };
                    const bool s_IsExcluded = s_IsBreakable || IsExcludedFromNavMeshExport(s_Entity);

                    // What is seen around the level but is no part of its collision goes to a list of its own.
                    if (s_IsBackdrop && !s_IsBreakable && (s_IsExcluded || !s_IsCollidable)) {
                        std::ostringstream s_BackdropJson;
                        s_WriteMesh(s_BackdropJson);
                        s_Backdrops.push_back(s_BackdropJson.str());
                    }
                    else if (s_IsExcluded && s_IsVisible && !p_OnlyCollidableMeshes) {
                        // What is seen in the level but left out of its navmesh, such as lamps and breakable
                        // glass walls. A brick needs these too.
                        std::ostringstream s_DecorationJson;
                        s_WriteMesh(s_DecorationJson);
                        s_Decorations.push_back(s_DecorationJson.str());
                    }

                    if (s_IsExcluded || (p_OnlyCollidableMeshes && !s_IsCollidable && !s_IsWater)) {
                        continue;
                    }

                    if (!s_IsFirstItemInBatch) {
                        s_BatchJson << ",";
                    }

                    s_IsFirstItemInBatch = false;
                    s_WriteMesh(s_BatchJson);
                }
            }

            if (!s_IsFirstItemInBatch) {
                if (s_AnyMeshSent) {
                    p_Send(",");
                }

                p_Send(s_BatchJson.str());
                s_AnyMeshSent = true;
            }

            if (!p_IsLastMeshBatch) {
                return;
            }

            const auto s_VolumeBoxEntities = Plugin()->FindEntitiesByType("ZBoxVolumeEntity", "0054667393764C74");
            const auto s_VolumeSphereEntities = Plugin()->FindEntitiesByType("ZSphereVolumeEntity", "00B86A9EE991EFB2");
            const auto s_CrowdsJson = WriteCrowdsJson(s_VolumeBoxEntities, s_VolumeSphereEntities);

            const auto s_SendEntities = [&](const char* p_Key, const SceneEntities& p_Entities) {
                p_Send(std::format("],\"{}\":[", p_Key));

                if (auto s_Json = WriteEntitiesDetails(p_Entities); !s_Json.empty()) {
                    p_Send(std::move(s_Json));
                }
            };
            const auto s_SendList = [&](const char* p_Key, const std::vector<std::string>& p_Items) {
                p_Send(std::format("],\"{}\":[", p_Key));

                if (!p_Items.empty()) {
                    p_Send(WriteJsonList(p_Items));
                }
            };

            s_SendEntities("pfBoxes", Plugin()->FindEntitiesByType("ZPFBoxEntity", "00724CDE424AFE76"));
            s_SendEntities("pfSeedPoints", Plugin()->FindEntitiesByType("ZPFSeedPoint", "00280B8C4462FAC8"));
            s_SendEntities("gates", Plugin()->FindEntitiesByType("ZGateEntity", "00D78DDF8301DF97"));
            s_SendEntities("rooms", Plugin()->FindEntitiesByType("ZRoomEntity", "0071E63EC98496FE"));
            s_SendList("roomVolumes", WriteRoomVolumesJson());
            s_SendEntities("aiAreaWorld", Plugin()->FindEntitiesByType("ZAIAreaWorldEntity", "00D23EE76CC1735F"));
            s_SendEntities("aiArea", Plugin()->FindEntitiesByType("ZAIAreaEntity", "000F13E2D42C882E"));
            s_SendEntities("volumeBoxes", s_VolumeBoxEntities);
            s_SendEntities("volumeSpheres", s_VolumeSphereEntities);
            s_SendList("volumeShapes", s_CrowdsJson.VolumeShapes);
            s_SendEntities("mapSpaceConfigs", Plugin()->FindEntitiesByType("ZUIMapSpaceConfig", "00972D765AF6B272"));
            s_SendList("uiControls", WriteUIControlsJson(Plugin()->FindEntitiesByType("ZUIControlEntity", "002C4526CC9753E6")));
            s_SendList(
                "scatters", WriteScattersJson(Plugin()->FindEntitiesByType("ZScatterContainerEntity", "00880D411580DC12"))
            );
            s_SendList(
                "voxelSpaces", WriteVoxelSpacesJson(Plugin()->FindEntitiesByType("ZVoxelSpaceEntity", "004F55370A76C8D1"))
            );
            s_SendList("lights", WriteLightsJson(Plugin()->FindEntitiesByType("ZLightEntity", "00119FD1EA6695E5")));
            s_SendList("terrains", WriteTerrainsJson(Plugin()->FindEntitiesByType("ZTerrainEntity", "00094AB2EBD7007C")));
            s_SendList("backdrops", s_Backdrops);
            s_SendList("decorations", s_Decorations);
            s_SendList("crowds", s_CrowdsJson.Crowds);

            // The materials of the actors' meshes go with the scene's, so NavKit extracts their textures too.
            auto s_AllMatiTextures = p_MatiTextures;
            auto s_AllPrimMatis = p_PrimMatis;
            s_SendList("actors", WriteActorsJson(s_AllMatiTextures, s_AllPrimMatis));

            std::ostringstream s_Matis;
            bool s_FirstMati = true;

            for (const auto& [s_MatiHash, s_MatiTextureHashes] : s_AllMatiTextures) {
                s_Matis << (s_FirstMati ? "{" : ",{");
                s_FirstMati = false;
                s_Matis << write_json("hash") << ":" << write_json(s_MatiHash) << ",";
                s_Matis << write_json("diffuse") << ":" << write_json(s_MatiTextureHashes.m_DiffuseTextureHash) << ",";
                s_Matis << write_json("normal") << ":" << write_json(s_MatiTextureHashes.m_NormalTextureHash) << ",";
                s_Matis << write_json("specular") << ":" << write_json(s_MatiTextureHashes.m_SpecularTextureHash);

                if (const auto& s_Color = s_MatiTextureHashes.m_Color) {
                    s_Matis << "," << write_json("color") << ":[" << write_json((*s_Color)[0]) << ","
                        << write_json((*s_Color)[1]) << "," << write_json((*s_Color)[2]) << "]";
                }

                s_Matis << "}";
            }

            p_Send("],\"matis\":[");

            if (!s_AllMatiTextures.empty()) {
                p_Send(s_Matis.str());
            }

            std::ostringstream s_PrimMatis;
            bool s_FirstPrim = true;

            for (const auto& [s_PrimHash, s_MatiHashes] : s_AllPrimMatis) {
                s_PrimMatis << (s_FirstPrim ? "{" : ",{");
                s_FirstPrim = false;
                s_PrimMatis << write_json("primHash") << ":" << write_json(s_PrimHash) << ",";
                s_PrimMatis << write_json("matiHashes") << ":[";

                for (size_t i = 0; i < s_MatiHashes.size(); ++i) {
                    s_PrimMatis << (i ? "," : "") << write_json(s_MatiHashes[i]);
                }

                s_PrimMatis << "]}";
            }

            p_Send("],\"primMatis\":[");

            if (!s_AllPrimMatis.empty()) {
                p_Send(s_PrimMatis.str());
            }
            p_Send("]}");
            p_Send("Done sending entities.");
            Logger::Info("[NavKitSDKMod] Done sending scene.");
        }
    );
}

namespace {
    struct TemplateSubEntity {
        ZTemplateEntityBlueprintFactory* Factory;
        uint32_t Index;

        const ZString& Name() const { return Factory->m_pTemplateEntityBlueprint->subEntities[Index].entityName; }
    };

    IEntityBlueprintFactory* GetDefiningBlueprintFactory(ZEntityRef p_Entity) {
        if (const auto s_Owner = p_Entity.GetOwningEntity()) {
            return Plugin()->GetBlueprintFactory(s_Owner);
        }

        return Plugin()->GetBlueprintFactory(p_Entity);
    }

    std::optional<TemplateSubEntity> FindTemplateSubEntity(IEntityBlueprintFactory* p_Factory, uint64_t p_EntityId) {
        if (!p_Factory) {
            return std::nullopt;
        }

        const auto s_Index = p_Factory->GetSubEntityIndex(p_EntityId);

        if (s_Index < 0) {
            return std::nullopt;
        }

        ZTemplateEntityBlueprintFactory* s_TemplateFactory = nullptr;
        uint32_t s_TemplateIndex = s_Index;

        if (p_Factory->IsTemplateEntityBlueprintFactory()) {
            s_TemplateFactory = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(p_Factory);
        }
        else if (p_Factory->IsAspectEntityBlueprintFactory()) {
            const auto s_AspectFactory = reinterpret_cast<ZAspectEntityBlueprintFactory*>(p_Factory);

            if (static_cast<size_t>(s_Index) >= s_AspectFactory->m_aSubEntitiesLookUp.size()) {
                return std::nullopt;
            }

            const auto& s_Lookup = s_AspectFactory->m_aSubEntitiesLookUp[s_Index];

            if (s_Lookup.m_nAspectIdx >= NK_ASPECT_FACTORIES(s_AspectFactory).size()) {
                return std::nullopt;
            }

            const auto s_AspectBlueprint = NK_ASPECT_FACTORIES(s_AspectFactory)[s_Lookup.m_nAspectIdx];

            if (!s_AspectBlueprint || !s_AspectBlueprint->IsTemplateEntityBlueprintFactory()) {
                return std::nullopt;
            }

            s_TemplateFactory = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_AspectBlueprint);
            s_TemplateIndex = s_Lookup.m_nSubentityIdx;
        }

        if (!s_TemplateFactory || !s_TemplateFactory->m_pTemplateEntityBlueprint ||
            s_TemplateIndex >= s_TemplateFactory->m_pTemplateEntityBlueprint->subEntities.size()) {
            return std::nullopt;
        }

        return TemplateSubEntity { s_TemplateFactory, s_TemplateIndex };
    }
}

bool SceneJson::IsPropertyValueTrue(const SPropertyData* s_Property, const ZEntityRef& p_Entity) {
    const auto* s_PropertyInfo = s_Property->GetPropertyInfo();

    if (!s_PropertyInfo || !s_PropertyInfo->m_propertyInfo.m_Type) {
        return true;
    }

    const auto s_PropertyAddress = reinterpret_cast<uintptr_t>(p_Entity.m_pObj) + s_Property->m_nPropertyOffset;
    const uint16_t s_TypeSize = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeSize;
    const uint16_t s_TypeAlignment = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeAlignment;
    const std::string s_TypeName = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->pszTypeName;

    // Get the value of the property.
    auto* s_Data = (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->AllocateAligned(s_TypeSize, s_TypeAlignment);

    if (s_PropertyInfo->m_propertyInfo.m_Flags & E_HAS_GETTER_SETTER)
        s_PropertyInfo->m_propertyInfo.m_PropertyGetter(
            reinterpret_cast<void*>(s_PropertyAddress),
            s_Data,
            s_PropertyInfo->m_propertyInfo.m_nExtraData
        );
    else
        s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->placementCopyConstruct(
            s_Data, reinterpret_cast<void*>(s_PropertyAddress)
        );

    const auto s_JsonProperty = RL_GameStructToJson(s_TypeName.c_str(), s_Data, s_TypeSize);

    s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
    (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->Free(s_Data);

    if (!s_JsonProperty) {
        return true;
    }

    const auto s_PropertyValue = std::string_view(s_JsonProperty->JsonData, s_JsonProperty->StrSize);
    const bool value = s_PropertyValue == "true";
    RL_FreeJsonString(s_JsonProperty);
    return value;
}

bool SceneJson::IsExcludedFromNavMeshExport(const ZEntityRef& p_Entity) {
    // Check if m_bRemovePhysics is true. If it is true, skip this entity.
    const auto s_EntityType = p_Entity->GetType();
    const std::string s_RemovePhysicsPropertyName = "m_bRemovePhysics";
    const std::string s_DisableNavmeshExportPropertyName = "m_bDisableNavmeshExport";
    if (s_EntityType && s_EntityType->m_pPropertyData) {
        for (uint32_t i = 0; i < s_EntityType->m_pPropertyData->size(); ++i) {
            const SPropertyData* s_Property = &(*s_EntityType->m_pPropertyData)[i];
            const auto* s_PropertyInfo = s_Property->GetPropertyInfo();

            if (!s_PropertyInfo ||
                !s_PropertyInfo->m_propertyInfo.m_Type ||
                !s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()) {
                continue;
            }

            if (s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsResource() ||
                s_PropertyInfo->m_nPropertyID != s_Property->m_nPropertyID) {
                // Some properties don't have a name for some reason. Try to find using RL.

                if (const auto [s_data, s_size] =
                        RL_GetPropertyName(s_Property->m_nPropertyID); s_size > 0) {
                    if (const auto s_PropertyNameView = std::string_view(s_data, s_size);
                        s_PropertyNameView == s_RemovePhysicsPropertyName) {
                        if (IsPropertyValueTrue(s_Property, p_Entity)) {
                            return true;
                        }
                    }
                    else if (s_PropertyNameView == s_DisableNavmeshExportPropertyName) {
                        if (IsPropertyValueTrue(s_Property, p_Entity)) {
                            return true;
                        }
                    }
                }
            }
            else if (s_PropertyInfo->m_pszPropertyName) {
                if (s_PropertyInfo->m_pszPropertyName == s_RemovePhysicsPropertyName) {
                    if (IsPropertyValueTrue(s_Property, p_Entity)) {
                        return true;
                    }
                }
                else if (s_PropertyInfo->m_pszPropertyName == s_DisableNavmeshExportPropertyName) {
                    if (IsPropertyValueTrue(s_Property, p_Entity)) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

std::string SceneJson::WriteEntitiesDetails(const SceneEntities& p_Entities) {
    std::ostringstream s_Stream;
    bool s_First = true;

    for (const auto& [s_Hashes, s_Quat, s_Entity] : p_Entities) {
        for (size_t i = 0; i < s_Hashes.size(); ++i) {
            if (!s_First) {
                s_Stream << ",";
            }

            s_First = false;
            WriteEntityTransforms(s_Stream, s_Quat, s_Entity);
        }
    }

    return s_Stream.str();
}

std::string SceneJson::WriteJsonList(const std::vector<std::string>& p_Items) {
    std::string s_Json;

    for (size_t i = 0; i < p_Items.size(); ++i) {
        if (i) {
            s_Json += ",";
        }

        s_Json += p_Items[i];
    }

    return s_Json;
}

void SceneJson::WriteEntityIdentity(std::ostream& p_Stream, ZEntityRef p_Entity) {
    p_Stream << write_json("id") << ":" << write_json(
        std::format("{:016x}", p_Entity->GetType()->m_nEntityID)
    ) << ",";

    const auto s_Factory = GetDefiningBlueprintFactory(p_Entity);

    if (s_Factory) {
        if (const auto s_SubEntity = FindTemplateSubEntity(s_Factory, p_Entity->GetType()->m_nEntityID)) {
            p_Stream << write_json("name") << ":" << write_json(s_SubEntity->Name()) << ",";
            p_Stream << write_json("tblu") << ":" << write_json(
                std::format("{:016X}", static_cast<ZEntityBlueprintFactoryBase*>(s_Factory)->m_ridResource.GetID())
            ) << ",";
            return;
        }
    }

    // NavKit needs a name for every entity, so one that its defining template does not name gets its name in the tree.
    p_Stream << write_json("name") << ":" << write_json(Plugin()->GetEntityName(p_Entity, false)) << ",";
}

namespace {
    // GetProperty<T>().Get() null-derefs unless T is the exact type, so reads check As<T>() or read entity refs raw.
    // The type of a value, or null when it has none, as a value read with a type the game doesn't know does.
    const IType* TypeInfoOf(const ZObjectRef& p_Value) {
        const STypeID* s_Type = p_Value.GetTypeID();
        return s_Type ? s_Type->GetTypeInfo() : nullptr;
    }

    bool IsEntityRefType(const STypeID* p_Type) {
        const auto* s_TypeInfo = p_Type ? p_Type->GetTypeInfo() : nullptr;
        return s_TypeInfo && s_TypeInfo->IsEntity() && s_TypeInfo->m_nTypeSize == sizeof(TEntityRef<ZSpatialEntity>);
    }

    template <typename T, typename F>
    void WriteTypedProperty(std::ostream& p_Stream, ZEntityRef p_Entity, std::string_view p_Name, F&& p_Write) {
        const auto s_Value = p_Entity.GetProperty<T>(ZString(p_Name));

        if (const T* s_Data = s_Value.template As<T>()) {
            p_Write(*s_Data);
            return;
        }

        const IType* s_Type = TypeInfoOf(s_Value);
        Logger::Warn(
            "[NavKitSDKMod] NavKit export: '{}'.{} is {}, expected {}.",
            Plugin()->GetEntityName(p_Entity), p_Name,
            s_Type && s_Type->pszTypeName ? s_Type->pszTypeName : "of no known type", NK_TYPE_NAME(T)
        );
        p_Stream << "null";
    }

    template <typename T>
    void WriteScalarProperty(std::ostream& p_Stream, ZEntityRef p_Entity, std::string_view p_Name) {
        WriteTypedProperty<T>(p_Stream, p_Entity, p_Name, [&](const T& p_Value) { p_Stream << write_json(p_Value); });
    }

    ZEntityRef ReadEntityRefProperty(ZEntityRef p_Entity, const ZString& p_Name) {
        const auto s_Value = p_Entity.GetProperty<TEntityRef<ZSpatialEntity>>(p_Name);

        if (s_Value.IsEmpty() || !IsEntityRefType(s_Value.GetTypeID())) {
            return {};
        }

        return static_cast<const TEntityRef<ZSpatialEntity>*>(s_Value.GetData())->m_entityRef;
    }

    std::vector<ZEntityRef> ReadEntityRefArrayProperty(ZEntityRef p_Entity, const ZString& p_Name) {
        // Reading it as bool, as ZVariant needs a type the game has registered; the property's own type replaces that.
        const auto s_Value = p_Entity.GetProperty<bool>(p_Name);
        std::vector<ZEntityRef> s_Refs;
        const IType* s_Type = TypeInfoOf(s_Value);

        if (s_Value.IsEmpty() || !s_Type || !s_Type->IsArray()) {
            return s_Refs;
        }

        const auto* s_ArrayType = reinterpret_cast<const IArrayType*>(s_Type);

        if (!IsEntityRefType(s_ArrayType->containerType.elementType)) {
            return s_Refs;
        }

        for (const auto& s_Ref : *static_cast<const TArray<TEntityRef<ZSpatialEntity>>*>(s_Value.GetData())) {
            s_Refs.push_back(s_Ref.m_entityRef);
        }

        return s_Refs;
    }

    std::string_view TeleportActionName(TeleportActionType p_Action) {
        switch (p_Action) {
            case TeleportActionType::STAY: return "STAY";
            case TeleportActionType::TELEPORT: return "TELEPORT";
            case TeleportActionType::LEAVE_CROWD: return "LEAVE_CROWD";
            default: return "UNKNOWN";
        }
    }

    std::string_view CrowdFlowCandidatesName(ECrowdFlowCandidates p_Value) {
        switch (p_Value) {
            case ECrowdFlowCandidates::NONE: return "NONE";
            case ECrowdFlowCandidates::EVERYONE: return "EVERYONE";
            case ECrowdFlowCandidates::SPAWNED_ON_FLOW: return "SPAWNED_ON_FLOW";
            default: return "UNKNOWN";
        }
    }

    void WriteCrowdEntityArray(
        std::ostream& p_Stream,
        ZEntityRef p_Crowd,
        std::string_view p_Key,
        std::string_view p_PropertyName,
        const std::function<void(std::ostream&, ZEntityRef)>& p_WriteEntity
    ) {
        p_Stream << "," << write_json(p_Key) << ":[";
        bool s_First = true;

        for (const auto& s_Ref : ReadEntityRefArrayProperty(p_Crowd, ZString(p_PropertyName))) {
            if (!s_Ref) {
                Logger::Debug(
                    "[NavKitSDKMod] Crowd export: '{}'.{} has an unresolved entry, skipping it.",
                    Plugin()->GetEntityName(p_Crowd), p_PropertyName
                );
                continue;
            }

            if (!s_First) {
                p_Stream << ",";
            }

            s_First = false;
            p_WriteEntity(p_Stream, s_Ref);
        }

        p_Stream << "]";
    }
}

void SceneJson::WriteSVector3(std::ostream& p_Stream, const SVector3& p_Vector) {
    WriteVector3(p_Stream, p_Vector.x, p_Vector.y, p_Vector.z);
}

void SceneJson::WriteWorldMatrix(std::ostream& p_Stream, ZEntityRef p_Entity) {
    const auto s_Spatial = p_Entity.QueryInterface<ZSpatialEntity>();

    if (!s_Spatial) {
        p_Stream << "null";
        return;
    }

    const SMatrix s_Matrix = s_Spatial->GetObjectToWorldMatrix();
    p_Stream << "{" << write_json("x") << ":";
    WriteVector3(p_Stream, s_Matrix.XAxis.x, s_Matrix.XAxis.y, s_Matrix.XAxis.z);
    p_Stream << "," << write_json("y") << ":";
    WriteVector3(p_Stream, s_Matrix.YAxis.x, s_Matrix.YAxis.y, s_Matrix.YAxis.z);
    p_Stream << "," << write_json("z") << ":";
    WriteVector3(p_Stream, s_Matrix.ZAxis.x, s_Matrix.ZAxis.y, s_Matrix.ZAxis.z);
    p_Stream << "," << write_json("t") << ":";
    WriteVector3(p_Stream, s_Matrix.Trans.x, s_Matrix.Trans.y, s_Matrix.Trans.z);
    p_Stream << "}";
}

void SceneJson::WriteVolume(std::ostream& p_Stream, ZEntityRef p_Volume) {
    Quat s_Quat;

    if (p_Volume) {
        try {
            s_Quat = NavKitSDKMod::GetWorldQuat(p_Volume);
        }
        catch (const std::runtime_error&) {
            Logger::Error("[NavKitSDKMod] Circular reference found! Sending crowd volume without rotation.");
        }
    }

    WriteEntityTransforms(p_Stream, s_Quat, p_Volume);
}

void SceneJson::WriteControlPoints(std::ostream& p_Stream, ZEntityRef p_Entity) {
    p_Stream << write_json("points") << ":";

    WriteTypedProperty<TArray<SVector3>>(p_Stream, p_Entity, "m_aControlPoints", [&](const TArray<SVector3>& p_Points) {
        p_Stream << "[";
        bool s_First = true;

        for (const auto& s_Point : p_Points) {
            if (!s_First) {
                p_Stream << ",";
            }

            s_First = false;
            WriteSVector3(p_Stream, s_Point);
        }

        p_Stream << "]";
    });
}

void SceneJson::WriteCrowdTeleport(std::ostream& p_Stream, ZEntityRef p_Teleport) {
    p_Stream << "{";
    WriteEntityIdentity(p_Stream, p_Teleport);
    p_Stream << write_json("exitZone") << ":";
    WriteVolume(p_Stream, ReadEntityRefProperty(p_Teleport, "m_rExitZone"));
    p_Stream << "," << write_json("enterZone") << ":";
    WriteVolume(p_Stream, ReadEntityRefProperty(p_Teleport, "m_rEnterZone"));
    p_Stream << "," << write_json("exitActionAmbient") << ":";
    WriteTypedProperty<TeleportActionType>(
        p_Stream, p_Teleport, "m_eExitActionAmbient", [&](TeleportActionType p_Action) {
            p_Stream << write_json(TeleportActionName(p_Action));
        }
    );
    p_Stream << "," << write_json("exitActionScared") << ":";
    WriteTypedProperty<TeleportActionType>(
        p_Stream, p_Teleport, "m_eExitActionScared", [&](TeleportActionType p_Action) {
            p_Stream << write_json(TeleportActionName(p_Action));
        }
    );
    p_Stream << "}";
}

void SceneJson::WriteCrowdGroupBox(
    std::ostream& p_Stream, ZEntityRef p_Group, const CrowdVolumeIndices& p_VolumeIndices
) {
    std::ostringstream s_Volume;
    WriteVolume(s_Volume, p_Group);
    std::string s_VolumeJson = s_Volume.str();
    s_VolumeJson.pop_back();
    p_Stream << s_VolumeJson;
    WriteCrowdVolumeIndexArray(p_Stream, p_Group, "exclusionBoxes", "m_aExclusionBoxes", p_VolumeIndices.Boxes);
    WriteCrowdVolumeIndexArray(
        p_Stream, p_Group, "exclusionShapes", "m_aExclusionVolumeShapes", p_VolumeIndices.Shapes
    );
    WriteCrowdVolumeIndexArray(p_Stream, p_Group, "seedPoints", "m_aSeedPoints", p_VolumeIndices.Boxes);
    p_Stream << "}";
}

void SceneJson::WriteSplineFlow(std::ostream& p_Stream, ZEntityRef p_Spline) {
    p_Stream << "{";
    WriteEntityIdentity(p_Stream, p_Spline);
    p_Stream << write_json("transform") << ":";
    WriteWorldMatrix(p_Stream, p_Spline);
    p_Stream << "," << write_json("flowWidth") << ":";
    WriteScalarProperty<float32>(p_Stream, p_Spline, "m_nFlowWidth");
    p_Stream << "," << write_json("lengthTessellation") << ":";
    WriteScalarProperty<float32>(p_Stream, p_Spline, "m_nLengthTessellation");
    p_Stream << "," << write_json("widthTessellation") << ":";
    WriteScalarProperty<float32>(p_Stream, p_Spline, "m_nWidthTessellation");
    p_Stream << "," << write_json("extrusionHeight") << ":";
    WriteScalarProperty<float32>(p_Stream, p_Spline, "m_fExtrusionHeight");
    p_Stream << "," << write_json("closed") << ":";
    WriteScalarProperty<bool>(p_Stream, p_Spline, "m_bIsControlPointsPathClosed");
    p_Stream << ",";
    WriteControlPoints(p_Stream, p_Spline);
    p_Stream << "}";
}

void SceneJson::WriteCrowdVolumeIndexArray(
    std::ostream& p_Stream,
    ZEntityRef p_Crowd,
    std::string_view p_Key,
    std::string_view p_PropertyName,
    const EntityIndexMap& p_Indices
) {
    p_Stream << "," << write_json(p_Key) << ":[";
    bool s_First = true;

    for (const auto& s_Ref : ReadEntityRefArrayProperty(p_Crowd, ZString(p_PropertyName))) {
        const auto s_Index = s_Ref ? p_Indices.find(s_Ref.m_pObj) : p_Indices.end();

        if (s_Index == p_Indices.end()) {
            Logger::Debug(
                "[NavKitSDKMod] Crowd export: '{}'.{} references '{}', which isn't in the exported volumes, skipping it.",
                Plugin()->GetEntityName(p_Crowd), p_PropertyName, s_Ref ? Plugin()->GetEntityName(s_Ref) : "null"
            );
            continue;
        }

        if (!s_First) {
            p_Stream << ",";
        }

        s_First = false;
        p_Stream << s_Index->second;
    }

    p_Stream << "]";
}

// The ZUIControlEntity entities with their m_sClassName, such as "<package>.SLICE_00" for a map layer, which NavKit
// uses to name the ActionScript classes of the map GFX it builds.
std::vector<std::string> SceneJson::WriteUIControlsJson(const SceneEntities& p_UIControlEntities) {
    std::vector<std::string> s_UIControls;

    for (const auto& s_Entity : p_UIControlEntities | std::views::elements<2>) {
        std::ostringstream s_Stream;
        s_Stream << "{";
        WriteEntityIdentity(s_Stream, s_Entity);
        s_Stream << write_json("m_sClassName") << ":{" << write_json("type") << ":" << write_json("ZString") << ","
            << write_json("value") << ":";
        WriteScalarProperty<ZString>(s_Stream, s_Entity, "m_sClassName");
        s_Stream << "}}";
        s_UIControls.push_back(s_Stream.str());
    }

    return s_UIControls;
}

namespace {
    // The resource a ZRuntimeResourceID property holds at runtime, or an empty string.
    std::string ReadResourceHash(const ZEntityRef p_Entity, const std::string_view p_Name) {
        const auto s_Value = p_Entity.GetProperty<ZResourcePtr>(ZString(p_Name));

        if (const IType* s_Type = TypeInfoOf(s_Value); s_Value.IsEmpty() || !s_Type || !s_Type->IsResource()) {
            return {};
        }

        const auto* s_Resource = static_cast<const ZResourcePtr*>(s_Value.GetData());

        if (NK_RESOURCE_INDEX(*s_Resource).val < 0) {
            return {};
        }

        const auto s_Rid = s_Resource->GetResourceInfo().rid;

        return std::format("{:08X}{:08X}", s_Rid.m_IDHigh, s_Rid.m_IDLow);
    }

    // The value of a property whose type is named p_TypeName, for the types that the mod SDK has no class of. Null when
    // the property is of another type; the value lives as long as p_Value, which is to be read as bool, as ZVariant
    // needs a type the game has registered; the property's own type replaces that.
    const void* FindValueOfType(const ZObjectRef& p_Value, const std::string_view p_TypeName, const size_t p_Size) {
        const IType* s_Type = p_Value.IsEmpty() ? nullptr : TypeInfoOf(p_Value);

        if (!s_Type || !s_Type->pszTypeName || s_Type->pszTypeName != p_TypeName || s_Type->m_nTypeSize != p_Size) {
            return nullptr;
        }

        return p_Value.GetData();
    }

    // The metres between the points of a terrain of the TerrainTypes.ETerrainTessellation in the property, whose values
    // are 0.25 m and each twice the one before. 0 when the property has none.
    double ReadTerrainPointDistance(const ZEntityRef p_Entity, const std::string_view p_Name) {
        const auto s_Value = p_Entity.GetProperty<bool>(ZString(p_Name));
        const void* s_Data = FindValueOfType(s_Value, "TerrainTypes.ETerrainTessellation", sizeof(int8_t));
        return s_Data ? 0.25 * (1 << *static_cast<const uint8_t*>(s_Data)) : 0.0;
    }

    template <typename T>
    T ReadProperty(const ZEntityRef p_Entity, const std::string_view p_Name, const T& p_Default) {
        const auto s_Value = p_Entity.GetProperty<T>(ZString(p_Name));

        if (s_Value.IsEmpty()) {
            return p_Default;
        }

        const T* s_Data = s_Value.template As<T>();

        return s_Data ? *s_Data : p_Default;
    }

    bool HasProperty(const ZEntityRef p_Entity, const std::string_view p_Name) {
        // Read as bool, as ZVariant needs a type the game has registered; the property's own type replaces that.
        return !p_Entity.GetProperty<bool>(ZString(p_Name)).IsEmpty();
    }

    // The blueprint factory that built the entity's sub-entities. Only the root of what was loaded on its own, such as a
    // brick, holds it itself; an instance of a template inside one is found in the factory of the entity that owns it,
    // as the entity tree does.
    ZEntityBlueprintFactoryBase* FindBlueprintFactory(const ZEntityRef p_Entity, const int p_Depth = 0) {
        if (!p_Entity) {
            return nullptr;
        }

        if (const auto s_Factory = Plugin()->GetBlueprintFactory(p_Entity)) {
            return s_Factory;
        }

        if (p_Depth >= 8) {
            return nullptr;
        }

        // The entities whose factory may have built this one: its owner first, then, for the entity asked about only,
        // its logical parents and their owners.
        std::vector<ZEntityRef> s_Candidates;
        s_Candidates.push_back(p_Entity.GetOwningEntity());

        ZEntityRef s_Parent = p_Depth == 0 ? p_Entity.GetLogicalParent() : ZEntityRef();

        for (int i = 0; i < 16 && s_Parent; ++i, s_Parent = s_Parent.GetLogicalParent()) {
            s_Candidates.push_back(s_Parent.GetOwningEntity());
            s_Candidates.push_back(s_Parent);
        }

        for (const ZEntityRef& s_Candidate : s_Candidates) {
            if (!s_Candidate || s_Candidate == p_Entity) {
                continue;
            }

            const auto s_CandidateFactory = FindBlueprintFactory(s_Candidate, p_Depth + 1);

            if (!s_CandidateFactory) {
                continue;
            }

            for (int i = 0; i < s_CandidateFactory->GetSubEntitiesCount(); ++i) {
                if (ZEntityRef(s_CandidateFactory->GetSubEntity(s_Candidate.m_pObj, i)) == p_Entity) {
                    return s_CandidateFactory->GetSubEntityBlueprint(i);
                }
            }
        }

        return nullptr;
    }

    // The entity that has the property: the entity itself, or, when it is an instance of a template whose root only
    // aliases some of the properties (as the game's scatter_foliage.template materials are), the first entity in that
    // template that has it.
    ZEntityRef FindEntityWithProperty(const ZEntityRef p_Entity, const std::string_view p_Name) {
        if (!p_Entity || HasProperty(p_Entity, p_Name)) {
            return p_Entity;
        }

        std::queue<std::pair<ZEntityBlueprintFactoryBase*, ZEntityRef>> s_Roots;

        if (const auto s_Factory = FindBlueprintFactory(p_Entity)) {
            s_Roots.emplace(s_Factory, p_Entity);
        }

        // Templates in templates, a few deep at most.
        for (int s_Depth = 0; s_Depth < 4 && !s_Roots.empty(); ++s_Depth) {
            std::queue<std::pair<ZEntityBlueprintFactoryBase*, ZEntityRef>> s_Next;

            while (!s_Roots.empty()) {
                const auto [s_Factory, s_Root] = s_Roots.front();
                s_Roots.pop();

                for (int i = 0; i < s_Factory->GetSubEntitiesCount(); ++i) {
                    const ZEntityRef s_SubEntity = s_Factory->GetSubEntity(s_Root.m_pObj, i);

                    // The template's own root is the instance itself.
                    if (!s_SubEntity.GetEntity() || s_SubEntity == s_Root) {
                        continue;
                    }

                    if (HasProperty(s_SubEntity, p_Name)) {
                        return s_SubEntity;
                    }

                    const auto s_SubFactory = s_Factory->GetSubEntityBlueprint(i);

                    if (s_SubFactory && s_SubFactory->GetSubEntitiesCount() > 0) {
                        s_Next.emplace(s_SubFactory, s_SubEntity);
                    }
                }
            }

            s_Roots = std::move(s_Next);
        }

        Logger::Warn(
            "[NavKitSDKMod] NavKit export: found no {} on '{}' or in its template{}.", p_Name,
            Plugin()->GetEntityName(p_Entity), FindBlueprintFactory(p_Entity) ? "" : " (its blueprint was not found)"
        );
        return p_Entity;
    }
}

namespace {
    // Whether the entity is in the instance: the instance's root is its logical parent or owner, or theirs.
    bool IsInInstance(const ZEntityRef p_Entity, const ZEntityRef p_Instance) {
        ZEntityRef s_Entity = p_Entity;

        for (int i = 0; i < 8 && s_Entity; ++i) {
            if (s_Entity.GetOwningEntity() == p_Instance || s_Entity.GetLogicalParent() == p_Instance) {
                return true;
            }

            s_Entity = s_Entity.GetLogicalParent();
        }

        return false;
    }

    // The entity with the property that a template reference stands for, and how it was found.
    std::pair<ZEntityRef, const char*> ResolveTemplateReference(
        const ZEntityRef p_Ref, const std::string_view p_Name, const std::vector<ZEntityRef>& p_SceneEntities
    ) {
        // The scene's entities of the type the reference should be: the reference is one of them, or, when it is an
        // instance of a template such as the game's scatter_foliage.template materials, one of them is inside it. The
        // instance's root may list the property without its value, so the type decides, not the property.
        if (std::ranges::contains(p_SceneEntities, p_Ref)) {
            return {p_Ref, "direct"};
        }

        for (const ZEntityRef& s_Entity : p_SceneEntities) {
            if (s_Entity && IsInInstance(s_Entity, p_Ref)) {
                return {s_Entity, "template"};
            }
        }

        const ZEntityRef s_Found = FindEntityWithProperty(p_Ref, p_Name);

        return {s_Found, s_Found != p_Ref ? "factory" : HasProperty(p_Ref, p_Name) ? "direct" : "notFound"};
    }

    std::vector<ZEntityRef> SceneEntitiesOfType(const std::string& p_Type) {
        std::vector<ZEntityRef> s_Entities;

        for (const auto& s_Entity : Plugin()->FindEntitiesByType(p_Type, "") | std::views::elements<2>) {
            s_Entities.push_back(s_Entity);
        }

        return s_Entities;
    }
}

// The scatter materials of a ZScatterContainerEntity: how the meshes they scatter are spread, turned and sized.
void SceneJson::WriteScatterMaterials(
    std::ostream& p_Stream, ZEntityRef p_Container, const std::vector<ZEntityRef>& p_SceneMaterials,
    const std::vector<ZEntityRef>& p_ScenePrimitives
) {
    p_Stream << "," << write_json("materials") << ":[";
    bool s_First = true;

    for (const auto& s_MaterialRef : ReadEntityRefArrayProperty(p_Container, "Materials")) {
        if (!s_MaterialRef) {
            continue;
        }

        // The ZScatterMaterialEntity: an instance's aliased properties, such as its density, reach it too.
        const auto [s_Material, s_Source] =
            ResolveTemplateReference(s_MaterialRef, "m_MaterialPrimitives", p_SceneMaterials);

        p_Stream << (s_First ? "{" : ",{");
        s_First = false;
        // How the material was found, to tell why a material has no meshes.
        p_Stream << write_json("source") << ":" << write_json(std::string(s_Source)) << ",";
        p_Stream << write_json("density") << ":" << write_json(ReadProperty<float32>(s_Material, "m_fDensity", 0.f));
        p_Stream << "," << write_json("cutoffDistance") << ":"
            << write_json(ReadProperty<float32>(s_Material, "m_fCutoffDistance", 0.f));
        p_Stream << "," << write_json("scaleBeginDistance") << ":"
            << write_json(ReadProperty<float32>(s_Material, "m_fScaleBeginDistance", 0.f));
        p_Stream << "," << write_json("surfaceAdherence") << ":"
            << write_json(ReadProperty<float32>(s_Material, "m_fSurfaceAdherence", 0.f));
        p_Stream << "," << write_json("bend") << ":"
            << (ReadProperty<bool>(s_Material, "m_bBend", false) ? "true" : "false");
        p_Stream << "," << write_json("bendConstraint") << ":"
            << write_json(ReadProperty<float32>(s_Material, "m_fBendContraint", 0.f));
        p_Stream << "," << write_json("primitives") << ":[";
        bool s_FirstPrimitive = true;

        for (const auto& s_PrimitiveRef : ReadEntityRefArrayProperty(s_Material, "m_MaterialPrimitives")) {
            const ZEntityRef s_Primitive =
                ResolveTemplateReference(s_PrimitiveRef, "Primitive", p_ScenePrimitives).first;
            const auto s_Prim = s_Primitive ? ReadResourceHash(s_Primitive, "Primitive") : std::string();

            if (s_Prim.empty()) {
                continue;
            }

            p_Stream << (s_FirstPrimitive ? "{" : ",{");
            s_FirstPrimitive = false;
            p_Stream << write_json("prim") << ":" << write_json(s_Prim);
            p_Stream << "," << write_json("minSize") << ":"
                << write_json(ReadProperty<float32>(s_Primitive, "m_fMinSize", 1.f));
            p_Stream << "," << write_json("maxSize") << ":"
                << write_json(ReadProperty<float32>(s_Primitive, "m_fMaxSize", 1.f));
            p_Stream << "," << write_json("weight") << ":"
                << write_json(ReadProperty<float32>(s_Primitive, "m_fWeight", 1.f));
            p_Stream << "," << write_json("baseRotation") << ":";
            WriteSVector3(p_Stream, ReadProperty<SVector3>(s_Primitive, "m_vBaseRotation", SVector3(0.f, 0.f, 0.f)));
            p_Stream << "," << write_json("randomRotation") << ":";
            WriteSVector3(p_Stream, ReadProperty<SVector3>(s_Primitive, "m_vRandomRotation", SVector3(0.f, 0.f, 0.f)));
            p_Stream << "}";
        }

        p_Stream << "]}";
    }

    p_Stream << "]";
}

// The ZScatterContainerEntity entities, which scatter small meshes such as grass over the ground, with the SCDA
// resource that holds where each one is, if they have one. NavKit reads the tall grass from those for the map GFX it
// builds, and builds the SCDAs of its own scatter boxes from the materials.
std::vector<std::string> SceneJson::WriteScattersJson(const SceneEntities& p_ScatterEntities) {
    std::vector<std::string> s_Scatters;

    if (p_ScatterEntities.empty()) {
        return s_Scatters;
    }

    const auto s_SceneMaterials = SceneEntitiesOfType("ZScatterMaterialEntity");
    const auto s_ScenePrimitives = SceneEntitiesOfType("ZScatterMaterialPrimitiveEntity");

    for (const auto& s_Entity : p_ScatterEntities | std::views::elements<2>) {
        std::ostringstream s_Stream;
        s_Stream << "{";
        WriteEntityIdentity(s_Stream, s_Entity);
        s_Stream << write_json("transform") << ":";
        WriteWorldMatrix(s_Stream, s_Entity);
        // m_vSize is the container's half extents.
        s_Stream << "," << write_json("halfSize") << ":";
        WriteTypedProperty<SVector3>(s_Stream, s_Entity, "m_vSize", [&](const SVector3& p_Size) {
            WriteSVector3(s_Stream, p_Size);
        });
        s_Stream << "," << write_json("scatterData") << ":" << write_json(ReadResourceHash(s_Entity, "m_ScatterData"));
        s_Stream << "," << write_json("seed") << ":" << ReadProperty<uint32>(s_Entity, "m_nRandomSeed", 0);

        // The entity that has the container's template as its type, which is what differs between two of them.
        if (const auto s_Owner = s_Entity.GetOwningEntity()) {
            s_Stream << "," << write_json("instance") << ":{" << write_json("id") << ":"
                << write_json(std::format("{:016x}", s_Owner->GetType()->m_nEntityID)) << "," << write_json("name")
                << ":" << write_json(Plugin()->GetEntityName(s_Owner, false)) << "}";
        }

        WriteScatterMaterials(s_Stream, s_Entity, s_SceneMaterials, s_ScenePrimitives);
        s_Stream << "}";
        s_Scatters.push_back(s_Stream.str());
    }

    return s_Scatters;
}

namespace {
    // SVoxelSpaceBakeOptions, which the SDK does not define: the size of a voxel and of the cells of the octree.
    struct VoxelSpaceBakeOptions {
        float32 fVoxelSize;
        SVector2 vSVOCellSize;
    };

    static_assert(sizeof(VoxelSpaceBakeOptions) == 0xC);
}

// The ZVoxelSpaceEntity entities: boxes of air that flying agents such as drones find their way through, with the VOXL
// resource that holds the octree of that air. NavKit draws the VOXLs in the box and builds new ones from the GLB.
std::vector<std::string> SceneJson::WriteLightsJson(const SceneEntities& p_LightEntities) {
    std::vector<std::string> s_Lights;

    // Each light with all its properties, as their names and types differ between the games: NavKit reads the ones it
    // knows, such as m_eLightType, m_diffuseColor and m_fDiffusePower, to light the scene it draws.
    for (const auto& s_Entity : p_LightEntities | std::views::elements<2>) {
        std::ostringstream s_Stream;
        s_Stream << "{";
        WriteEntityIdentity(s_Stream, s_Entity);
        s_Stream << write_json("transform") << ":";
        WriteWorldMatrix(s_Stream, s_Entity);
        s_Stream << "," << write_json("properties") << ":";
        WriteEntityProperties(s_Stream, s_Entity);
        s_Stream << "}";
        s_Lights.push_back(s_Stream.str());
    }

    return s_Lights;
}

namespace {
    // The PRIM an entity draws, from its m_ResourceID, such as a ZGeomEntity's or a ZLinkedEntity's, or from the
    // property of the name given. -1 when it has none, or its resource is no PRIM.
    ZResourceIndex FindPrimResourceIndex(const ZEntityRef p_Entity, const std::string_view p_Name = "m_ResourceID") {
        const auto s_Value = p_Entity.GetProperty<ZResourcePtr>(ZString(p_Name));

        if (const IType* s_Type = TypeInfoOf(s_Value); s_Value.IsEmpty() || !s_Type || !s_Type->IsResource()) {
            return ZResourceIndex(-1);
        }

        const auto* s_Resource = static_cast<const ZResourcePtr*>(s_Value.GetData());
        const ZResourceIndex s_Index = NK_RESOURCE_INDEX(*s_Resource);

        if (s_Index.val < 0) {
            return ZResourceIndex(-1);
        }

        // The type is its four letters, in either order.
        const auto s_ResourceType = (*NK_GLOBALS()->ResourceContainer)->m_resources[s_Index.val].resourceType;

        return s_ResourceType == 'PRIM' || s_ResourceType == 'MIRP' ? s_Index : ZResourceIndex(-1);
    }

#if defined(NAVKIT_GAME_HM3)
    std::string FormatGuid(const ZGuid& p_Guid) {
        return std::format(
            "{:08x}-{:04x}-{:04x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}", p_Guid.data1, p_Guid.data2,
            p_Guid.data3, p_Guid.data4[0], p_Guid.data4[1], p_Guid.data4[2], p_Guid.data4[3], p_Guid.data4[4],
            p_Guid.data4[5], p_Guid.data4[6], p_Guid.data4[7]
        );
    }

    // A mesh of an actor. The materials are set when the outfit changes some of the PRIM's.
    struct ActorMesh {
        ZEntityRef Entity;
        ZResourceIndex Prim;
        ZEntityRef Placement; // the entity it is drawn at
        std::map<std::string, ZEntityRef> Materials; // the entities that change them, by the hash of the MATI
    };

    // The MATI that each material entity's blueprint (MATB) is for, by its hash. The blueprint doesn't tell, but the
    // MATT that refers to it refers to the MATI too.
    std::map<uint64_t, std::string> FindMaterialsOfBlueprints() {
        std::map<uint64_t, std::string> s_Materials;
        auto* s_Container = *NK_GLOBALS()->ResourceContainer;

        for (size_t i = 0; i < s_Container->m_resources.size(); ++i) {
            const auto& s_Info = s_Container->m_resources[i];

            if (s_Info.resourceType != 'MATT' && s_Info.resourceType != 'TTAM') {
                continue;
            }

            TArray<uint8_t> s_Flags;
            TArray<ZResourceIndex> s_Indices;
            NK_FUNCTIONS()->ZResourceContainer_GetResourceReferences->Call(
                s_Container, ZResourceIndex(static_cast<int32_t>(i)), s_Indices, s_Flags
            );

            uint64_t s_Blueprint = 0;
            std::string s_Material;

            for (const auto s_Index : s_Indices) {
                if (s_Index.val < 0) {
                    continue;
                }

                const auto& s_Reference = s_Container->m_resources[s_Index.val];

                if (s_Reference.resourceType == 'MATB' || s_Reference.resourceType == 'BTAM') {
                    s_Blueprint = s_Reference.rid.GetID();
                }
                else if (s_Reference.resourceType == 'MATI' || s_Reference.resourceType == 'ITAM') {
                    s_Material = std::format("{:016X}", s_Reference.rid.GetID());
                }
            }

            if (s_Blueprint && !s_Material.empty()) {
                s_Materials[s_Blueprint] = s_Material;
            }
        }

        return s_Materials;
    }

    // The texture a material entity gives its material, or an empty string.
    std::string ReadTextureHash(const ZEntityRef p_Entity, const std::string_view p_Name) {
        const auto s_Value = p_Entity.GetProperty<bool>(ZString(p_Name));
        const auto* s_Rid = static_cast<const ZRuntimeResourceID*>(
            FindValueOfType(s_Value, "ZRuntimeResourceID", sizeof(ZRuntimeResourceID))
        );

        if (!s_Rid || s_Rid->m_IDHigh == 0xFFFFFFFF || s_Rid->GetID() == 0) {
            return {};
        }

        return std::format("{:016X}", s_Rid->GetID());
    }

    // The color a material entity tints the diffuse texture of its material with, unless it is white.
    std::optional<std::array<float, 3>> ReadTint(const ZEntityRef p_Entity) {
        const auto s_Value = p_Entity.GetProperty<bool>(ZString("Diffuse_Color_01_Value"));
        const auto* s_Color = static_cast<const float*>(FindValueOfType(s_Value, "SColorRGB", sizeof(float) * 3));

        if (!s_Color || (s_Color[0] >= 1.f && s_Color[1] >= 1.f && s_Color[2] >= 1.f)) {
            return std::nullopt;
        }

        return std::array{ s_Color[0], s_Color[1], s_Color[2] };
    }

    using MaterialEntities = std::map<std::string, ZEntityRef>; // by the hash of the MATI they change

    // The body parts in an outfit, such as its head, hands and jacket. They have no place of their own, as the actor's
    // bones move them, so they are found among the entities of the outfit's templates and not by their transforms.
    // Each body part's template has the entities of the materials it changes next to its mesh, as those of the hats and
    // the like have. p_TemplateMaterials gets those of each entity.
    void FindBodyParts(ZEntityBlueprintFactoryBase* p_Factory, const ZEntityRef p_Root, const ZEntityRef p_Placement,
        const std::map<uint64_t, std::string>& p_BlueprintMaterials, int p_Depth, std::set<ZEntityImpl*>& p_Visited,
        std::map<ZEntityImpl*, MaterialEntities>& p_TemplateMaterials, std::vector<ActorMesh>& p_Meshes) {
        std::vector<ActorMesh> s_Parts;
        std::vector<ZEntityImpl*> s_Entities;
        MaterialEntities s_MaterialEntities;

        for (int i = 0; i < p_Factory->GetSubEntitiesCount(); ++i) {
            const ZEntityRef s_SubEntity = p_Factory->GetSubEntity(p_Root.m_pObj, i);
            const auto s_SubFactory = p_Factory->GetSubEntityBlueprint(i);

            if (!s_SubEntity || !s_SubEntity.GetEntity() || !s_SubEntity->GetType()) {
                continue;
            }

            if (s_SubFactory && s_SubFactory->IsRenderMaterialEntityBlueprintFactory()) {
                if (const auto s_It = p_BlueprintMaterials.find(s_SubFactory->m_ridResource.GetID());
                    s_It != p_BlueprintMaterials.end()) {
                    s_MaterialEntities[s_It->second] = s_SubEntity;
                }

                continue;
            }

            const bool s_IsRoot = s_SubEntity == p_Root;
            s_Entities.push_back(s_SubEntity.GetEntity());

            // The root of a body part's template has the PRIM too, as an alias of its mesh's.
            if (s_SubFactory && s_SubFactory->GetSubEntitiesCount() > 0 && p_Depth < 6 &&
                (!s_IsRoot || s_SubFactory != p_Factory)) {
                FindBodyParts(
                    s_SubFactory, s_SubEntity, p_Placement, p_BlueprintMaterials, p_Depth + 1, p_Visited, p_TemplateMaterials,
                    s_Parts
                );
            }

            if (s_IsRoot) {
                continue;
            }

            if (const auto s_Prim = FindPrimResourceIndex(s_SubEntity, "m_pMeshResource");
                s_Prim.val >= 0 && !(s_SubFactory && s_SubFactory->IsTemplateEntityBlueprintFactory()) &&
                p_Visited.insert(s_SubEntity.GetEntity()).second) {
                s_Parts.push_back({ s_SubEntity, s_Prim, p_Placement, {} });
            }
        }

        for (auto& s_Part : s_Parts) {
            // The materials nearest to the mesh come first.
            s_Part.Materials.insert(s_MaterialEntities.begin(), s_MaterialEntities.end());
            p_Meshes.push_back(std::move(s_Part));
        }

        for (auto* s_Entity : s_Entities) {
            p_TemplateMaterials[s_Entity].insert(s_MaterialEntities.begin(), s_MaterialEntities.end());
        }
    }

    // The materials of the actor's mesh, in the order of its PRIM's, when the outfit gives some of them other textures or
    // a tint.
    // Each that differs is added to the scene's under a name of its own. Empty when the mesh has its PRIM's materials.
    std::vector<std::string> FindChangedMaterials(const ActorMesh& p_Mesh, const std::vector<std::string>& p_PrimMatis,
        std::map<std::string, NavKitMatiTextures>& p_MatiTextures) {
        std::vector<std::string> s_Materials = p_PrimMatis;
        bool s_Changed = false;

        for (auto& s_Material : s_Materials) {
            const auto s_Entity = p_Mesh.Materials.find(s_Material);
            const auto s_Base = p_MatiTextures.find(s_Material);

            if (s_Entity == p_Mesh.Materials.end() || s_Base == p_MatiTextures.end()) {
                continue;
            }

            NavKitMatiTextures s_Textures = s_Base->second;
            bool s_Differs = false;

            for (const auto& [s_Name, s_Hash] : {
                std::pair<std::string, std::string&>{ "Texture2D_01", s_Textures.m_DiffuseTextureHash },
                std::pair<std::string, std::string&>{ "Texture2DNormal_01", s_Textures.m_NormalTextureHash },
                std::pair<std::string, std::string&>{ "Texture2D_03", s_Textures.m_SpecularTextureHash },
            }) {
                if (!ReadProperty<bool>(s_Entity->second, s_Name + "_enab", true)) {
                    continue;
                }

                if (const std::string s_Texture = ReadTextureHash(s_Entity->second, s_Name);
                    !s_Texture.empty() && s_Texture != s_Hash) {
                    s_Hash = s_Texture;
                    s_Differs = true;
                }
            }

            if (const auto s_Tint = ReadTint(s_Entity->second)) {
                s_Textures.m_Color = s_Tint;
                s_Differs = true;
            }

            if (s_Differs) {
                const auto s_Color = s_Textures.m_Color.value_or(std::array{ 1.f, 1.f, 1.f });
                s_Material += std::format(
                    "-{:016X}", std::hash<std::string>{}(
                        s_Textures.m_DiffuseTextureHash + s_Textures.m_NormalTextureHash +
                        s_Textures.m_SpecularTextureHash +
                        std::format("{},{},{}", s_Color[0], s_Color[1], s_Color[2])
                    )
                );
                p_MatiTextures[s_Material] = s_Textures;
                s_Changed = true;
            }
        }

        return s_Changed ? s_Materials : std::vector<std::string>();
    }

    // The entities attached to the actor that draw a PRIM: the body parts of its outfit, its hat or glasses, and what
    // it carries. They are made from its outfit when it spawns, so they are in no brick and not in the entity tree.
    void FindActorMeshes(ZSpatialEntity* p_Spatial, const std::map<uint64_t, std::string>& p_BlueprintMaterials,
        int p_Depth, std::set<ZEntityImpl*>& p_Visited,
        std::map<ZEntityImpl*, MaterialEntities>& p_TemplateMaterials, std::vector<ActorMesh>& p_Meshes) {
        for (ZSpatialEntity* s_Child = p_Spatial ? p_Spatial->m_pTransformChildren : nullptr; s_Child;
             s_Child = s_Child->m_pTransformNext) {
            if (!p_Visited.insert(s_Child).second) {
                continue;
            }

            ZEntityRef s_ChildRef;
            s_Child->GetID(s_ChildRef);

            if (s_ChildRef) {
                // Hidden ones are no part of how the character looks, such as the shapes of 47's effects.
                if (const auto s_Prim = FindPrimResourceIndex(s_ChildRef); s_Prim.val >= 0 && s_Child->m_bVisible) {
                    p_Meshes.push_back({ s_ChildRef, s_Prim, s_ChildRef, {} });
                }

                if (const auto s_Factory = s_ChildRef.GetBlueprintFactory()) {
                    FindBodyParts(
                        s_Factory, s_ChildRef, s_ChildRef, p_BlueprintMaterials, 0, p_Visited, p_TemplateMaterials,
                        p_Meshes
                    );
                }
            }

            if (p_Depth < 8) {
                FindActorMeshes(
                    s_Child, p_BlueprintMaterials, p_Depth + 1, p_Visited, p_TemplateMaterials, p_Meshes
                );
            }
        }
    }
#endif
}

// The scene's actors where they stand now, with what they wear: a camera sequence is framed on them. Their meshes are
// in the pose they are modelled in, as the game keeps the bones of its characters to itself.
std::vector<std::string> SceneJson::WriteActorsJson(
    std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
    std::map<std::string, std::vector<std::string>>& p_PrimMatis
) {
    std::vector<std::string> s_Actors;

#if defined(NAVKIT_GAME_HM3)
    if (!Globals::ActorManager) {
        return s_Actors;
    }

    const auto s_BlueprintMaterials = FindMaterialsOfBlueprints();

    struct Character {
        ZEntityRef Entity;
        ZEntityRef Body;
        std::string Name;
        ZRepositoryID Outfit;
        int Charset = 0;
        int Variation = 0;
        bool Alive = true;
    };

    const auto s_WriteCharacter = [&](const Character& p_Character) {
        const auto& [s_Entity, s_Body, s_Name, s_Outfit, s_Charset, s_Variation, s_Alive] = p_Character;
        std::vector<ActorMesh> s_Meshes;
        std::set<ZEntityImpl*> s_Visited;
        std::map<ZEntityImpl*, MaterialEntities> s_TemplateMaterials;

        if (s_Body) {
            s_Visited.insert(s_Body.GetEntity());
        }

        FindActorMeshes(
            s_Entity.QueryInterface<ZSpatialEntity>(), s_BlueprintMaterials, 0, s_Visited, s_TemplateMaterials,
            s_Meshes
        );

        for (auto& s_Mesh : s_Meshes) {
            if (const auto s_It = s_TemplateMaterials.find(s_Mesh.Entity.GetEntity());
                s_It != s_TemplateMaterials.end()) {
                s_Mesh.Materials.insert(s_It->second.begin(), s_It->second.end());
            }
        }

        // The actor's own mesh is a plain blue figure that the game hides behind the outfit. It only stands in for an
        // actor without one.
        if (s_Body && std::ranges::none_of(s_Meshes, [](const ActorMesh& p_Mesh) {
            return FindPrimResourceIndex(p_Mesh.Entity, "m_pMeshResource").val >= 0;
        })) {
            if (const auto s_Prim = FindPrimResourceIndex(s_Body); s_Prim.val >= 0) {
                s_Meshes.insert(s_Meshes.begin(), { s_Body, s_Prim, s_Body, {} });
            }
        }

        std::ostringstream s_Stream;
        s_Stream << "{";
        WriteEntityIdentity(s_Stream, s_Entity);
        s_Stream << write_json("actorName") << ":" << write_json(s_Name) << ",";
        s_Stream << write_json("outfit") << ":" << write_json(FormatGuid(s_Outfit)) << ",";
        s_Stream << write_json("charset") << ":" << s_Charset << ",";
        s_Stream << write_json("variation") << ":" << s_Variation << ",";
        s_Stream << write_json("alive") << ":" << (s_Alive ? "true" : "false") << ",";
        s_Stream << write_json("transform") << ":";
        WriteWorldMatrix(s_Stream, s_Entity);
        s_Stream << "," << write_json("meshes") << ":[";

        bool s_FirstMesh = true;

        for (const auto& s_Mesh : s_Meshes) {
            const std::string s_PrimHash = NavKitSDKMod::CollectPrimMaterials(
                s_Mesh.Prim, p_MatiTextures, p_PrimMatis
            );
            const auto s_Materials = FindChangedMaterials(s_Mesh, p_PrimMatis[s_PrimHash], p_MatiTextures);
            s_Stream << (s_FirstMesh ? "{" : ",{");
            s_FirstMesh = false;
            s_Stream << write_json("primHash") << ":" << write_json(s_PrimHash) << ",";
            s_Stream << write_json("name") << ":" << write_json(Plugin()->GetEntityName(s_Mesh.Entity, false)) << ",";

            if (!s_Materials.empty()) {
                s_Stream << write_json("matiHashes") << ":[";

                for (size_t i = 0; i < s_Materials.size(); ++i) {
                    s_Stream << (i ? "," : "") << write_json(s_Materials[i]);
                }

                s_Stream << "],";
            }

            s_Stream << write_json("transform") << ":";
            WriteWorldMatrix(s_Stream, s_Mesh.Placement);
            s_Stream << "}";
        }

        s_Stream << "]}";
        s_Actors.push_back(s_Stream.str());
    };

    // 47 is no ZActor, but camera sequences have him in them as they do the others.
    if (const auto s_Player = SDK()->GetLocalPlayer(); s_Player.m_entityRef && s_Player.m_pInterfaceRef) {
        const auto* s_Hitman = s_Player.m_pInterfaceRef;
        s_WriteCharacter({
            .Entity = s_Player.m_entityRef,
            .Body = s_Hitman->m_pGeomLinkedEntityInterface.m_entityRef,
            .Name = "Agent 47",
            .Outfit = s_Hitman->m_rOutfitKit ? s_Hitman->m_rOutfitKit.m_pInterfaceRef->m_sId : ZRepositoryID(),
            .Charset = s_Hitman->m_nOutfitCharset,
            .Variation = s_Hitman->m_nOutfitVariation,
        });
    }

    for (const auto& s_ActorRef : Globals::ActorManager->m_activatedActors) {
        ZActor* s_Actor = s_ActorRef.m_pInterfaceRef;

        // Actors that are not enabled are the game's spare ones, kept out of the level until a crowd or a spawner
        // needs them.
        if (!s_Actor || !s_ActorRef.m_entityRef || !s_Actor->m_bEnabled) {
            continue;
        }

        s_WriteCharacter({
            .Entity = s_ActorRef.m_entityRef,
            .Body = s_Actor->m_pInventoryHandler
                ? s_Actor->m_pInventoryHandler->m_rLinkedEntity.m_entityRef : ZEntityRef(),
            .Name = s_Actor->m_sActorName.c_str(),
            .Outfit = s_Actor->m_OutfitRepositoryID,
            .Charset = s_Actor->m_nOutfitCharset,
            .Variation = s_Actor->m_nOutfitVariation,
            .Alive = s_Actor->m_bAlive,
        });
    }

    Logger::Info("[NavKitSDKMod] Found {} actors.", s_Actors.size());
#endif

    return s_Actors;
}

std::vector<std::string> SceneJson::WriteTerrainsJson(const SceneEntities& p_TerrainEntities) {
    std::vector<std::string> s_Terrains;

    // 007 First Light's landscapes, which are no meshes: their heights are in the TDPKs that their TDAT lists. HITMAN 3
    // has none.
    for (const auto& s_Entity : p_TerrainEntities | std::views::elements<2>) {
        std::string s_TerrainData = ReadResourceHash(s_Entity, "m_ResourceID");

        if (s_TerrainData.empty()) {
            const auto s_Value = s_Entity.GetProperty<bool>("m_ResourceID");

            if (const void* s_Data = FindValueOfType(s_Value, "ZRuntimeResourceID", sizeof(ZRuntimeResourceID))) {
                const auto* s_Rid = static_cast<const ZRuntimeResourceID*>(s_Data);
                s_TerrainData = std::format("{:08X}{:08X}", s_Rid->m_IDHigh, s_Rid->m_IDLow);
            }
        }

        const auto s_Collision = s_Entity.GetProperty<bool>("m_eCollisionStrategy");
        const void* s_Strategy = FindValueOfType(s_Collision, "TerrainTypes.ECollisionStrategy", sizeof(int8_t));

        std::ostringstream s_Stream;
        s_Stream << "{";
        WriteEntityIdentity(s_Stream, s_Entity);
        s_Stream << write_json("transform") << ":";
        WriteWorldMatrix(s_Stream, s_Entity);
        s_Stream << "," << write_json("terrainData") << ":" << write_json(s_TerrainData);
        s_Stream << "," << write_json("chunksX") << ":" << ReadProperty<uint32>(s_Entity, "m_nNumChunksX", 1);
        s_Stream << "," << write_json("chunksY") << ":" << ReadProperty<uint32>(s_Entity, "m_nNumChunksY", 1);
        s_Stream << "," << write_json("pointDistance") << ":"
            << ReadTerrainPointDistance(s_Entity, "m_eTessellation");
        s_Stream << "," << write_json("collisionPointDistance") << ":"
            << ReadTerrainPointDistance(s_Entity, "m_ePhysicsTess");
        // 0 is CS_NO_COLLISION.
        s_Stream << "," << write_json("hasCollision") << ":"
            << (s_Strategy && *static_cast<const int8_t*>(s_Strategy) != 0 ? "true" : "false");
        s_Stream << "}";
        s_Terrains.push_back(s_Stream.str());
    }

    return s_Terrains;
}

std::vector<std::string> SceneJson::WriteVoxelSpacesJson(const SceneEntities& p_VoxelSpaceEntities) {
    std::vector<std::string> s_VoxelSpaces;

    for (const auto& s_Entity : p_VoxelSpaceEntities | std::views::elements<2>) {
        std::ostringstream s_Stream;
        s_Stream << "{";
        WriteEntityIdentity(s_Stream, s_Entity);
        s_Stream << write_json("transform") << ":";
        WriteWorldMatrix(s_Stream, s_Entity);
        // m_vGlobalSize is the box's full size.
        s_Stream << "," << write_json("globalSize") << ":";
        WriteTypedProperty<SVector3>(s_Stream, s_Entity, "m_vGlobalSize", [&](const SVector3& p_Size) {
            WriteSVector3(s_Stream, p_Size);
        });
        s_Stream << "," << write_json("voxelData") << ":"
            << write_json(ReadResourceHash(s_Entity, "m_pVoxelDataResource"));

        // Reading it as bool, as ZVariant needs a type the game has registered; the property's own type replaces that.
        const auto s_BakeOptions = s_Entity.GetProperty<bool>("m_sBakeOptions");

        if (!s_BakeOptions.IsEmpty()) {
            const auto* s_Type = TypeInfoOf(s_BakeOptions);

            if (s_Type && s_Type->pszTypeName && std::string_view(s_Type->pszTypeName) == "SVoxelSpaceBakeOptions" &&
                s_Type->m_nTypeSize == sizeof(VoxelSpaceBakeOptions)) {
                const auto* s_Options = static_cast<const VoxelSpaceBakeOptions*>(s_BakeOptions.GetData());
                s_Stream << "," << write_json("voxelSize") << ":" << write_json(s_Options->fVoxelSize);
                s_Stream << "," << write_json("svoCellSize") << ":{" << write_json("x") << ":"
                    << write_json(s_Options->vSVOCellSize.x) << "," << write_json("y") << ":"
                    << write_json(s_Options->vSVOCellSize.y) << "}";
            }
        }

        s_Stream << "}";
        s_VoxelSpaces.push_back(s_Stream.str());
    }

    return s_VoxelSpaces;
}

SceneJson::CrowdsJson SceneJson::WriteCrowdsJson(
    const SceneEntities& p_VolumeBoxEntities, const SceneEntities& p_VolumeSphereEntities
) {
    const auto s_VolumeShapeEntities = Plugin()->FindEntitiesByType("ZVolumeShapeEntity", "00A69EDD9DF220A8");
    const auto s_CrowdEntities = Plugin()->FindEntitiesByType("ZCrowdEntity", "00D97E3F727E82CB");

    const auto s_BuildIndexMap = [](const SceneEntities& p_Entities) {
        EntityIndexMap s_Indices;

        for (size_t i = 0; i < p_Entities.size(); ++i) {
            s_Indices.emplace(std::get<2>(p_Entities[i]).m_pObj, i);
        }

        return s_Indices;
    };

    const CrowdVolumeIndices s_VolumeIndices {
        s_BuildIndexMap(p_VolumeBoxEntities),
        s_BuildIndexMap(p_VolumeSphereEntities),
        s_BuildIndexMap(s_VolumeShapeEntities)
    };

    CrowdsJson s_Json;

    for (const auto& s_Shape : s_VolumeShapeEntities | std::views::elements<2>) {
        s_Json.VolumeShapes.push_back(WriteVolumeShape(s_Shape));
    }

    for (const auto& s_Crowd : s_CrowdEntities | std::views::elements<2>) {
        s_Json.Crowds.push_back(WriteCrowdEntity(s_Crowd, s_VolumeIndices));
    }

    return s_Json;
}

std::string SceneJson::WriteVolumeShape(ZEntityRef p_Shape) {
    std::ostringstream s_Stream;
    s_Stream << "{";
    WriteEntityIdentity(s_Stream, p_Shape);
    s_Stream << write_json("transform") << ":";
    WriteWorldMatrix(s_Stream, p_Shape);
    s_Stream << ",";
    WriteControlPoints(s_Stream, p_Shape);
    s_Stream << "," << write_json("extrusionHeight") << ":";
    WriteScalarProperty<float32>(s_Stream, p_Shape, "m_fExtrusionHeight");
    s_Stream << "," << write_json("flipSurfaceNormal") << ":";
    WriteScalarProperty<bool>(s_Stream, p_Shape, "m_bFlipSurfaceNormal");
    s_Stream << "," << write_json("closed") << ":";
    WriteScalarProperty<bool>(s_Stream, p_Shape, "m_bIsControlPointsPathClosed");
    s_Stream << "}";
    return s_Stream.str();
}

std::string SceneJson::WriteCrowdEntity(ZEntityRef p_Crowd, const CrowdVolumeIndices& p_VolumeIndices) {
    std::ostringstream s_Stream;
    s_Stream << "{";
    const auto s_Instance = p_Crowd.GetOwningEntity() ? p_Crowd.GetOwningEntity() : p_Crowd;
    WriteEntityIdentity(s_Stream, s_Instance);

    s_Stream << write_json("transform") << ":";
    WriteWorldMatrix(s_Stream, p_Crowd);
    s_Stream << "," << write_json("globalSize") << ":";
    WriteTypedProperty<SVector3>(s_Stream, p_Crowd, "m_vGlobalSize", [&](const SVector3& p_Size) {
        WriteSVector3(s_Stream, p_Size);
    });
    s_Stream << "," << write_json("cellSize") << ":";
    WriteScalarProperty<float32>(s_Stream, p_Crowd, "m_nGridCellSize");
    s_Stream << "," << write_json("navMeshShrink") << ":";
    WriteScalarProperty<float32>(s_Stream, p_Crowd, "m_nGridCellNavMeshShrink");
    s_Stream << "," << write_json("generatorOffset") << ":";
    WriteScalarProperty<float32>(s_Stream, p_Crowd, "m_nGridGeneratorOffset");
    s_Stream << "," << write_json("smoothenExitFlows") << ":";
    WriteScalarProperty<bool>(s_Stream, p_Crowd, "m_bSmoothenExitFlows");
    s_Stream << "," << write_json("flowCandidates") << ":";
    WriteTypedProperty<ECrowdFlowCandidates>(s_Stream, p_Crowd, "m_eFlowCandidates", [&](ECrowdFlowCandidates p_Value) {
        s_Stream << write_json(CrowdFlowCandidatesName(p_Value));
    });

    const auto& [s_Boxes, s_Spheres, s_Shapes] = p_VolumeIndices;
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "exclusionBoxes", "m_aCrowdExclusionBoxes", s_Boxes);
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "inclusionBoxes", "m_aCrowdInclusionBoxes", s_Boxes);
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "panicOnlyBoxes", "m_aCrowdPanicOnlyBoxes", s_Boxes);
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "exclusionSpheres", "m_aCrowdExclusionSpheres", s_Spheres);
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "exclusionShapes", "m_aCrowdExclusionVolumeShapes", s_Shapes);
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "inclusionShapes", "m_aCrowdInclusionVolumeShapes", s_Shapes);
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "panicOnlyShapes", "m_aCrowdPanicOnlyVolumeShapes", s_Shapes);
    WriteCrowdEntityArray(s_Stream, p_Crowd, "teleports", "m_aCrowdTeleports", WriteCrowdTeleport);
    WriteCrowdEntityArray(
        s_Stream, p_Crowd, "groupBoxes", "m_aCrowdGroupBoxes", [&](std::ostream& p_Stream, ZEntityRef p_Group) {
            WriteCrowdGroupBox(p_Stream, p_Group, p_VolumeIndices);
        }
    );
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "flowBoxes", "m_aFlowBoxes", s_Boxes);
    WriteCrowdVolumeIndexArray(s_Stream, p_Crowd, "flowBoxesTwoWay", "m_aFlowBoxesTwoWay", s_Boxes);
    WriteCrowdEntityArray(s_Stream, p_Crowd, "splineFlows", "m_aSplineFlows", WriteSplineFlow);

    s_Stream << "}";
    return s_Stream.str();
}

void SceneJson::WriteEntityTransforms(std::ostream& p_Stream, Quat p_Quat, ZEntityRef p_Entity) {
    if (!p_Entity) {
        p_Stream << "null";
        return;
    }

    p_Stream << "{";

    WriteEntityIdentity(p_Stream, p_Entity);

    // Write transform.
    if (const auto s_Spatial = p_Entity.QueryInterface<ZSpatialEntity>()) {
        const auto s_Trans = s_Spatial->GetObjectToWorldMatrix();

        SMatrix p_Transform = s_Spatial->GetObjectToWorldMatrix();
        const auto s_Decomposed = p_Transform.Decompose();
        p_Stream << write_json("position") << ":";
        WriteVector3(p_Stream, s_Decomposed.Position.x, s_Decomposed.Position.y, s_Decomposed.Position.z);
        p_Stream << ",";
    }
    p_Stream << write_json("rotation") << ":";
    WriteQuat(p_Stream, p_Quat.m.x, p_Quat.m.y, p_Quat.m.z, p_Quat.m.w);

    //Write the BBox info for the gates
    auto* s_Gate = p_Entity.QueryInterface<ZGateEntity>();
    if (s_Gate) {
        p_Stream << ",";
        p_Stream << write_json("bboxCenter") << ":";
        WriteVector3(p_Stream, s_Gate->m_vCenter.x, s_Gate->m_vCenter.y, s_Gate->m_vCenter.z);
        p_Stream << ",";
        p_Stream << write_json("bboxHalfSize") << ":";
        WriteVector3(p_Stream, s_Gate->m_vHalfSize.x, s_Gate->m_vHalfSize.y, s_Gate->m_vHalfSize.z);
        WriteGateRooms(p_Stream, *s_Gate);
    }
    //Same for the AIAreas
    auto* s_AiArea = p_Entity.QueryInterface<ZAIAreaEntity>();
    if (s_AiArea) {
        //We go up the logical parent chain until we reach a ZAIAreaEntity or a ZAIAreaWorldEntity, as some have ZEntity as logical parents
        std::vector<std::string> parents = std::vector<std::string>();
        ZEntityRef parentRef = p_Entity.GetLogicalParent();

        while (parentRef.m_pObj) {
            parents.push_back(Plugin()->GetEntityName(parentRef));
            if (parentRef.QueryInterface<ZAIAreaEntityBase>())
                break;
            parentRef = parentRef.GetLogicalParent();
        }

        p_Stream << ",";
        p_Stream << write_json("logicalParent") << ":[";
        for (auto i = 0; i < parents.size(); i++) {
            if (i)
                p_Stream << ",";
            p_Stream << write_json(parents[i]);
        }
        p_Stream << "]";

        p_Stream << ",";
        p_Stream << write_json("areaVolumeNames") << ":[";
        for (auto i = 0; i < s_AiArea->m_aAreaVolumes.size(); i++) {
            if (i)
                p_Stream << ",";
            p_Stream << write_json(Plugin()->GetEntityName(s_AiArea->m_aAreaVolumes[i].m_entityRef));
        }
        p_Stream << "]";
    }

    std::unordered_map<std::string_view, std::string> propNameToFieldName = {
        {"m_PrimitiveScale", "scale"},
        {"m_eType", "type"},
        {"m_vGlobalSize", "scale"},
        {"m_vRoomMin", "roomExtentMin"},
        {"m_vRoomMax", "roomExtentMax"},
        {"m_rParentArea", "parent"},
        {"m_fRadius", "radius"},
        {"m_aInclusions", "inclusions"},
        {"m_nGroupSize", "groupSize"}
    };
    bool s_IsMapSpaceConfig = false;

    if (const auto s_EntityType = p_Entity->GetType(); s_EntityType && s_EntityType->m_pPropertyData) {
        for (uint32_t i = 0; i < s_EntityType->m_pPropertyData->size(); ++i) {
            SPropertyData* s_Property = &(*s_EntityType->m_pPropertyData)[i];
            const auto* s_PropertyInfo = s_Property->GetPropertyInfo();

            if (!s_PropertyInfo ||
                !s_PropertyInfo->m_propertyInfo.m_Type ||
                !s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()) {
                continue;
            }

            if (s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsResource() ||
                s_PropertyInfo->m_nPropertyID != s_Property->m_nPropertyID) {
                // Some properties don't have a name for some reason. Try to find using RL.

                if (const auto [s_data, s_size] = RL_GetPropertyName(s_Property->m_nPropertyID); s_size > 0) {
                    auto s_PropertyNameView = std::string_view(s_data, s_size);
                    if (propNameToFieldName.count(s_PropertyNameView)) {
                        s_IsMapSpaceConfig |= s_PropertyNameView == "m_aInclusions";
                        p_Stream << ",";
                        p_Stream << write_json(propNameToFieldName.at(s_PropertyNameView)) << ":";
                        WriteProperty(p_Stream, p_Entity, s_Property);
                    }
                }
            }
            else if (s_PropertyInfo->m_pszPropertyName) {
                if (propNameToFieldName.count(s_PropertyInfo->m_pszPropertyName)) {
                    s_IsMapSpaceConfig |= std::string_view(s_PropertyInfo->m_pszPropertyName) == "m_aInclusions";
                    p_Stream << ",";
                    p_Stream << write_json(propNameToFieldName.at(s_PropertyInfo->m_pszPropertyName)) << ":";
                    WriteProperty(p_Stream, p_Entity, s_Property);
                }
            }
        }
    }

    if (s_IsMapSpaceConfig) {
        WriteMapSpaceBounds(p_Stream, p_Entity);
    }

    p_Stream << "}";
}

// The rooms a gate connects, by their IDs, and how it fades what is seen through it.
void SceneJson::WriteGateRooms(std::ostream& p_Stream, const ZGateEntity& p_Gate) {
    const auto s_WriteSide = [&](
        const std::string& p_Side, const TEntityRef<IRoomEntity>& p_Room, const SVector2& p_FadeAngles,
        const float32 p_FadeLength, const float32 p_FadeStart
    ) {
        if (p_Room.m_entityRef) {
            p_Stream << "," << write_json("room" + p_Side) << ":" << write_json(
                std::format("{:016x}", p_Room.m_entityRef->GetType()->m_nEntityID)
            );
        }

        p_Stream << "," << write_json("fadeAngles" + p_Side) << ":{";
        p_Stream << write_json("x") << ":" << write_json(p_FadeAngles.x) << ",";
        p_Stream << write_json("y") << ":" << write_json(p_FadeAngles.y) << "}";
        p_Stream << "," << write_json("fadeLength" + p_Side) << ":" << write_json(p_FadeLength);
        p_Stream << "," << write_json("fadeStart" + p_Side) << ":" << write_json(p_FadeStart);
    };

    s_WriteSide(
        "Left", p_Gate.m_RoomLeft, p_Gate.m_vLeftFadeAngles, p_Gate.m_fLeftFadeLength, p_Gate.m_fLeftFadeStart
    );
    s_WriteSide(
        "Right", p_Gate.m_RoomRight, p_Gate.m_vRightFadeAngles, p_Gate.m_fRightFadeLength, p_Gate.m_fRightFadeStart
    );

    p_Stream << "," << write_json("disableCulling") << ":" << write_json(p_Gate.m_bDisableCulling);
}

// The boxes that add to a room (ZRoomIncludeEntity) or cut from it (ZRoomExcludeEntity), each with its room's ID.
std::vector<std::string> SceneJson::WriteRoomVolumesJson() {
    std::vector<std::string> s_Volumes;

    for (const bool s_IsInclude : { true, false }) {
        const std::string s_Type = s_IsInclude ? "ZRoomIncludeEntity" : "ZRoomExcludeEntity";

        for (const auto& [s_Hashes, s_Quat, s_Entity] : Plugin()->FindEntitiesByType(s_Type, "")) {
            const auto s_Spatial = s_Entity.QueryInterface<ZSpatialEntity>();

            if (!s_Spatial) {
                continue;
            }

            // A volume belongs to the room it is a child of.
            ZEntityRef s_Room = s_Spatial->m_eidParent.m_entityRef;

            if (!s_Room || !s_Room.QueryInterface<ZRoomEntity>()) {
                s_Room = s_Entity.GetLogicalParent();
            }

            while (s_Room && !s_Room.QueryInterface<ZRoomEntity>()) {
                s_Room = s_Room.GetLogicalParent();
            }

            if (!s_Room) {
                continue;
            }

            const auto s_Position = s_Spatial->GetObjectToWorldMatrix().Decompose().Position;
            std::ostringstream s_Stream;
            s_Stream << "{";
            WriteEntityIdentity(s_Stream, s_Entity);
            s_Stream << write_json("room") << ":" << write_json(
                std::format("{:016x}", s_Room->GetType()->m_nEntityID)
            ) << ",";
            s_Stream << write_json("isInclude") << ":" << write_json(s_IsInclude) << ",";
            s_Stream << write_json("position") << ":";
            WriteVector3(s_Stream, s_Position.x, s_Position.y, s_Position.z);
            s_Stream << "," << write_json("rotation") << ":";
            WriteQuat(s_Stream, s_Quat.m.x, s_Quat.m.y, s_Quat.m.z, s_Quat.m.w);
            s_Stream << "," << write_json("size") << ":";
            WriteTypedProperty<SVector3>(s_Stream, s_Entity, "m_vGlobalSize", [&](const SVector3& p_Size) {
                WriteSVector3(s_Stream, p_Size);
            });
            s_Stream << "}";
            s_Volumes.push_back(s_Stream.str());
        }
    }

    return s_Volumes;
}

// The horizontal extent of a ZUIMapSpaceConfig: of its inclusion volumes and of the outlines of the map markers it
// force-includes (Paris's satellite map has only those). NavKit places the map layers it builds by it.
void SceneJson::WriteMapSpaceBounds(std::ostream& p_Stream, ZEntityRef p_Config) {
    SVector2 s_Min(std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
    SVector2 s_Max(std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest());

    // Adds the point with these coordinates in the space of the given axes and origin.
    const auto s_Add = [&](const SMatrix& p_Matrix, float p_X, float p_Y, float p_Z) {
        const float s_X = p_Matrix.XAxis.x * p_X + p_Matrix.YAxis.x * p_Y + p_Matrix.ZAxis.x * p_Z + p_Matrix.Trans.x;
        const float s_Y = p_Matrix.XAxis.y * p_X + p_Matrix.YAxis.y * p_Y + p_Matrix.ZAxis.y * p_Z + p_Matrix.Trans.y;
        s_Min = SVector2(std::min(s_Min.x, s_X), std::min(s_Min.y, s_Y));
        s_Max = SVector2(std::max(s_Max.x, s_X), std::max(s_Max.y, s_Y));
    };

    for (const auto& s_Volume : ReadEntityRefArrayProperty(p_Config, "m_aInclusions")) {
        const auto s_Spatial = s_Volume ? s_Volume.QueryInterface<ZSpatialEntity>() : nullptr;

        if (!s_Spatial) {
            continue;
        }

        const auto s_Property = s_Volume.GetProperty<SVector3>("m_vGlobalSize");
        const SVector3* s_Size = s_Property.IsEmpty() ? nullptr : s_Property.As<SVector3>();

        if (!s_Size) {
            continue;
        }

        const SMatrix s_Matrix = s_Spatial->GetObjectToWorldMatrix();

        for (int i = 0; i < 8; ++i) {
            s_Add(
                s_Matrix, s_Size->x * (i & 1 ? 0.5f : -0.5f), s_Size->y * (i & 2 ? 0.5f : -0.5f),
                s_Size->z * (i & 4 ? 0.5f : -0.5f)
            );
        }
    }

    // SMapMarkerData holds nothing but its path's points.
    using MarkerPaths = TArray<TArray<SVector2>>;

    for (const auto& s_Marker : ReadEntityRefArrayProperty(p_Config, "m_aForceIncludes")) {
        const auto s_Spatial = s_Marker ? s_Marker.QueryInterface<ZSpatialEntity>() : nullptr;

        if (!s_Spatial) {
            continue;
        }

        // Reading it as bool, as ZVariant needs a type the game has registered; the property's own type replaces that.
        const auto s_Property = s_Marker.GetProperty<bool>("m_aData");

        const IType* s_PropertyType = TypeInfoOf(s_Property);

        if (s_Property.IsEmpty() || !s_PropertyType || !s_PropertyType->IsArray()) {
            continue;
        }

        const auto* s_ArrayType = reinterpret_cast<const IArrayType*>(s_PropertyType);
        const STypeID* s_ElementTypeId = s_ArrayType->containerType.elementType;
        const auto* s_ElementType = s_ElementTypeId ? s_ElementTypeId->GetTypeInfo() : nullptr;

        if (!s_ElementType || !s_ElementType->pszTypeName ||
            std::string_view(s_ElementType->pszTypeName) != "SMapMarkerData" ||
            s_ElementType->m_nTypeSize != sizeof(TArray<SVector2>)) {
            continue;
        }

        const SMatrix s_Matrix = s_Spatial->GetObjectToWorldMatrix();

        for (const auto& s_Path : *static_cast<const MarkerPaths*>(s_Property.GetData())) {
            for (const auto& s_Point : s_Path) {
                s_Add(s_Matrix, s_Point.x, s_Point.y, 0.f);
            }
        }
    }

    if (s_Min.x > s_Max.x) {
        return;
    }

    const auto s_WritePoint = [&](const SVector2& p_Point) {
        p_Stream << "{" << write_json("x") << ":" << write_json(p_Point.x) << "," << write_json("y") << ":"
            << write_json(p_Point.y) << "}";
    };

    p_Stream << "," << write_json("bounds") << ":{" << write_json("min") << ":";
    s_WritePoint(s_Min);
    p_Stream << "," << write_json("max") << ":";
    s_WritePoint(s_Max);
    p_Stream << "}";
}

void SceneJson::WriteEntityDetails(std::ostream& p_Stream, ZEntityRef p_Entity) {
    if (!p_Entity) {
        p_Stream << "null";
        return;
    }
    Logger::Debug("[NavKitSDKMod] Sending entity details for entity id: '{}'", p_Entity->GetType()->m_nEntityID);

    p_Stream << "{";

    p_Stream << write_json("id") << ":" << write_json(std::format("{:016x}", p_Entity->GetType()->m_nEntityID)) << ",";

    const auto s_Factory = GetDefiningBlueprintFactory(p_Entity);

    if (s_Factory) {
        if (const auto s_SubEntity = FindTemplateSubEntity(s_Factory, p_Entity->GetType()->m_nEntityID)) {
            p_Stream << write_json("name") << ":" << write_json(s_SubEntity->Name()) << ",";
        }

        p_Stream << write_json("source") << ":" << write_json("game") << ",";

        p_Stream << write_json("tblu") << ":" << write_json(
            std::format("{:016X}", static_cast<ZEntityBlueprintFactoryBase*>(s_Factory)->m_ridResource.GetID())
        ) << ",";
    }
    else {
        // TODO: Name.
        p_Stream << write_json("source") << ":" << write_json("editor") << ",";
    }

    // Write type and interfaces.
    auto s_Interfaces = (*p_Entity->GetType()->m_pInterfaceData);

    p_Stream << write_json("type") << ":" << write_json(s_Interfaces[0].m_Type->GetTypeInfo()->pszTypeName) << ",";

    p_Stream << write_json("interfaces") << ":" << "[";
    bool s_FirstInterface = true;

    for (auto& s_Interface : s_Interfaces) {
        if (!s_Interface.m_Type) {
            continue;
        }

        const auto* s_TypeInfo = s_Interface.m_Type->GetTypeInfo();

        if (!s_TypeInfo || !s_TypeInfo->pszTypeName) {
            continue;
        }

        if (!s_FirstInterface) {
            p_Stream << ",";
        }

        s_FirstInterface = false;

        p_Stream << write_json(s_TypeInfo->pszTypeName);
    }

    p_Stream << "],";

    // Write transform.
    if (const auto s_Spatial = p_Entity.QueryInterface<ZSpatialEntity>()) {
        const auto s_Trans = s_Spatial->GetObjectToWorldMatrix();

        p_Stream << write_json("transform") << ":";
        WriteTransform(p_Stream, s_Spatial->GetObjectToWorldMatrix());
        p_Stream << ",";

        SMatrix s_ParentTrans;

        bool s_DoesntHaveParent = false;

        // Get parent entity.
        if (s_Spatial->m_eidParent.m_pInterfaceRef) {
            s_ParentTrans = s_Spatial->m_eidParent.m_pInterfaceRef->GetObjectToWorldMatrix();
        }
        else if (p_Entity.GetLogicalParent() && p_Entity.GetLogicalParent().QueryInterface<ZSpatialEntity>()) {
            s_ParentTrans = p_Entity.GetLogicalParent().QueryInterface<ZSpatialEntity>()->GetObjectToWorldMatrix();
        }
        else if (p_Entity.GetOwningEntity() && p_Entity.GetOwningEntity().QueryInterface<ZSpatialEntity>()) {
            s_ParentTrans = p_Entity.GetOwningEntity().QueryInterface<ZSpatialEntity>()->GetObjectToWorldMatrix();
        }
        else {
            s_DoesntHaveParent = true;
        }

        if (!s_DoesntHaveParent) {
            const auto s_ParentTransInv = s_ParentTrans.Inverse();

            auto s_LocalTrans = s_ParentTransInv * s_Trans;
            s_LocalTrans.Trans = s_Trans.Trans - s_ParentTrans.Trans;
            s_LocalTrans.Trans.w = 1.f;

            p_Stream << write_json("relativeTransform") << ":";
            WriteTransform(p_Stream, s_LocalTrans);
            p_Stream << ",";
        }
    }

    p_Stream << write_json("properties") << ":";
    WriteEntityProperties(p_Stream, p_Entity);
    p_Stream << "}";
}

void SceneJson::WriteEntityProperties(std::ostream& p_Stream, ZEntityRef p_Entity) {
    p_Stream << "{";

    const auto s_EntityType = p_Entity->GetType();
    bool s_FirstProperty = true;

    if (s_EntityType && s_EntityType->m_pPropertyData) {
        for (uint32_t i = 0; i < s_EntityType->m_pPropertyData->size(); ++i) {
            SPropertyData* s_Property = &(*s_EntityType->m_pPropertyData)[i];
            const auto* s_PropertyInfo = s_Property->GetPropertyInfo();

            if (!s_PropertyInfo ||
                !s_PropertyInfo->m_propertyInfo.m_Type ||
                !s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()) {
                continue;
            }

            if (!s_FirstProperty) {
                p_Stream << ",";
            }

            s_FirstProperty = false;

            WritePropertyName(p_Stream, s_Property);
            p_Stream << ":";
            WriteProperty(p_Stream, p_Entity, s_Property);
        }
    }

    p_Stream << "}";
}

void SceneJson::WriteVector3(std::ostream& p_Stream, double p_X, double p_Y, double p_Z) {
    p_Stream << "{";
    p_Stream << write_json("x") << ":" << write_json(p_X) << ",";
    p_Stream << write_json("y") << ":" << write_json(p_Y) << ",";
    p_Stream << write_json("z") << ":" << write_json(p_Z);
    p_Stream << "}";
}

void SceneJson::WriteRotation(std::ostream& p_Stream, double p_Yaw, double p_Pitch, double p_Roll) {
    p_Stream << "{";
    p_Stream << write_json("yaw") << ":" << write_json(p_Yaw) << ",";
    p_Stream << write_json("pitch") << ":" << write_json(p_Pitch) << ",";
    p_Stream << write_json("roll") << ":" << write_json(p_Roll);
    p_Stream << "}";
}

void SceneJson::WriteQuat(std::ostream& p_Stream, double p_x, double p_y, double p_z, double p_w) {
    p_Stream << "{";
    p_Stream << write_json("x") << ":" << write_json(p_x) << ",";
    p_Stream << write_json("y") << ":" << write_json(p_y) << ",";
    p_Stream << write_json("z") << ":" << write_json(p_z) << ",";
    p_Stream << write_json("w") << ":" << write_json(p_w);
    p_Stream << "}";
}

void SceneJson::WriteTransform(std::ostream& p_Stream, SMatrix p_Transform) {
    const auto s_Decomposed = p_Transform.Decompose();
    const auto s_Euler = s_Decomposed.Quaternion.ToEuler();

    p_Stream << "{";

    p_Stream << write_json("position") << ":";
    WriteVector3(p_Stream, s_Decomposed.Position.x, s_Decomposed.Position.y, s_Decomposed.Position.z);
    p_Stream << ",";

    p_Stream << write_json("rotation") << ":";
    WriteRotation(p_Stream, s_Euler.yaw, s_Euler.pitch, s_Euler.roll);
    p_Stream << ",";

    p_Stream << write_json("scale") << ":";
    WriteVector3(p_Stream, s_Decomposed.Scale.x, s_Decomposed.Scale.y, s_Decomposed.Scale.z);

    p_Stream << "}";
}

void SceneJson::WritePropertyName(std::ostream& p_Stream, SPropertyData* p_Property) {
    const auto* s_PropertyInfo = p_Property->GetPropertyInfo();

    if (s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsResource() ||
        s_PropertyInfo->m_nPropertyID != p_Property->m_nPropertyID) {
        // Some properties don't have a name for some reason. Try to find using RL.
        const auto s_PropertyName = RL_GetPropertyName(p_Property->m_nPropertyID);

        if (s_PropertyName.Size > 0) {
            p_Stream << write_json(std::string_view(s_PropertyName.Data, s_PropertyName.Size));
        }
        else {
            p_Stream << write_json(std::format("~{:08x}", p_Property->m_nPropertyID));
        }
    }
    else if (s_PropertyInfo->m_pszPropertyName) {
        p_Stream << write_json(s_PropertyInfo->m_pszPropertyName);
    }
    else {
        p_Stream << write_json(std::format("~{:08x}", p_Property->m_nPropertyID));
    }
}

void SceneJson::WriteProperty(std::ostream& p_Stream, ZEntityRef p_Entity, SPropertyData* p_Property) {
    p_Stream << "{" << write_json("type") << ":";

    const auto* s_PropertyInfo = p_Property->GetPropertyInfo();

    if (!s_PropertyInfo || !s_PropertyInfo->m_propertyInfo.m_Type) {
        p_Stream << write_json("unknown") << ",";
        p_Stream << write_json("data") << ":" << "null" << "}";
        return;
    }

    const auto s_PropertyAddress = reinterpret_cast<uintptr_t>(p_Entity.m_pObj) + p_Property->m_nPropertyOffset;
    const uint16_t s_TypeSize = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeSize;
    const uint16_t s_TypeAlignment = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeAlignment;
    const std::string s_TypeName = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->pszTypeName;

    p_Stream << write_json(s_TypeName) << ",";
    p_Stream << write_json("data") << ":";

    // Get the value of the property.
    auto* s_Data = (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->AllocateAligned(s_TypeSize, s_TypeAlignment);

    if (s_PropertyInfo->m_propertyInfo.m_Flags & EPropertyInfoFlags::E_HAS_GETTER_SETTER)
        s_PropertyInfo->m_propertyInfo.m_PropertyGetter(
            reinterpret_cast<void*>(s_PropertyAddress),
            s_Data,
            s_PropertyInfo->m_propertyInfo.m_nExtraData
        );
    else
        s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->placementCopyConstruct(
            s_Data, reinterpret_cast<void*>(s_PropertyAddress)
        );

    if (s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo() &&
        s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsEntity()) {
        auto* s_EntityData = reinterpret_cast<TEntityRef<ZEntityImpl>*>(s_Data);

        if (!s_EntityData || !*s_EntityData) {
            s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
            (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->Free(s_Data);
            p_Stream << "null" << "}";
            return;
        }

        p_Stream << "{" << write_json("id") << ":" << write_json(
            std::format("{:016x}", s_EntityData->m_entityRef->GetType()->m_nEntityID)
        ) << ",";

        const auto s_Factory = GetDefiningBlueprintFactory(s_EntityData->m_entityRef);

        if (s_Factory) {
            const auto s_EntityId = s_EntityData->m_entityRef->GetType()->m_nEntityID;

            if (const auto s_SubEntity = FindTemplateSubEntity(s_Factory, s_EntityId)) {
                p_Stream << write_json("name") << ":" << write_json(s_SubEntity->Name()) << ",";
            }

            p_Stream << write_json("source") << ":" << write_json("game") << ",";

            p_Stream << write_json("tblu") << ":" << write_json(
                std::format("{:016X}", static_cast<ZEntityBlueprintFactoryBase*>(s_Factory)->m_ridResource.GetID())
            ) << ",";
        }
        else {
            // TODO: Name.
            p_Stream << write_json("source") << ":" << write_json("editor") << ",";
        }

        // Write type and interfaces.
        auto s_Interfaces = (*s_EntityData->m_entityRef->GetType()->m_pInterfaceData);

        p_Stream << write_json("type") << ":" << write_json(s_Interfaces[0].m_Type->GetTypeInfo()->pszTypeName) << "}}";

        s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
        (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->Free(s_Data);
    }
    else if (s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsArray()) {
        const auto* s_ArrayType = reinterpret_cast<const IArrayType*>(
            s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()
        );
        const auto* s_ElementTypeID = s_ArrayType->containerType.elementType;
        const auto* s_ElementTypeInfo = s_ElementTypeID->GetTypeInfo();

        if (s_ElementTypeInfo->IsEntity()) {
            p_Stream << "[";

            void* s_Iterator = s_ArrayType->containerType.pVTab->begin(s_Data);
            void* s_End = s_ArrayType->containerType.pVTab->end(s_Data);

            bool s_IsFirst = true;

            for (; s_Iterator != s_End; s_Iterator = s_ArrayType->containerType.pVTab->next(s_Data, s_Iterator)) {
                if (!s_IsFirst) {
                    p_Stream << ",";
                }

                s_IsFirst = false;

                const auto* s_EntityRef = reinterpret_cast<const ZEntityRef*>(s_Iterator);

                if (*s_EntityRef) {
                    p_Stream << write_json(
                        std::format("{:016x}", (*s_EntityRef)->GetType()->m_nEntityID)
                    );
                }
                else {
                    p_Stream << "null";
                }
            }

            p_Stream << "]}";
        }
        else {
            auto s_JsonProperty = RL_GameStructToJson(s_TypeName.c_str(), s_Data, s_TypeSize);

            s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
            (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->Free(s_Data);

            if (!s_JsonProperty) {
                p_Stream << "null" << "}";
                return;
            }

            p_Stream << std::string_view(s_JsonProperty->JsonData, s_JsonProperty->StrSize) << "}";
            RL_FreeJsonString(s_JsonProperty);
        }
    }
    else {
        auto s_JsonProperty = RL_GameStructToJson(s_TypeName.c_str(), s_Data, s_TypeSize);

        s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
        (*NK_GLOBALS()->MemoryManager)->m_pNormalAllocator->Free(s_Data);

        if (!s_JsonProperty) {
            p_Stream << "null" << "}";
            return;
        }

        p_Stream << std::string_view(s_JsonProperty->JsonData, s_JsonProperty->StrSize) << "}";
        RL_FreeJsonString(s_JsonProperty);
    }
}
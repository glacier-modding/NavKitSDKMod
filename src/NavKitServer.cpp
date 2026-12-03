#include "NavKitServer.h"

#include <Logging.h>
#include <simdjson.h>
#include <queue>
#include <numbers>
#include <ranges>
#include <functional>
#include <sstream>

#include "NavKitSDKMod.h"
#include "JsonHelpers.h"

#include <Glacier/ZEntity.h>
#include <Glacier/EntityFactory.h>
#include <Glacier/ZSpatialEntity.h>
#include <Glacier/ZCameraEntity.h>
#include <Glacier/ZRoom.h>
#include <Glacier/ZAIAreaEntity.h>
#include <Glacier/Enums.h>
#include <Glacier/TArray.h>

#include "ResourceLib.h"

// 62858 is a phoneword for NAVKT. The Editor mod's server uses 46735 (HMSDK), so both can run at once.
constinit const char* c_NavKitHost = "127.0.0.1";
constinit const uint16_t c_NavKitPort = 62858;

NavKitServer::NavKitServer() {
    m_ServerThread = std::jthread(
        [this]() {
            auto* s_App = new uWS::App();
            auto* s_Loop = uWS::Loop::get();

            m_App = s_App;
            m_Loop = s_Loop;

            s_App->ws<SocketUserData>(
                "/*", {
                    .compression = uWS::DISABLED,
                    .maxPayloadLength = 100 * 1024 * 1024,
                    .open = [this](WebSocket* p_Socket) {
                        Logger::Debug("[NavKitSDKMod] New NavKit connection established.");

                        const auto s_ClientId = m_LastClientId++;
                        const auto s_ClientIdStr = std::to_string(s_ClientId);

                        p_Socket->getUserData()->ClientId = s_ClientIdStr;
                        m_Sockets[s_ClientIdStr] = p_Socket;
                    },
                    .message = [&](WebSocket* p_Socket, std::string_view p_Message, uWS::OpCode p_OpCode) {
                        Logger::Trace("[NavKitSDKMod] Socket message received: {}", p_Message);

                        try {
                            OnMessage(p_Socket, p_Message);
                        }
                        catch (const std::exception& e) {
                            Logger::Error(
                                "[NavKitSDKMod] Failed to handle message with error: {}\nMessage was: {}", e.what(),
                                p_Message
                            );
                            SendError(p_Socket->getUserData()->ClientId, e.what(), std::nullopt);
                        }
                    },
                    .close = [this](WebSocket* p_Socket, int p_Code, std::string_view p_Message) {
                        Logger::Debug(
                            "[NavKitSDKMod] NavKit connection closed with code '{}' and message: {}", p_Code, p_Message
                        );

                        m_Sockets.erase(p_Socket->getUserData()->ClientId);
                    }
                }
            );

            s_App->listen(
                c_NavKitHost, c_NavKitPort, [](auto* p_Socket) {
                    if (p_Socket) {
                        Logger::Info("[NavKitSDKMod] NavKit server listening on {}:{}", c_NavKitHost, c_NavKitPort);
                    }
                    else {
                        Logger::Error(
                            "[NavKitSDKMod] NavKit server failed to listen on {}:{}. Is another program using this port?",
                            c_NavKitHost,
                            c_NavKitPort
                        );
                    }
                }
            );

            s_App->run();

            // Run returns after the server has stopped.
            m_App = nullptr;
            m_Loop = nullptr;

            delete s_App;
            s_Loop->free();
        }
    );
}

NavKitServer::~NavKitServer() {
    if (m_App && m_Loop) {
        m_Loop->defer(
            [this]() {
                m_App->close();
            }
        );
    }
}

void NavKitServer::OnMessage(WebSocket* p_Socket, std::string_view p_Message) noexcept(false) {
    simdjson::ondemand::parser s_Parser;
    const auto s_Json = simdjson::padded_string(p_Message);
    simdjson::ondemand::document s_JsonMsg = s_Parser.iterate(s_Json);

    const std::string_view s_Type = s_JsonMsg["type"];
    Logger::Trace("[NavKitSDKMod] Message type: {}", s_Type);

    std::optional<int64_t> s_MessageId;

    if (s_JsonMsg.find_field("msgId").error() == simdjson::SUCCESS) {
        if (s_JsonMsg["msgId"].type() == simdjson::ondemand::json_type::number) {
            s_MessageId = s_JsonMsg["msgId"];
        }
    }

    const std::string s_ClientId = p_Socket->getUserData()->ClientId;

    if (s_Type == "hello") {
        p_Socket->getUserData()->Identifier = std::string_view(s_JsonMsg["identifier"]);
        SendWelcome(p_Socket);
    }
    else if (s_Type == "sendNavKitScene") {
        bool s_OnlyCollidableMeshes = true;

        if (auto s_Result = s_JsonMsg["onlyCollidable"]; s_Result.error() == simdjson::SUCCESS) {
            if (s_Result.type() == simdjson::ondemand::json_type::boolean) {
                s_OnlyCollidableMeshes = s_Result.get_bool();
            }
        }

        QueueRequest(s_ClientId, s_MessageId, [this, s_ClientId, s_OnlyCollidableMeshes] {
            SendNavKitScene(s_ClientId, s_OnlyCollidableMeshes);
        });
    }
    else if (s_Type == "getHitmanEntity") {
        QueueRequest(s_ClientId, s_MessageId, [this, s_ClientId, s_MessageId] {
            SendHitmanEntity(s_ClientId, s_MessageId);
        });
    }
    else if (s_Type == "rebuildEntityTree") {
        QueueRequest(s_ClientId, s_MessageId, [] {
            Plugin()->RebuildEntityTree();
        });
    }
    else {
        throw std::runtime_error(std::format("Unknown NavKitSDKMod message type: {}", s_Type));
    }
}

// Requests read game state, so they run on the game's update thread.
void NavKitServer::QueueRequest(
    const std::string& p_ClientId, std::optional<int64_t> p_MessageId, std::function<void()> p_Request
) {
    Plugin()->QueueTask([this, p_ClientId, p_MessageId, p_Request = std::move(p_Request)] {
        try {
            p_Request();
        }
        catch (const std::exception& e) {
            Logger::Error("[NavKitSDKMod] Failed to handle message with error: {}", e.what());
            SendError(p_ClientId, e.what(), p_MessageId);
        }
    });
}

// The socket can close before the loop runs this, so we find it again by client ID.
void NavKitServer::DeferToClient(const std::string& p_ClientId, std::function<void(WebSocket*)> p_Send) {
    if (!m_Loop) {
        return;
    }

    m_Loop->defer([this, p_ClientId, p_Send = std::move(p_Send)] {
        if (const auto s_It = m_Sockets.find(p_ClientId); s_It != m_Sockets.end()) {
            p_Send(s_It->second);
        }
    });
}

void NavKitServer::SendToClient(const std::string& p_ClientId, std::string p_Message) {
    DeferToClient(p_ClientId, [p_Message = std::move(p_Message)](WebSocket* p_Socket) {
        p_Socket->send(p_Message, uWS::OpCode::TEXT);
    });
}

void NavKitServer::SendWelcome(NavKitServer::WebSocket* p_Socket) {
    Logger::Info(
        "[NavKitSDKMod] Client with identifier '{}' connected to the NavKit server. Sending welcome message.",
        p_Socket->getUserData()->Identifier
    );

    // Subscribe the client to messages.
    p_Socket->subscribe("all");
    p_Socket->subscribe(p_Socket->getUserData()->ClientId);

    // TODO: Ideally these json events would be streamed directly
    // into the socket, but don't care at the moment.
    std::ostringstream s_Event;

    s_Event << "{";
    s_Event << write_json("type") << ":" << write_json("welcome");
    s_Event << "," << write_json("version") << ":" << write_json(NAVKITSDKMOD_VERSION);
    s_Event << "}";

    p_Socket->send(s_Event.str(), uWS::OpCode::TEXT);
}

void NavKitServer::SendHitmanEntity(const std::string& p_ClientId, std::optional<int64_t> p_MessageId) {
    auto s_LocalHitman = SDK()->GetLocalPlayer();

    if (!s_LocalHitman || !s_LocalHitman.m_entityRef) {
        SendError(p_ClientId, "Failed to get local hitman entity.", p_MessageId);
        return;
    }

    std::ostringstream s_Event;

    s_Event << "{";

    if (p_MessageId) {
        s_Event << write_json("msgId") << ":" << write_json(*p_MessageId) << ",";
    }

    s_Event << write_json("type") << ":" << write_json("hitmanEntity") << ",";
    s_Event << write_json("entity") << ":";
    WriteEntityDetails(s_Event, s_LocalHitman.m_entityRef);
    s_Event << "}";

    SendToClient(p_ClientId, s_Event.str());
}

void NavKitServer::SendError(
    const std::string& p_ClientId, std::string p_Message, std::optional<int64_t> p_MessageId
) {
    std::ostringstream s_Event;

    s_Event << "{";

    if (p_MessageId) {
        s_Event << write_json("msgId") << ":" << write_json(*p_MessageId) << ",";
    }

    s_Event << write_json("type") << ":" << write_json("error") << ",";
    s_Event << write_json("message") << ":" << write_json(p_Message);
    s_Event << "}";

    SendToClient(p_ClientId, s_Event.str());
}

void NavKitServer::OnSceneLoading(const std::string& p_Scene, const std::vector<std::string>& p_Bricks) {
    std::ostringstream s_Event;

    s_Event << "{";

    s_Event << write_json("type") << ":" << write_json("sceneLoading") << ",";
    s_Event << write_json("scene") << ":" << write_json(p_Scene) << ",";
    s_Event << write_json("bricks") << ":" << "[";

    bool s_First = true;

    for (const auto& s_Brick : p_Bricks) {
        if (!s_First) {
            s_Event << ",";
        }

        s_Event << write_json(s_Brick);

        s_First = false;
    }

    s_Event << "]";

    s_Event << "}";

    PublishEvent(s_Event.str());
}

void NavKitServer::OnSceneClearing(bool p_FullyUnloadScene) {
    std::ostringstream s_Event;

    s_Event << "{";

    s_Event << write_json("type") << ":" << write_json("sceneClearing") << ",";
    s_Event << write_json("forReload") << ":" << write_json(p_FullyUnloadScene);

    s_Event << "}";

    PublishEvent(s_Event.str());
}

void NavKitServer::OnEntityTreeRebuilt() {
    std::ostringstream s_Event;

    s_Event << "{";
    s_Event << write_json("type") << ":" << write_json("entityTreeRebuilt");
    s_Event << "}";

    PublishEvent(s_Event.str());
}

void NavKitServer::SendNavKitScene(const std::string& p_ClientId, bool s_OnlyCollidableMeshes) {
    // The scene may have changed since the tree was last built, for example by bricks that loaded later.
    DeferToClient(
        p_ClientId,
        [](WebSocket* p_Socket) {
            p_Socket->send("Rebuilding tree.", uWS::OpCode::TEXT);
        }
    );
    Plugin()->RebuildEntityTree();

    if (!Plugin()->HasEntityTree()) {
        throw std::runtime_error("No scene is loaded.");
    }

    DeferToClient(
        p_ClientId,
        [](WebSocket* p_Socket) {
            p_Socket->send(R"({"version":1,"meshes":[)", uWS::OpCode::TEXT);
        }
    );

    auto s_AnyMeshSentOverall = std::make_shared<bool>(false);
    auto s_Backdrops = std::make_shared<std::vector<std::string>>();
    auto s_TotalMeshesSent = std::make_shared<int>(0);
    auto s_LastLoggedMilestone = std::make_shared<int>(0);

    Logger::Info("[NavKitSDKMod] Sending Meshes...");

    Plugin()->FindNavKitSceneMeshes(
        s_OnlyCollidableMeshes,
        [this, p_ClientId, s_OnlyCollidableMeshes, s_AnyMeshSentOverall, s_Backdrops, s_TotalMeshesSent,
            s_LastLoggedMilestone](
            const std::vector<NavKitMeshEntity>& p_Entities,
            const std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
            const std::map<std::string, std::vector<std::string>>& p_PrimMatis,
            const bool p_IsLastMeshBatch
            ) -> void {
                std::ostringstream s_BatchJson;
                bool s_DidPrepareDataThisBatch = false;

                if (!p_Entities.empty()) {
                    bool s_IsFirstItemInBatch = true;
                    *s_TotalMeshesSent += p_Entities.size();
                    const int currentMilestone = *s_TotalMeshesSent / 1000;

                    if (currentMilestone > *s_LastLoggedMilestone) {
                        Logger::Info("[NavKitSDKMod] Meshes sent: {}", *s_TotalMeshesSent);

                        *s_LastLoggedMilestone = currentMilestone;
                    }
                    for (auto& [s_AlocHash, s_PrimHash, s_Quat, s_RoomName, s_FolderName, s_Entity, s_IsWater,
                             s_IsBackdrop, s_IsCollidable] : p_Entities) {
                        const auto s_WriteMesh = [&](std::ostream& p_Stream) {
                            p_Stream << "{";
                            p_Stream << write_json("alocHash") << ":" << write_json(s_AlocHash) << ",";
                            p_Stream << write_json("primHash") << ":" << write_json(s_PrimHash) << ",";
                            p_Stream << write_json("roomName") << ":" << write_json(s_RoomName) << ",";
                            p_Stream << write_json("roomFolderName") << ":" << write_json(s_FolderName) << ",";
                            p_Stream << write_json("isWater") << ":" << (s_IsWater ? "true" : "false") << ",";
                            p_Stream << write_json("entity") << ":";

                            WriteEntityTransforms(p_Stream, s_Quat, s_Entity);
                            p_Stream << "}";
                        };
                        const bool s_IsExcluded = IsExcludedFromNavMeshExport(s_Entity);

                        // What is seen around the level but is no part of its collision goes to a list of its own.
                        if (s_IsBackdrop && (s_IsExcluded || !s_IsCollidable)) {
                            std::ostringstream s_BackdropJson;
                            s_WriteMesh(s_BackdropJson);
                            s_Backdrops->push_back(s_BackdropJson.str());
                        }

                        if (s_IsExcluded || (s_OnlyCollidableMeshes && !s_IsCollidable && !s_IsWater)) {
                            continue;
                        }

                        if (!s_IsFirstItemInBatch) {
                            s_BatchJson << ",";
                        }

                        s_IsFirstItemInBatch = false;
                        s_DidPrepareDataThisBatch = true;
                        s_WriteMesh(s_BatchJson);
                    }
                }
                if (s_DidPrepareDataThisBatch) {
                    std::string data_to_send = s_BatchJson.str();

                    DeferToClient(
                        p_ClientId,
                        [data_to_send, s_AnyMeshSentOverall](WebSocket* p_Socket) {
                            if (*s_AnyMeshSentOverall) {
                                p_Socket->send(",", uWS::OpCode::TEXT);
                            }

                            p_Socket->send(data_to_send, uWS::OpCode::TEXT);
                            *s_AnyMeshSentOverall = true;
                        }
                    );
                }
                if (p_IsLastMeshBatch) {
                    const auto s_PfBoxEntities = Plugin()->FindEntitiesByType("ZPFBoxEntity", "00724CDE424AFE76");
                    const auto s_PfSeedPointEntities = Plugin()->FindEntitiesByType("ZPFSeedPoint", "00280B8C4462FAC8");
                    const auto s_GateEntities = Plugin()->FindEntitiesByType("ZGateEntity", "00D78DDF8301DF97");
                    const auto s_RoomEntities = Plugin()->FindEntitiesByType("ZRoomEntity", "0071E63EC98496FE");
                    const auto s_AIAreaWorldEntities = Plugin()->FindEntitiesByType(
                        "ZAIAreaWorldEntity", "00D23EE76CC1735F"
                    );
                    const auto s_AIAreaEntities = Plugin()->FindEntitiesByType("ZAIAreaEntity", "000F13E2D42C882E");
                    const auto s_VolumeBoxEntities = Plugin()->FindEntitiesByType("ZBoxVolumeEntity", "0054667393764C74");
                    const auto s_VolumeSphereEntities = Plugin()->FindEntitiesByType(
                        "ZSphereVolumeEntity", "00B86A9EE991EFB2"
                    );
                    const auto s_MapSpaceConfigEntities = Plugin()->FindEntitiesByType("ZUIMapSpaceConfig", "00972D765AF6B272");
                    const auto s_UIControlsJson = WriteUIControlsJson(
                        Plugin()->FindEntitiesByType("ZUIControlEntity", "002C4526CC9753E6")
                    );
                    const auto s_ScattersJson = WriteScattersJson(
                        Plugin()->FindEntitiesByType("ZScatterContainerEntity", "00880D411580DC12")
                    );
                    const auto s_VoxelSpacesJson = WriteVoxelSpacesJson(
                        Plugin()->FindEntitiesByType("ZVoxelSpaceEntity", "004F55370A76C8D1")
                    );
                    const auto s_CrowdsJson = WriteCrowdsJson(s_VolumeBoxEntities, s_VolumeSphereEntities);

                    DeferToClient(
                        p_ClientId,
                        [s_PfBoxEntities, s_PfSeedPointEntities, s_GateEntities, s_RoomEntities,
                            s_AIAreaWorldEntities, s_AIAreaEntities, s_VolumeBoxEntities, s_VolumeSphereEntities,
                            s_MapSpaceConfigEntities, s_UIControlsJson, s_ScattersJson, s_VoxelSpacesJson, s_CrowdsJson,
                            s_Backdrops, p_PrimMatis, p_MatiTextures](WebSocket* p_Socket) {
                                p_Socket->send("],\"pfBoxes\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_PfBoxEntities);

                                p_Socket->send("],\"pfSeedPoints\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_PfSeedPointEntities);

                                p_Socket->send("],\"gates\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_GateEntities);

                                p_Socket->send("],\"rooms\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_RoomEntities);

                                p_Socket->send("],\"aiAreaWorld\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_AIAreaWorldEntities);

                                p_Socket->send("],\"aiArea\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_AIAreaEntities);

                                p_Socket->send("],\"volumeBoxes\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_VolumeBoxEntities);

                                p_Socket->send("],\"volumeSpheres\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_VolumeSphereEntities);

                                p_Socket->send("],\"volumeShapes\":[", uWS::OpCode::TEXT);
                                SendJsonList(p_Socket, s_CrowdsJson.VolumeShapes);

                                p_Socket->send("],\"mapSpaceConfigs\":[", uWS::OpCode::TEXT);
                                SendEntitiesDetails(p_Socket, s_MapSpaceConfigEntities);

                                p_Socket->send("],\"uiControls\":[", uWS::OpCode::TEXT);
                                SendJsonList(p_Socket, s_UIControlsJson);

                                p_Socket->send("],\"scatters\":[", uWS::OpCode::TEXT);
                                SendJsonList(p_Socket, s_ScattersJson);

                                p_Socket->send("],\"voxelSpaces\":[", uWS::OpCode::TEXT);
                                SendJsonList(p_Socket, s_VoxelSpacesJson);

                                p_Socket->send("],\"backdrops\":[", uWS::OpCode::TEXT);
                                SendJsonList(p_Socket, *s_Backdrops);

                                p_Socket->send("],\"crowds\":[", uWS::OpCode::TEXT);
                                SendJsonList(p_Socket, s_CrowdsJson.Crowds);

                                p_Socket->send("],\"matis\":[", uWS::OpCode::TEXT);

                                bool s_FirstMati = true;

                                for (const auto& [s_MatiHash, s_MatiTextureHashes] : p_MatiTextures) {
                                    if (!s_FirstMati) {
                                        p_Socket->send(",", uWS::OpCode::TEXT);
                                    }
                                    else {
                                        s_FirstMati = false;
                                    }

                                    p_Socket->send("{", uWS::OpCode::TEXT);
                                    p_Socket->send(write_json("hash") + ":" + write_json(s_MatiHash) + ",", uWS::OpCode::TEXT);
                                    p_Socket->send(write_json("diffuse") + ":" + write_json(s_MatiTextureHashes.m_DiffuseTextureHash) + ",", uWS::OpCode::TEXT);
                                    p_Socket->send(write_json("normal") + ":" + write_json(s_MatiTextureHashes.m_NormalTextureHash) + ",", uWS::OpCode::TEXT);
                                    p_Socket->send(write_json("specular") + ":" + write_json(s_MatiTextureHashes.m_SpecularTextureHash), uWS::OpCode::TEXT);
                                    p_Socket->send("}", uWS::OpCode::TEXT);
                                }

                                p_Socket->send("],\"primMatis\":[", uWS::OpCode::TEXT);

                                bool s_FirstPrim = true;

                                for (const auto& [s_PrimHash, s_Matis] : p_PrimMatis) {
                                    if (!s_FirstPrim) {
                                        p_Socket->send(",", uWS::OpCode::TEXT);
                                    }
                                    else {
                                        s_FirstPrim = false;
                                    }

                                    p_Socket->send("{", uWS::OpCode::TEXT);
                                    p_Socket->send(write_json("primHash") + ":" + write_json(s_PrimHash) + ",", uWS::OpCode::TEXT);
                                    p_Socket->send(write_json("matiHashes") + ":[", uWS::OpCode::TEXT);

                                    s_FirstMati = true;

                                    for (const auto& s_MatiHash : s_Matis) {
                                        if (!s_FirstMati) {
                                            p_Socket->send(",", uWS::OpCode::TEXT);
                                        }
                                        else {
                                            s_FirstMati = false;
                                        }

                                        p_Socket->send(write_json(s_MatiHash), uWS::OpCode::TEXT);
                                    }

                                    p_Socket->send("]}", uWS::OpCode::TEXT);
                                }

                                p_Socket->send("]}", uWS::OpCode::TEXT);
                                p_Socket->send("Done sending entities.", uWS::OpCode::TEXT);
                                Logger::Info("[NavKitSDKMod] Done sending scene.");
                        }
                    );
                }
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
            return s_Owner.GetBlueprintFactory();
        }

        return p_Entity.GetBlueprintFactory();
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

            if (s_Lookup.m_nAspectIdx >= s_AspectFactory->m_aBlueprintFactories.size()) {
                return std::nullopt;
            }

            const auto s_AspectBlueprint = s_AspectFactory->m_aBlueprintFactories[s_Lookup.m_nAspectIdx];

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

bool NavKitServer::IsPropertyValueTrue(const SPropertyData* s_Property, const ZEntityRef& p_Entity) {
    const auto* s_PropertyInfo = s_Property->GetPropertyInfo();

    if (!s_PropertyInfo || !s_PropertyInfo->m_propertyInfo.m_Type) {
        return true;
    }

    const auto s_PropertyAddress = reinterpret_cast<uintptr_t>(p_Entity.m_pObj) + s_Property->m_nPropertyOffset;
    const uint16_t s_TypeSize = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeSize;
    const uint16_t s_TypeAlignment = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_nTypeAlignment;
    const std::string s_TypeName = s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->pszTypeName;

    // Get the value of the property.
    auto* s_Data = (*Globals::MemoryManager)->m_pNormalAllocator->AllocateAligned(s_TypeSize, s_TypeAlignment);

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

    const auto s_JsonProperty = HM3_GameStructToJson(s_TypeName.c_str(), s_Data, s_TypeSize);

    s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
    (*Globals::MemoryManager)->m_pNormalAllocator->Free(s_Data);

    if (!s_JsonProperty) {
        return true;
    }

    const auto s_PropertyValue = std::string_view(s_JsonProperty->JsonData, s_JsonProperty->StrSize);
    const bool value = s_PropertyValue == "true";
    HM3_FreeJsonString(s_JsonProperty);
    return value;
}

bool NavKitServer::IsExcludedFromNavMeshExport(const ZEntityRef& p_Entity) {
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
                        HM3_GetPropertyName(s_Property->m_nPropertyID); s_size > 0) {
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

bool NavKitServer::SendEntitiesDetails(
    WebSocket* p_Socket, const std::vector<std::tuple<std::vector<std::string>, Quat, ZEntityRef>>& p_Entities
) {
    bool s_IsFirstItemActuallySentInThisCall = true;
    bool s_DidSendAnything = false;

    for (const auto& [s_Hashes, s_Quat, s_Entity] : p_Entities) {
        for (const auto& s_Hash : s_Hashes) {
            if (!s_IsFirstItemActuallySentInThisCall) {
                p_Socket->send(",", uWS::OpCode::TEXT);
            }
            s_IsFirstItemActuallySentInThisCall = false;
            s_DidSendAnything = true;

            std::ostringstream s_Event;
            WriteEntityTransforms(s_Event, s_Quat, s_Entity);
            p_Socket->send(s_Event.str(), uWS::OpCode::TEXT);
        }
    }
    return s_DidSendAnything;
}

void NavKitServer::SendJsonList(WebSocket* p_Socket, const std::vector<std::string>& p_Items) {
    for (size_t i = 0; i < p_Items.size(); ++i) {
        if (i) {
            p_Socket->send(",", uWS::OpCode::TEXT);
        }

        p_Socket->send(p_Items[i], uWS::OpCode::TEXT);
    }
}

void NavKitServer::WriteEntityIdentity(std::ostream& p_Stream, ZEntityRef p_Entity) {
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
        }
    }
    else {
        p_Stream << write_json("name") << ":" << write_json(Plugin()->GetEntityName(p_Entity, false)) << ",";
    }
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
            s_Type && s_Type->pszTypeName ? s_Type->pszTypeName : "of no known type", ZHMTypeName<T>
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

void NavKitServer::WriteSVector3(std::ostream& p_Stream, const SVector3& p_Vector) {
    WriteVector3(p_Stream, p_Vector.x, p_Vector.y, p_Vector.z);
}

void NavKitServer::WriteWorldMatrix(std::ostream& p_Stream, ZEntityRef p_Entity) {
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

void NavKitServer::WriteVolume(std::ostream& p_Stream, ZEntityRef p_Volume) {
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

void NavKitServer::WriteControlPoints(std::ostream& p_Stream, ZEntityRef p_Entity) {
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

void NavKitServer::WriteCrowdTeleport(std::ostream& p_Stream, ZEntityRef p_Teleport) {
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

void NavKitServer::WriteCrowdGroupBox(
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

void NavKitServer::WriteSplineFlow(std::ostream& p_Stream, ZEntityRef p_Spline) {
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

void NavKitServer::WriteCrowdVolumeIndexArray(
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
std::vector<std::string> NavKitServer::WriteUIControlsJson(const SceneEntities& p_UIControlEntities) {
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

        if (s_Resource->m_nResourceIndex.val < 0) {
            return {};
        }

        const auto s_Rid = s_Resource->GetResourceInfo().rid;

        return std::format("{:08X}{:08X}", s_Rid.m_IDHigh, s_Rid.m_IDLow);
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

        if (const auto s_Factory = p_Entity.GetBlueprintFactory()) {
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
void NavKitServer::WriteScatterMaterials(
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
std::vector<std::string> NavKitServer::WriteScattersJson(const SceneEntities& p_ScatterEntities) {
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
std::vector<std::string> NavKitServer::WriteVoxelSpacesJson(const SceneEntities& p_VoxelSpaceEntities) {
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

NavKitServer::CrowdsJson NavKitServer::WriteCrowdsJson(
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

std::string NavKitServer::WriteVolumeShape(ZEntityRef p_Shape) {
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

std::string NavKitServer::WriteCrowdEntity(ZEntityRef p_Crowd, const CrowdVolumeIndices& p_VolumeIndices) {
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

void NavKitServer::WriteEntityTransforms(std::ostream& p_Stream, Quat p_Quat, ZEntityRef p_Entity) {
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

                if (const auto [s_data, s_size] = HM3_GetPropertyName(s_Property->m_nPropertyID); s_size > 0) {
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

// The horizontal extent of a ZUIMapSpaceConfig: of its inclusion volumes and of the outlines of the map markers it
// force-includes (Paris's satellite map has only those). NavKit places the map layers it builds by it.
void NavKitServer::WriteMapSpaceBounds(std::ostream& p_Stream, ZEntityRef p_Config) {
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

void NavKitServer::WriteEntityDetails(std::ostream& p_Stream, ZEntityRef p_Entity) {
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

    // Write properties.
    p_Stream << write_json("properties") << ":" << "{";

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

    p_Stream << "}";
}

void NavKitServer::WriteVector3(std::ostream& p_Stream, double p_X, double p_Y, double p_Z) {
    p_Stream << "{";
    p_Stream << write_json("x") << ":" << write_json(p_X) << ",";
    p_Stream << write_json("y") << ":" << write_json(p_Y) << ",";
    p_Stream << write_json("z") << ":" << write_json(p_Z);
    p_Stream << "}";
}

void NavKitServer::WriteRotation(std::ostream& p_Stream, double p_Yaw, double p_Pitch, double p_Roll) {
    p_Stream << "{";
    p_Stream << write_json("yaw") << ":" << write_json(p_Yaw) << ",";
    p_Stream << write_json("pitch") << ":" << write_json(p_Pitch) << ",";
    p_Stream << write_json("roll") << ":" << write_json(p_Roll);
    p_Stream << "}";
}

void NavKitServer::WriteQuat(std::ostream& p_Stream, double p_x, double p_y, double p_z, double p_w) {
    p_Stream << "{";
    p_Stream << write_json("x") << ":" << write_json(p_x) << ",";
    p_Stream << write_json("y") << ":" << write_json(p_y) << ",";
    p_Stream << write_json("z") << ":" << write_json(p_z) << ",";
    p_Stream << write_json("w") << ":" << write_json(p_w);
    p_Stream << "}";
}

void NavKitServer::WriteTransform(std::ostream& p_Stream, SMatrix p_Transform) {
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

void NavKitServer::WritePropertyName(std::ostream& p_Stream, SPropertyData* p_Property) {
    const auto* s_PropertyInfo = p_Property->GetPropertyInfo();

    if (s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->IsResource() ||
        s_PropertyInfo->m_nPropertyID != p_Property->m_nPropertyID) {
        // Some properties don't have a name for some reason. Try to find using RL.
        const auto s_PropertyName = HM3_GetPropertyName(p_Property->m_nPropertyID);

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

void NavKitServer::WriteProperty(std::ostream& p_Stream, ZEntityRef p_Entity, SPropertyData* p_Property) {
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
    auto* s_Data = (*Globals::MemoryManager)->m_pNormalAllocator->AllocateAligned(s_TypeSize, s_TypeAlignment);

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
            (*Globals::MemoryManager)->m_pNormalAllocator->Free(s_Data);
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
        (*Globals::MemoryManager)->m_pNormalAllocator->Free(s_Data);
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
            auto s_JsonProperty = HM3_GameStructToJson(s_TypeName.c_str(), s_Data, s_TypeSize);

            s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
            (*Globals::MemoryManager)->m_pNormalAllocator->Free(s_Data);

            if (!s_JsonProperty) {
                p_Stream << "null" << "}";
                return;
            }

            p_Stream << std::string_view(s_JsonProperty->JsonData, s_JsonProperty->StrSize) << "}";
            HM3_FreeJsonString(s_JsonProperty);
        }
    }
    else {
        auto s_JsonProperty = HM3_GameStructToJson(s_TypeName.c_str(), s_Data, s_TypeSize);

        s_PropertyInfo->m_propertyInfo.m_Type->GetTypeInfo()->m_pTypeFunctions->destruct(s_Data);
        (*Globals::MemoryManager)->m_pNormalAllocator->Free(s_Data);

        if (!s_JsonProperty) {
            p_Stream << "null" << "}";
            return;
        }

        p_Stream << std::string_view(s_JsonProperty->JsonData, s_JsonProperty->StrSize) << "}";
        HM3_FreeJsonString(s_JsonProperty);
    }
}

void NavKitServer::PublishEvent(std::string p_Event) {
    if (!m_Loop) {
        return;
    }

    m_Loop->defer([this, p_Event = std::move(p_Event)] {
        if (m_App) {
            m_App->publish("all", p_Event, uWS::OpCode::TEXT);
        }
    });
}

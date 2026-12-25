#include "NavKitServer.h"

#include <format>
#include <functional>
#include <sstream>

#include <simdjson.h>

#include "GameInfo.h"
#include "GameLogging.h"
#include "JsonHelpers.h"

// 62858 is a phoneword for NAVKT. The Editor mod's server uses 46735 (HMSDK), so both can run at once.
constinit const char* c_NavKitHost = "127.0.0.1";
constinit const uint16_t c_NavKitPort = 62858;

NavKitServer::NavKitServer(INavKitGame& p_Game) : m_Game(p_Game) {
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
                    // A scene's last parts are sent in one pass of the loop, faster than NavKit reads them, and uWS
                    // drops what is sent past this much unsent data: 64 KB by default, which a scene with every mesh
                    // passes, losing its end. So it may buffer a whole scene.
                    .maxBackpressure = 1024 * 1024 * 1024,
                    .closeOnBackpressureLimit = false,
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

                        if (m_Sockets.empty()) {
                            m_Game.OnClientsGone();
                        }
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

    // Not find_field, which only searches forward and so misses a msgId that comes before the type.
    if (s_JsonMsg["msgId"].error() == simdjson::SUCCESS) {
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

        // A client that reads the meshes' hasCollision gets every mesh, marked. Versions before v1.7.0 don't know this
        // key, so a client that must not mistake their meshes asks for the collidable ones too.
        if (auto s_Result = s_JsonMsg["markCollision"]; s_Result.error() == simdjson::SUCCESS) {
            if (s_Result.type() == simdjson::ondemand::json_type::boolean && bool(s_Result.get_bool())) {
                s_OnlyCollidableMeshes = false;
            }
        }

        QueueRequest(s_ClientId, s_MessageId, [this, s_ClientId, s_OnlyCollidableMeshes] {
            m_Game.SendNavKitScene(s_OnlyCollidableMeshes, [this, s_ClientId](std::string p_Message) {
                SendToClient(s_ClientId, std::move(p_Message));
            });
        });
    }
    else if (s_Type == "getHitmanEntity") {
        QueueRequest(s_ClientId, s_MessageId, [this, s_ClientId, s_MessageId] {
            SendHitmanEntity(s_ClientId, s_MessageId);
        });
    }
    else if (s_Type == "getMissionParts") {
        QueueRequest(s_ClientId, s_MessageId, [this, s_ClientId, s_MessageId] {
            SendMissionParts(s_ClientId, s_MessageId);
        });
    }
    else if (s_Type == "startMissionPart") {
        const int64_t s_Part = s_JsonMsg["part"];

        QueueRequest(s_ClientId, s_MessageId, [this, s_Part] {
            m_Game.StartMissionPart(static_cast<int32_t>(s_Part));
        });
    }
    else if (s_Type == "showCameraView") {
        const auto s_ReadPoint = [&s_JsonMsg](const char* p_Key) {
            simdjson::ondemand::object s_Point = s_JsonMsg[p_Key];
            return std::array<float, 3> {
                static_cast<float>(double(s_Point["x"])), static_cast<float>(double(s_Point["y"])),
                static_cast<float>(double(s_Point["z"]))
            };
        };

        const std::array<float, 3> s_Eye = s_ReadPoint("eye");
        const std::array<float, 3> s_Target = s_ReadPoint("target");
        const auto s_Fov = static_cast<float>(double(s_JsonMsg["fov"]));
        std::string s_Actor;

        if (std::string_view s_Name; s_JsonMsg["actor"].get(s_Name) == simdjson::SUCCESS) {
            s_Actor = s_Name;
        }

        QueueRequest(s_ClientId, s_MessageId, [this, s_ClientId, s_MessageId, s_Eye, s_Target, s_Fov, s_Actor] {
            m_Game.ShowCameraView(s_Eye, s_Target, s_Fov, s_Actor);
            SendCameraView(s_ClientId, s_MessageId);
        });
    }
    else if (s_Type == "resetCameraView") {
        QueueRequest(s_ClientId, s_MessageId, [this, s_ClientId, s_MessageId] {
            m_Game.ResetCameraView();
            SendCameraView(s_ClientId, s_MessageId);
        });
    }
    else if (s_Type == "rebuildEntityTree") {
        QueueRequest(s_ClientId, s_MessageId, [this] {
            m_Game.RebuildEntityTree();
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
    m_Game.OnRequestQueued();
    m_Game.QueueTask([this, p_ClientId, p_MessageId, p_Request = std::move(p_Request)] {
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
        if (p_Socket->send(p_Message, uWS::OpCode::TEXT) == WebSocket::DROPPED) {
            Logger::Error(
                "[NavKitSDKMod] Dropped a {} byte message to NavKit: {} bytes were still waiting to be sent.",
                p_Message.size(), p_Socket->getBufferedAmount()
            );
        }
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
    s_Event << "," << write_json("game") << ":" << write_json(c_NavKitGameId);
    s_Event << "}";

    p_Socket->send(s_Event.str(), uWS::OpCode::TEXT);
}

void NavKitServer::SendHitmanEntity(const std::string& p_ClientId, std::optional<int64_t> p_MessageId) {
    const std::string s_Entity = m_Game.GetHitmanEntityJson();

    std::ostringstream s_Event;

    s_Event << "{";

    if (p_MessageId) {
        s_Event << write_json("msgId") << ":" << write_json(*p_MessageId) << ",";
    }

    s_Event << write_json("type") << ":" << write_json("hitmanEntity") << ",";
    s_Event << write_json("entity") << ":" << s_Entity;
    s_Event << "}";

    SendToClient(p_ClientId, s_Event.str());
}

void NavKitServer::SendMissionParts(const std::string& p_ClientId, std::optional<int64_t> p_MessageId) {
    const std::string s_Parts = m_Game.GetMissionPartsJson();

    std::ostringstream s_Event;

    s_Event << "{";

    if (p_MessageId) {
        s_Event << write_json("msgId") << ":" << write_json(*p_MessageId) << ",";
    }

    s_Event << write_json("type") << ":" << write_json("missionParts") << "," << s_Parts;
    s_Event << "}";

    SendToClient(p_ClientId, s_Event.str());
}

void NavKitServer::SendCameraView(const std::string& p_ClientId, std::optional<int64_t> p_MessageId) {
    std::ostringstream s_Event;

    s_Event << "{";

    if (p_MessageId) {
        s_Event << write_json("msgId") << ":" << write_json(*p_MessageId) << ",";
    }

    s_Event << write_json("type") << ":" << write_json("cameraView") << "}";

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

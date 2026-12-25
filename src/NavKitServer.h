#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "uwebsockets/App.h"

#include "NavKitGame.h"

// The WebSocket server NavKit connects to, to extract the loaded scene. It is the same for every game: what it sends
// comes from the game's INavKitGame.
class NavKitServer {
public:
    struct SocketUserData {
        std::string ClientId;
        std::string Identifier;
    };

    using WebSocket = uWS::WebSocket<false, true, SocketUserData>;

    explicit NavKitServer(INavKitGame& p_Game);
    ~NavKitServer();

    void OnSceneLoading(const std::string& p_Scene, const std::vector<std::string>& p_Bricks);
    void OnSceneClearing(bool p_FullyUnloadScene);
    void OnEntityTreeRebuilt();

private:
    void OnMessage(WebSocket* p_Socket, std::string_view p_Message) noexcept(false);
    void QueueRequest(const std::string& p_ClientId, std::optional<int64_t> p_MessageId, std::function<void()> p_Request);
    void DeferToClient(const std::string& p_ClientId, std::function<void(WebSocket*)> p_Send);
    void SendToClient(const std::string& p_ClientId, std::string p_Message);
    void PublishEvent(std::string p_Event);

    static void SendWelcome(WebSocket* p_Socket);
    void SendHitmanEntity(const std::string& p_ClientId, std::optional<int64_t> p_MessageId);
    void SendMissionParts(const std::string& p_ClientId, std::optional<int64_t> p_MessageId);
    void SendCameraView(const std::string& p_ClientId, std::optional<int64_t> p_MessageId);
    void SendError(const std::string& p_ClientId, std::string p_Message, std::optional<int64_t> p_MessageId);

private:
    INavKitGame& m_Game;
    uint64_t m_LastClientId = 0;
    uWS::App* m_App = nullptr;
    uWS::Loop* m_Loop = nullptr;
    // Only used on the server thread.
    std::unordered_map<std::string, WebSocket*> m_Sockets;
    std::jthread m_ServerThread;
};

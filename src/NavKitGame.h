#pragma once

#include <functional>
#include <string>

// What NavKitServer asks of the game. Each game's plugin implements it.
class INavKitGame {
public:
    // Sends one message to the client that asked. Messages arrive in the order they are sent.
    using SendFn = std::function<void(std::string)>;

    virtual ~INavKitGame() = default;

    // Runs the task on the game's update thread, where the scene can be read.
    virtual void QueueTask(std::function<void()> p_Task) = 0;

    // The functions below run on the game's update thread. They throw std::runtime_error to send an error to the
    // client.
    virtual void RebuildEntityTree() = 0;

    // Sends the scene, as one JSON object split over several messages, then "Done sending entities.".
    virtual void SendNavKitScene(bool p_OnlyCollidableMeshes, const SendFn& p_Send) = 0;

    // The local player's entity, as a JSON object.
    virtual std::string GetHitmanEntityJson() = 0;
};

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <stdexcept>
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

    // The parts that the loaded mission is loaded in, as a JSON object's members without the braces around them.
    virtual std::string GetMissionPartsJson() {
        throw std::runtime_error("Only Hitman: Absolution loads its missions in parts.");
    }

    // Starts the loaded mission over, in the part of this index.
    virtual void StartMissionPart(int32_t) {
        throw std::runtime_error("Only Hitman: Absolution loads its missions in parts.");
    }

    // Shows a view of the scene, for a screenshot, until ResetCameraView: of the actor of this name where the game has
    // one, and else from the eye to the target, as x, y and z.
    virtual void ShowCameraView(const std::array<float, 3>&, const std::array<float, 3>&, float, const std::string&) {
        throw std::runtime_error("Only HITMAN 3 shows views for screenshots.");
    }

    virtual void ResetCameraView() {
        throw std::runtime_error("Only HITMAN 3 shows views for screenshots.");
    }

    // The functions below run on the server's thread.

    // A client's request is about to be queued, so the game has to run its updates, even in the background.
    virtual void OnRequestQueued() {}
    // The last client is gone.
    virtual void OnClientsGone() {}
};

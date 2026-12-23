#pragma once
#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Game.h"

struct NavKitMatiTextures {
    std::string m_DiffuseTextureHash;
    std::string m_NormalTextureHash;
    std::string m_SpecularTextureHash;
    // The color an outfit tints the diffuse texture with, in sRGB.
    std::optional<std::array<float, 3>> m_Color;
};

struct NavKitMeshEntity {
    NavKitMeshEntity(
        std::string m_AlocHash,
        std::string m_PrimHash,
        const Quat m_Quat,
        std::string m_RoomName,
        std::string m_FolderName,
        const ZEntityRef m_Entity,
        const bool m_IsWater = false,
        const bool m_IsBackdrop = false,
        const bool m_IsCollidable = true,
        const bool m_IsVisible = true,
        const bool m_IsBreakable = false
    ) :
        m_AlocHash(std::move(m_AlocHash)),
        m_PrimHash(std::move(m_PrimHash)),
        m_Quat(m_Quat),
        m_RoomName(std::move(m_RoomName)),
        m_FolderName(std::move(m_FolderName)),
        m_Entity(m_Entity),
        m_IsWater(m_IsWater),
        m_IsBackdrop(m_IsBackdrop),
        m_IsCollidable(m_IsCollidable),
        m_IsVisible(m_IsVisible),
        m_IsBreakable(m_IsBreakable) {}

    std::string m_AlocHash;
    std::string m_PrimHash;
    Quat m_Quat;
    std::string m_RoomName;
    std::string m_FolderName;
    ZEntityRef m_Entity;
    // A water surface (an entity with a ZPureWaterAspect). NavKit keeps it out of the navmesh and draws it as
    // water on the map.
    bool m_IsWater;
    // Large and visible, such as a building or terrain. NavKit draws those that are not in the navmesh geometry as the
    // land around the level on the map.
    bool m_IsBackdrop;
    bool m_IsCollidable;
    bool m_IsVisible;
    // Breaks into pieces. NavKit gets these for bricks only.
    bool m_IsBreakable;
};

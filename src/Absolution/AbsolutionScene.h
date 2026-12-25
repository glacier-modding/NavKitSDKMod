#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Glacier/ZEntity.h>
#include <Glacier/ZMath.h>

#include "NavKitGame.h"

// The entities of Hitman: Absolution's loaded scene that NavKit uses, found by walking the scene's template blueprint
// factories, and the scene JSON NavKit gets from them.
class AbsolutionScene {
public:
    struct BlueprintEntity {
        std::string Name;
        int32_t ParentIndex;
    };

    // The sub-entities of a template blueprint (TBLU), by index.
    using BlueprintNames = std::vector<BlueprintEntity>;

    struct Entity {
        ZEntityRef Ref;
        // The blueprint that names the entity, and its index there.
        uint64_t BlueprintId;
        int32_t Index;
        std::string Name;
        // The entity it is a child of in its blueprint, or null when that is not known.
        ZEntityRef LogicalParent;
    };

    // The rooms, and what it takes to find the one that an entity is in.
    struct Rooms {
        std::unordered_map<ZEntityType**, const Entity*> Entities;
        std::unordered_map<ZEntityType**, ZEntityRef> LogicalParents;

        // The room that @p p_Room refers to, or null when it is none.
        const Entity* Find(ZEntityRef p_Room) const;
        // The room that @p p_Entity is a child of, or a child of a child of, or null when it is in none.
        const Entity* FindAround(ZEntityRef p_Entity) const;
        // What @p p_Entity is attached to, or else the entity it is a child of in its blueprint.
        ZEntityRef ParentOf(ZEntityRef p_Entity) const;
    };

    // The closets, containers for bodies and doors, by the index in m_Entities of each.
    struct Usables {
        // Which one a mesh is of. A door's are only those that move with it: its leaves, and what is on them.
        struct Part {
            size_t Usable;
            int Leaf; // 1 or 2 of a door, else 0
        };

        std::vector<std::string> Json;
        std::unordered_map<ZEntityType**, Part> Parts;

        const Part* Find(ZEntityRef p_Mesh, const Rooms& p_Rooms) const;
    };

    struct Mesh {
        size_t EntityIndex;
        std::string PrimResource;
        SVector3 Position;
        SVector4 Rotation;
        SVector3 Scale;
        bool IsCollidable;
        bool IsVisible;
    };

    // Runs on the update thread.
    void Rebuild();
    void Clear();
    bool IsBuilt() const { return m_Built; }
    size_t EntityCount() const { return m_Entities.size(); }

    // Sends the scene JSON. Absolution has no PF seed point entities, so @p p_SeedPoints, entity JSON from
    // WriteEntityJson, are sent as its seed points.
    void Send(
        bool p_OnlyCollidableMeshes, const std::vector<std::string>& p_SeedPoints, const INavKitGame::SendFn& p_Send
    ) const;

    // The parts of the mission, as a JSON array: the checkpoints it can be started from, in order, each with the
    // sections of the scene that the game loads for it and the places in it that 47 can be put at, as seed points.
    std::string WriteMissionParts() const;

    static std::string WriteEntityJson(
        const std::string& p_Id, const std::string& p_Name, const SVector3& p_Position, const SVector4& p_Rotation,
        const SVector3& p_Scale
    );

private:
    void Walk(ZEntityRef p_Root, ZTemplateEntityBlueprintFactory* p_Factory, int p_Depth);
    void Visit(
        ZEntityRef p_Entity, const ZTemplateEntityBlueprintFactory* p_Factory, int32_t p_Index, ZEntityRef p_LogicalParent
    );
    std::vector<Mesh> FindMeshes() const;
    // The entities of the type @p p_TypeName, each once, though a template's root can be in the tree twice.
    std::vector<const Entity*> FindEntities(const std::string& p_TypeName) const;
    Rooms FindRooms() const;
    Usables FindUsables(const Rooms& p_Rooms) const;
    // The indices in @p p_Meshes of those that people have on or with them, such as a holstered gun.
    std::unordered_set<size_t> FindCarried(const std::vector<Mesh>& p_Meshes, const Rooms& p_Rooms) const;

    std::vector<std::string> WriteActors() const;
    std::vector<std::string> WriteExits() const;
    std::vector<std::string> WriteLights() const;
    std::vector<std::string> WritePostfilters() const;
    std::vector<std::string> WriteGlobalLights() const;
    std::vector<std::string> WriteFogBoxes() const;
    std::vector<std::string> WriteBehaviors() const;
    std::vector<std::string> WriteSequences() const;
    std::vector<std::string> WriteRooms() const;
    std::vector<std::string> WriteRoomVolumes() const;
    std::vector<std::string> WriteGates() const;
    std::vector<std::string> WritePathfinderBoxes() const;

    // The crowds, and the boxes and spheres that they refer to by index.
    struct Crowds {
        std::vector<std::string> Crowds;
        std::vector<std::string> VolumeBoxes;
        std::vector<std::string> VolumeSpheres;
    };

    Crowds WriteCrowds() const;

    const Entity* FindEntity(ZEntityRef p_Entity) const;

    static std::string EntityId(const Entity& p_Entity);

    bool m_Built = false;
    std::vector<Entity> m_Entities;
};

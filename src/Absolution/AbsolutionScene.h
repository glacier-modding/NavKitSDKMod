#pragma once

#include <cstdint>
#include <string>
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
    };

    struct Mesh {
        size_t EntityIndex;
        std::string PrimResource;
        SVector3 Position;
        SVector4 Rotation;
        SVector3 Scale;
        bool IsCollidable;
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

    static std::string WriteEntityJson(
        const std::string& p_Id, const std::string& p_Name, const SVector3& p_Position, const SVector4& p_Rotation,
        const SVector3& p_Scale
    );

private:
    void Walk(ZEntityRef p_Root, ZTemplateEntityBlueprintFactory* p_Factory, int p_Depth);
    void Visit(ZEntityRef p_Entity, const ZTemplateEntityBlueprintFactory* p_Factory, int32_t p_Index);
    std::vector<Mesh> FindMeshes() const;

    static std::string EntityId(const Entity& p_Entity);

    bool m_Built = false;
    std::vector<Entity> m_Entities;
};

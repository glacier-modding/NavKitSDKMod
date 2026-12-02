#pragma once

#include <map>
#include <memory>
#include <string>

#include <Glacier/ZResourceID.h>
#include <Glacier/ZEntity.h>

#include "EntityNameCompare.h"

// A node of the scene's entity tree. The tree holds the entities of the scene's bricks, under their logical parents.
struct EntityTreeNode {
    std::string Name;
    uint64_t EntityId;
    ZRuntimeResourceID BlueprintFactory;
    ZEntityRef Entity;
    std::multimap<std::string, std::shared_ptr<EntityTreeNode>, EntityNameCompare> Children;
    std::weak_ptr<EntityTreeNode> Parent;

    EntityTreeNode(
        const std::string& p_Name,
        uint64_t p_EntityId,
        ZRuntimeResourceID p_BlueprintFactory,
        ZEntityRef p_Ref
    ) : Name(p_Name),
        EntityId(p_EntityId),
        BlueprintFactory(p_BlueprintFactory),
        Entity(p_Ref) {
    }
};

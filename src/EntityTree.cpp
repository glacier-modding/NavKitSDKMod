#include "NavKitSDKMod.h"

#include <queue>

#include <Logging.h>
#include <Globals.h>

#include <Glacier/EntityFactory.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZEntity.h>
#include <Glacier/ZScene.h>

// Builds the tree of the entities of the scene's bricks, like the Editor mod's entity tree without the entities
// spawned at runtime, which NavKit does not export.
void NavKitSDKMod::RebuildEntityTree() {
    const auto s_SceneCtx = Globals::Hitman5Module->m_pEntitySceneContext;

    if (!s_SceneCtx
        || !s_SceneCtx->m_pScene
        || !s_SceneCtx->m_pScene.m_entityRef
        || s_SceneCtx->m_aLoadedBricks.size() == 0) {
        Logger::Warn("[NavKitSDKMod] Cannot build the entity tree because no scene is loaded.");
        return;
    }

    const auto s_SceneEnt = s_SceneCtx->m_pScene.m_entityRef;

    std::vector<ZEntityRef> s_EntsToProcess;

    for (const auto& s_Brick : s_SceneCtx->m_aLoadedBricks) {
        if (s_Brick.m_EntityRef) {
            s_EntsToProcess.push_back(s_Brick.m_EntityRef);
        }
    }

    const auto s_SceneBlueprintFactory = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(
        s_SceneCtx->m_SceneConfig.m_sceneBlueprint.GetResourceData()
    );

    const auto s_SceneNode = std::make_shared<EntityTreeNode>(
        "Scene root",
        s_SceneEnt->GetType()->m_nEntityID,
        s_SceneBlueprintFactory->m_ridResource,
        s_SceneEnt
    );

    // Entities whose logical parent is not in the tree. It has no entity of its own.
    const auto s_UnparentedNode = std::make_shared<EntityTreeNode>("Unparented entities", -1, -1, ZEntityRef());

    s_SceneNode->Children.insert(std::make_pair(s_UnparentedNode->Name, s_UnparentedNode));
    s_UnparentedNode->Parent = s_SceneNode;

    std::unordered_map<ZEntityRef, std::shared_ptr<EntityTreeNode>> s_NodeMap;
    s_NodeMap[s_SceneEnt] = s_SceneNode;

    BuildEntityTree(s_NodeMap, s_SceneNode, s_UnparentedNode, s_EntsToProcess);

    {
        std::scoped_lock s_Lock(m_EntityTreeMutex);
        m_EntityTree = s_SceneNode;
        m_UnparentedEntitiesNode = s_UnparentedNode;
        m_EntityTreeMap.swap(s_NodeMap);
    }

    Logger::Info("[NavKitSDKMod] Built the entity tree ({} entities).", m_EntityTreeMap.size());

    m_Server.OnEntityTreeRebuilt();
}

void NavKitSDKMod::BuildEntityTree(
    std::unordered_map<ZEntityRef, std::shared_ptr<EntityTreeNode>>& p_NodeMap,
    const std::shared_ptr<EntityTreeNode>& p_SceneNode,
    const std::shared_ptr<EntityTreeNode>& p_UnparentedNode,
    const std::vector<ZEntityRef>& p_Entities
) {
    // Go through a first pass by creating all the nodes of the tree using a BFS
    // approach. We'll also opportunistically assign children nodes to parents we've
    // seen before. Then, as a second pass we'll go through and assign the remaining
    // children nodes to their parents.

    std::queue<std::pair<ZEntityBlueprintFactoryBase*, ZEntityRef>> s_NodeQueue;
    std::queue<std::shared_ptr<EntityTreeNode>> s_ParentlessNodes;

    for (const auto& s_Entity : p_Entities) {
        if (!s_Entity) {
            continue;
        }

        if (const auto s_BpFactory = s_Entity.GetBlueprintFactory()) {
            s_NodeQueue.emplace(s_BpFactory, s_Entity);
        }
    }

    while (!s_NodeQueue.empty()) {
        // Pop the next factory and its root entity off the queue.
        auto [s_CurrentFactory, s_CurrentRoot] = s_NodeQueue.front();
        s_NodeQueue.pop();

        const auto s_SubEntityCount = s_CurrentFactory->GetSubEntitiesCount();
        const bool s_IsTemplateEntityBlueprintFactory = s_CurrentFactory->IsTemplateEntityBlueprintFactory();
        const bool s_IsAspectEntityBlueprintFactory = s_CurrentFactory->IsAspectEntityBlueprintFactory();

        // Go through each of its sub-entities and create nodes for them.
        for (int i = 0; i < s_SubEntityCount; ++i) {
            const ZEntityRef s_SubEntity = s_CurrentFactory->GetSubEntity(s_CurrentRoot.m_pObj, i);
            const auto s_SubEntityFactory = s_CurrentFactory->GetSubEntityBlueprint(i);

            if (!s_SubEntity.GetEntity() || !s_SubEntity->GetType()) {
                continue;
            }

            // Skip the root entity of the referenced factory.
            if (p_NodeMap.contains(s_SubEntity)) {
                // Enqueue the sub-entities of the referenced factory, so they are processed even though the root
                // entity is skipped.
                if (s_SubEntityFactory && s_SubEntityFactory->GetSubEntitiesCount() > 0) {
                    s_NodeQueue.emplace(s_SubEntityFactory, s_SubEntity);
                }

                continue;
            }

            const auto s_SubEntityID = s_SubEntity->GetType()->m_nEntityID;
            std::string s_EntityName = "<No name>";

            // If our current factory is a template factory, we can get the name of the entity from it.
            if (s_IsTemplateEntityBlueprintFactory) {
                const auto s_TemplateBpFactory = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(s_CurrentFactory);

                if (s_TemplateBpFactory->m_pTemplateEntityBlueprint) {
                    s_EntityName = s_TemplateBpFactory->m_pTemplateEntityBlueprint->subEntities[i].entityName;
                }
            }
            else if (s_IsAspectEntityBlueprintFactory) {
                const auto s_AspectEntityBlueprintFactory = reinterpret_cast<ZAspectEntityBlueprintFactory*>(
                    s_CurrentFactory
                );
                const uint32_t s_AspectIndex = s_AspectEntityBlueprintFactory->m_aSubEntitiesLookUp[i].m_nAspectIdx;
                const uint32_t s_SubEntityIndex =
                    s_AspectEntityBlueprintFactory->m_aSubEntitiesLookUp[i].m_nSubentityIdx;
                const auto s_TemplateBpFactory = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(
                    s_AspectEntityBlueprintFactory->m_aBlueprintFactories[s_AspectIndex]
                );

                if (s_TemplateBpFactory->m_pTemplateEntityBlueprint) {
                    s_EntityName =
                        s_TemplateBpFactory->m_pTemplateEntityBlueprint->subEntities[s_SubEntityIndex].entityName;
                }
            }

            const auto s_EntityHumanName = fmt::format("{} ({:016x})", s_EntityName, s_SubEntityID);

            const auto s_SubEntityNode = std::make_shared<EntityTreeNode>(
                s_EntityHumanName,
                s_SubEntityID,
                s_CurrentFactory->m_ridResource,
                s_SubEntity
            );

            // If we have already seen the logical parent of this sub-entity, add it to the parent's children.
            // Otherwise, add it to the parentless nodes queue.
            const auto s_LogicalParent = s_SubEntity.GetLogicalParent();
            const auto s_ParentNode = s_LogicalParent ? p_NodeMap.find(s_LogicalParent) : p_NodeMap.end();

            if (s_ParentNode != p_NodeMap.end()) {
                s_ParentNode->second->Children.insert({ s_EntityHumanName, s_SubEntityNode });
                s_SubEntityNode->Parent = s_ParentNode->second;
            }
            else {
                s_ParentlessNodes.push(s_SubEntityNode);
            }

            // If the sub-entity has a factory with more sub-entities, add it to the queue.
            if (s_SubEntityFactory && s_SubEntityFactory->GetSubEntitiesCount() > 0) {
                s_NodeQueue.emplace(s_SubEntityFactory, s_SubEntity);
            }

            p_NodeMap[s_SubEntity] = s_SubEntityNode;
        }
    }

    // Go through the nodes and assign any remaining children to their parents.
    while (!s_ParentlessNodes.empty()) {
        const auto s_Node = s_ParentlessNodes.front();
        s_ParentlessNodes.pop();

        // Skip entities from second and later factories referenced by aspect factories.
        if (s_Node->Entity &&
            *s_Node->Entity.m_pObj &&
            reinterpret_cast<intptr_t>(*s_Node->Entity.m_pObj) & 1) {
            continue;
        }

        const auto s_LogicalParent = s_Node->Entity.GetLogicalParent();

        // If it has a logical parent and that parent is in the map, add it to the parent's children.
        if (s_LogicalParent) {
            if (const auto s_ParentNode = p_NodeMap.find(s_LogicalParent); s_ParentNode != p_NodeMap.end()) {
                s_ParentNode->second->Children.insert({ s_Node->Name, s_Node });
                s_Node->Parent = s_ParentNode->second;
                continue;
            }
        }

        // Otherwise, add it to the "Unparented entities" node.
        p_UnparentedNode->Children.insert({ s_Node->Name, s_Node });
        s_Node->Parent = p_UnparentedNode;
    }
}

bool NavKitSDKMod::HasEntityTree() {
    std::shared_lock s_Lock(m_EntityTreeMutex);
    return m_EntityTree != nullptr;
}

bool NavKitSDKMod::IsUnparentedEntitiesNode(const std::shared_ptr<EntityTreeNode>& p_Node) const {
    return p_Node == m_UnparentedEntitiesNode;
}

std::string NavKitSDKMod::GetEntityName(ZEntityRef p_Entity, bool p_WithID) {
    const auto s_It = m_EntityTreeMap.find(*p_Entity->GetID(p_Entity));

    if (s_It == m_EntityTreeMap.end()) {
        return "";
    }

    if (p_WithID) {
        return s_It->second->Name;
    }

    return s_It->second->Name.substr(0, s_It->second->Name.find_last_of(" (") - 1);
}

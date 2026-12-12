#include "NavKitSDKMod.h"

#include <queue>
#include <type_traits>

namespace {
    ZEntitySceneContext* GetSceneContext() {
#if defined(NAVKIT_GAME_HM3)
        return Globals::Hitman5Module->m_pEntitySceneContext;
#else
        return SDK()->Globals()->GameSceneflowModule->m_pEntitySceneContext;
#endif
    }

    // An entity made by the second or a later blueprint of an aspect blueprint factory, which the tree leaves out.
    bool IsSecondaryAspectEntity(const ZEntityRef p_Entity) {
        if (!p_Entity.m_pObj || !*p_Entity.m_pObj) {
            return false;
        }

#if defined(NAVKIT_GAME_HM3)
        return (reinterpret_cast<intptr_t>(*p_Entity.m_pObj) & 1) != 0;
#else
        return reinterpret_cast<int64_t>(*p_Entity.m_pObj) < 0;
#endif
    }

    // Maps the blueprint factory of each template factory under the given one to the template factory, which knows the
    // factories of its sub-entities while the blueprint factory only knows their blueprints.
    void AddTemplateFactories(
        IEntityFactory* p_Factory,
        std::unordered_map<const void*, ZTemplateEntityFactory*>& p_TemplateFactories
    ) {
        if (!p_Factory) {
            return;
        }

        if (p_Factory->IsTemplateEntityFactory()) {
            const auto s_TemplateFactory = static_cast<ZTemplateEntityFactory*>(p_Factory);
            const void* s_Blueprint = s_TemplateFactory->m_blueprintResource.GetResourceData();

            if (!s_Blueprint || !p_TemplateFactories.emplace(s_Blueprint, s_TemplateFactory).second) {
                return;
            }

            for (const auto s_SubFactory : s_TemplateFactory->m_pFactories) {
                AddTemplateFactories(s_SubFactory, p_TemplateFactories);
            }
        }
        else if (p_Factory->IsAspectEntityFactory()) {
            for (const auto& s_AspectFactory : static_cast<ZAspectEntityFactory*>(p_Factory)->m_factoryResources) {
                AddTemplateFactories(s_AspectFactory.GetResource(), p_TemplateFactories);
            }
        }
    }

    // The resource ID of a factory, for the kinds of factory a brick can name as an entity's factory.
    uint64_t FactoryResourceId(IEntityFactory* p_Factory) {
        if (!p_Factory) {
            return 0;
        }

        if (p_Factory->IsTemplateEntityFactory()) {
            return static_cast<ZTemplateEntityFactory*>(p_Factory)->m_ridResource.GetID();
        }

        if (p_Factory->IsAspectEntityFactory()) {
            return static_cast<ZAspectEntityFactory*>(p_Factory)->m_ridResource.GetID();
        }

        if (p_Factory->IsCppEntityFactory()) {
            return static_cast<ZCppEntityFactory*>(p_Factory)->m_ridResource.GetID();
        }

        return 0;
    }
}

std::vector<std::pair<ZEntityRef, ZEntityBlueprintFactoryBase*>> NavKitSDKMod::GetBrickEntities() const {
    std::vector<std::pair<ZEntityRef, ZEntityBlueprintFactoryBase*>> s_Bricks;
    const auto s_SceneCtx = GetSceneContext();

#if defined(NAVKIT_GAME_HM3)
    for (const auto& s_Brick : s_SceneCtx->m_aLoadedBricks) {
        if (s_Brick.m_EntityRef) {
            s_Bricks.emplace_back(s_Brick.m_EntityRef, s_Brick.m_EntityRef.GetBlueprintFactory());
        }
    }
#else
    for (const auto& s_Brick : s_SceneCtx->m_SceneConfig->m_aMainBricks) {
        if (s_Brick.m_EntityType && s_Brick.m_BrickFactory) {
            s_Bricks.emplace_back(
                ZEntityRef(s_Brick.m_EntityType),
                static_cast<ZEntityBlueprintFactoryBase*>(s_Brick.m_BrickFactory->GetBlueprint())
            );
        }
    }

    // Bricks that First Light loads and unloads as the player moves through the level, such as at checkpoints.
    for (const auto& [s_BrickId, s_BrickEntity] : s_SceneCtx->m_aDynamicBrickEntities) {
        const auto s_Factory = s_SceneCtx->m_aDynamicBrickBlueprintFactories.find(s_BrickId);

        if (s_BrickEntity && s_Factory != s_SceneCtx->m_aDynamicBrickBlueprintFactories.end() && s_Factory->second) {
            s_Bricks.emplace_back(ZEntityRef(s_BrickEntity), static_cast<ZEntityBlueprintFactoryBase*>(s_Factory->second));
        }
    }
#endif

    return s_Bricks;
}

// Builds the tree of the entities of the scene's bricks, like the Editor mod's entity tree without the entities
// spawned at runtime, which NavKit does not export.
void NavKitSDKMod::RebuildEntityTree() {
    const auto s_SceneCtx = GetSceneContext();

#if defined(NAVKIT_GAME_HM3)
    const bool s_HasBricks = s_SceneCtx && s_SceneCtx->m_aLoadedBricks.size() > 0;
#else
    const bool s_HasBricks = s_SceneCtx && s_SceneCtx->m_SceneConfig && s_SceneCtx->m_SceneConfig->m_aMainBricks.size() > 0;
#endif

    if (!s_HasBricks || !s_SceneCtx->m_pScene || !s_SceneCtx->m_pScene.m_entityRef) {
        Logger::Warn("[NavKitSDKMod] Cannot build the entity tree because no scene is loaded.");
        return;
    }

    const auto s_SceneEnt = s_SceneCtx->m_pScene.m_entityRef;
    const auto s_EntsToProcess = GetBrickEntities();

#if defined(NAVKIT_GAME_HM3)
    const auto s_SceneBlueprintFactory = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(
        s_SceneCtx->m_SceneConfig.m_sceneBlueprint.GetResourceData()
    );
#else
    const auto s_SceneBlueprintFactory = reinterpret_cast<ZTemplateEntityBlueprintFactory*>(
        s_SceneCtx->m_SceneConfig->m_sceneFactoryResource.GetResource()->GetBlueprint()
    );
#endif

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

    std::unordered_map<ZEntityRef, ZEntityBlueprintFactoryBase*> s_FactoryMap;
    s_FactoryMap[s_SceneEnt] = s_SceneBlueprintFactory;

    std::unordered_map<const void*, ZTemplateEntityFactory*> s_TemplateFactoryMap;

#if defined(NAVKIT_GAME_HM3)
    for (const auto& s_Brick : s_SceneCtx->m_aLoadedBricks) {
        TResourcePtr<IEntityFactory> s_BrickFactory;
        NK_GLOBALS()->ResourceManager->GetResourcePtr(s_BrickFactory, s_Brick.m_RuntimeResourceID, 0);
        AddTemplateFactories(s_BrickFactory.GetResource(), s_TemplateFactoryMap);
    }
#else
    for (const auto& s_Brick : s_SceneCtx->m_SceneConfig->m_aMainBricks) {
        AddTemplateFactories(s_Brick.m_BrickFactory, s_TemplateFactoryMap);
    }

    // First Light streams the level in as dynamic bricks, which the main bricks do not hold.
    for (const auto& [s_BrickId, s_BrickBlueprintFactory] : s_SceneCtx->m_aDynamicBrickBlueprintFactories) {
        TResourcePtr<IEntityFactory> s_BrickFactory;
        NK_GLOBALS()->ResourceManager->GetResourcePtr(s_BrickFactory, s_BrickId, 0);
        AddTemplateFactories(s_BrickFactory.GetResource(), s_TemplateFactoryMap);
    }

    // And spawns entities, such as parked vehicles, from templates that no brick holds.
    if (const auto s_EntityManager = NK_GLOBALS()->EntityManager) {
        for (const auto& [s_EntityId, s_DynamicEntity] : s_EntityManager->m_DynamicEntities) {
            AddTemplateFactories(s_DynamicEntity.second.GetResource(), s_TemplateFactoryMap);
        }
    }
#endif

    std::unordered_map<ZEntityRef, std::vector<std::pair<ZEntityBlueprintFactoryBase*, uint32_t>>> s_SubEntitySlots;

    BuildEntityTree(s_NodeMap, s_FactoryMap, s_SubEntitySlots, s_SceneNode, s_UnparentedNode, s_EntsToProcess);

    size_t s_EntityCount;

    {
        std::scoped_lock s_Lock(m_EntityTreeMutex);
        m_EntityTree = s_SceneNode;
        m_UnparentedEntitiesNode = s_UnparentedNode;
        m_EntityTreeMap.swap(s_NodeMap);
        m_BlueprintFactoryMap.swap(s_FactoryMap);
        m_TemplateFactoryMap.swap(s_TemplateFactoryMap);
        m_SubEntitySlots.swap(s_SubEntitySlots);
        s_EntityCount = m_EntityTreeMap.size();
    }

    Logger::Info("[NavKitSDKMod] Built the entity tree ({} entities).", s_EntityCount);

    m_Server.OnEntityTreeRebuilt();
}

void NavKitSDKMod::BuildEntityTree(
    std::unordered_map<ZEntityRef, std::shared_ptr<EntityTreeNode>>& p_NodeMap,
    std::unordered_map<ZEntityRef, ZEntityBlueprintFactoryBase*>& p_FactoryMap,
    std::unordered_map<ZEntityRef, std::vector<std::pair<ZEntityBlueprintFactoryBase*, uint32_t>>>& p_SubEntitySlots,
    const std::shared_ptr<EntityTreeNode>& p_SceneNode,
    const std::shared_ptr<EntityTreeNode>& p_UnparentedNode,
    const std::vector<std::pair<ZEntityRef, ZEntityBlueprintFactoryBase*>>& p_Entities
) {
    // Go through a first pass by creating all the nodes of the tree using a BFS
    // approach. We'll also opportunistically assign children nodes to parents we've
    // seen before. Then, as a second pass we'll go through and assign the remaining
    // children nodes to their parents.

    std::queue<std::pair<ZEntityBlueprintFactoryBase*, ZEntityRef>> s_NodeQueue;
    std::queue<std::shared_ptr<EntityTreeNode>> s_ParentlessNodes;

    for (const auto& [s_Entity, s_BpFactory] : p_Entities) {
        if (s_Entity && s_BpFactory) {
            s_NodeQueue.emplace(s_BpFactory, s_Entity);
            p_FactoryMap.emplace(s_Entity, s_BpFactory);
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
        for (std::remove_const_t<decltype(s_SubEntityCount)> i = 0; i < s_SubEntityCount; ++i) {
            const ZEntityRef s_SubEntity = s_CurrentFactory->GetSubEntity(s_CurrentRoot.m_pObj, i);
            const auto s_SubEntityFactory = s_CurrentFactory->GetSubEntityBlueprint(i);

            if (!s_SubEntity.m_pObj || !s_SubEntity.GetEntity() || !s_SubEntity->GetType()) {
                continue;
            }

#if defined(NAVKIT_GAME_KNT)
            // First Light marks the entities of the second and later blueprints of an aspect factory as it builds them.
            if (IsSecondaryAspectEntity(s_SubEntity)) {
                continue;
            }
#endif

            // The factories are walked from the outside in.
            p_SubEntitySlots[s_SubEntity].emplace_back(s_CurrentFactory, static_cast<uint32_t>(i));

            // Skip the root entity of the referenced factory.
            if (p_NodeMap.contains(s_SubEntity)) {
                // Enqueue the sub-entities of the referenced factory, so they are processed even though the root
                // entity is skipped.
                if (s_SubEntityFactory && s_SubEntityFactory->GetSubEntitiesCount() > 0) {
                    s_NodeQueue.emplace(s_SubEntityFactory, s_SubEntity);
                    p_FactoryMap.emplace(s_SubEntity, s_SubEntityFactory);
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
                    NK_ASPECT_FACTORIES(s_AspectEntityBlueprintFactory)[s_AspectIndex]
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
                p_FactoryMap.emplace(s_SubEntity, s_SubEntityFactory);
            }

            p_NodeMap[s_SubEntity] = s_SubEntityNode;
        }
    }

    // Go through the nodes and assign any remaining children to their parents.
    while (!s_ParentlessNodes.empty()) {
        const auto s_Node = s_ParentlessNodes.front();
        s_ParentlessNodes.pop();

        // Skip entities from second and later factories referenced by aspect factories.
        if (s_Node->Entity && IsSecondaryAspectEntity(s_Node->Entity)) {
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

ZEntityBlueprintFactoryBase* NavKitSDKMod::GetBlueprintFactory(const ZEntityRef p_Entity) const {
#if defined(NAVKIT_GAME_HM3)
    return p_Entity.GetBlueprintFactory();
#else
    // First Light's SDK cannot read the factory from the entity, so this uses the factories the tree was built from.
    const auto s_It = m_BlueprintFactoryMap.find(p_Entity);
    return s_It != m_BlueprintFactoryMap.end() ? s_It->second : nullptr;
#endif
}

std::pair<uint64_t, uint64_t> NavKitSDKMod::GetEntityFactoryResourceIds(const ZEntityRef p_Entity) const {
    const auto s_Slots = m_SubEntitySlots.find(p_Entity);

    if (s_Slots == m_SubEntitySlots.end()) {
        return { 0, 0 };
    }

    // The factory and blueprint of the entity in a blueprint factory that made it, if they are known.
    const auto s_FactoryInSlot = [this](
        ZEntityBlueprintFactoryBase* p_Blueprint,
        uint32_t p_Index
    ) -> std::pair<IEntityFactory*, ZEntityBlueprintFactoryBase*> {
        // An aspect blueprint factory made the entity with one of the template blueprint factories it combines.
        if (p_Blueprint && p_Blueprint->IsAspectEntityBlueprintFactory()) {
            const auto s_AspectBlueprint = reinterpret_cast<ZAspectEntityBlueprintFactory*>(p_Blueprint);

            if (p_Index >= s_AspectBlueprint->m_aSubEntitiesLookUp.size()) {
                return { nullptr, nullptr };
            }

            const auto& s_LookUp = s_AspectBlueprint->m_aSubEntitiesLookUp[p_Index];

            if (s_LookUp.m_nAspectIdx >= NK_ASPECT_FACTORIES(s_AspectBlueprint).size()) {
                return { nullptr, nullptr };
            }

            p_Blueprint = static_cast<ZEntityBlueprintFactoryBase*>(
                NK_ASPECT_FACTORIES(s_AspectBlueprint)[s_LookUp.m_nAspectIdx]
            );
            p_Index = s_LookUp.m_nSubentityIdx;
        }

        if (!p_Blueprint || !p_Blueprint->IsTemplateEntityBlueprintFactory()) {
            return { nullptr, nullptr };
        }

        const auto s_TemplateFactory = m_TemplateFactoryMap.find(p_Blueprint);

        if (s_TemplateFactory == m_TemplateFactoryMap.end() ||
            p_Index >= s_TemplateFactory->second->m_pFactories.size()) {
            return { nullptr, nullptr };
        }

        return {
            s_TemplateFactory->second->m_pFactories[p_Index],
            static_cast<ZEntityBlueprintFactoryBase*>(p_Blueprint->GetSubEntityBlueprint(p_Index))
        };
    };

    // The innermost template that the entity is an instance of: for a mesh, the template of its PRIM, which the
    // aspects and classes that it is made of inside that template know nothing of.
    for (auto s_Slot = s_Slots->second.rbegin(); s_Slot != s_Slots->second.rend(); ++s_Slot) {
        const auto [s_Factory, s_Blueprint] = s_FactoryInSlot(s_Slot->first, s_Slot->second);

        if (s_Factory && s_Blueprint && s_Factory->IsTemplateEntityFactory()) {
            return { FactoryResourceId(s_Factory), s_Blueprint->m_ridResource.GetID() };
        }
    }

    return { 0, 0 };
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

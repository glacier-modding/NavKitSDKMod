#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "Game.h"

#if defined(NAVKIT_GAME_HM3)
#include "CameraView.h"
#endif
#include "EntityTreeNode.h"
#include "NavKitGame.h"
#include "NavKitScene.h"
#include "NavKitServer.h"

// The mod for HITMAN 3 and 007 First Light.
class NavKitSDKMod : public NavKitPluginBase, public INavKitGame {
public:
    using SceneEntities = std::vector<std::tuple<std::vector<std::string>, Quat, ZEntityRef>>;
    using MeshBatchCallback = std::function<void(
        std::vector<NavKitMeshEntity>&,
        std::map<std::string, NavKitMatiTextures>&,
        std::map<std::string, std::vector<std::string>>&,
        bool
    )>;

    NavKitSDKMod();
    ~NavKitSDKMod() override;

    void Init() override;
    void OnEngineInitialized() override;

    // INavKitGame
    void QueueTask(std::function<void()> p_Task) override;
    // Builds the entity tree. Runs on the update thread.
    void RebuildEntityTree() override;
    void SendNavKitScene(bool p_OnlyCollidableMeshes, const SendFn& p_Send) override;
    std::string GetHitmanEntityJson() override;
#if defined(NAVKIT_GAME_HM3)
    void ShowCameraView(
        const std::array<float, 3>& p_Eye, const std::array<float, 3>& p_Target, float p_FovDegrees,
        const std::string& p_ActorName
    ) override;
    void ResetCameraView() override;
#endif

    bool HasEntityTree();
    std::string GetEntityName(ZEntityRef p_Entity, bool p_WithID = true);
    // The blueprint factory that built the sub-entities of the entity, when it is the root of a template or a brick.
    ZEntityBlueprintFactoryBase* GetBlueprintFactory(ZEntityRef p_Entity) const;
    // The resource IDs of the template (TEMP) and blueprint (TBLU) that the entity's defining template made it from,
    // as a Glacier brick names them for the entity's factory and blueprint, or 0 when they are not known.
    std::pair<uint64_t, uint64_t> GetEntityFactoryResourceIds(ZEntityRef p_Entity) const;

    // Scene export. These run on the update thread, after the entity tree has been built.
    void FindNavKitSceneMeshes(bool p_OnlyCollidableMeshes, const MeshBatchCallback& p_SendMeshBatch);
    SceneEntities FindEntitiesByType(const std::string& p_EntityType, const std::string& p_Hash);
    static Quat GetWorldQuat(ZEntityRef p_Entity);
    // The hash of the PRIM at the resource index, with the materials of its meshes and the textures of those added to
    // the maps, which the scene sends as matis and primMatis.
    static std::string CollectPrimMaterials(
        ZResourceIndex p_PrimResourceIndex,
        std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
        std::map<std::string, std::vector<std::string>>& p_PrimMatis
    );

private:
    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void ProcessTasks();

    // The root entities of the scene's bricks, with the blueprint factories that built their entities.
    std::vector<std::pair<ZEntityRef, ZEntityBlueprintFactoryBase*>> GetBrickEntities() const;
    void BuildEntityTree(
        std::unordered_map<ZEntityRef, std::shared_ptr<EntityTreeNode>>& p_NodeMap,
        std::unordered_map<ZEntityRef, ZEntityBlueprintFactoryBase*>& p_FactoryMap,
        std::unordered_map<ZEntityRef, std::vector<std::pair<ZEntityBlueprintFactoryBase*, uint32_t>>>& p_SubEntitySlots,
        const std::shared_ptr<EntityTreeNode>& p_SceneNode,
        const std::shared_ptr<EntityTreeNode>& p_UnparentedNode,
        const std::vector<std::pair<ZEntityRef, ZEntityBlueprintFactoryBase*>>& p_Entities
    );
    bool IsUnparentedEntitiesNode(const std::shared_ptr<EntityTreeNode>& p_Node) const;

    static std::string GetCollisionHash(ZEntityRef p_Entity);
    static Quat GetQuatFromProperty(ZEntityRef p_Entity);
    static Quat GetParentQuat(ZEntityRef p_Entity);
    std::pair<std::string, std::string> FindRoomForEntity(
        ZEntityRef p_Entity, const std::unordered_map<std::string, std::string>& p_RoomNameToFolderName
    );
    void FindZGeomEntityMesh(
        std::vector<NavKitMeshEntity>& p_Entities,
        const std::shared_ptr<EntityTreeNode>& p_Node,
        const TArray<SInterfaceData>& p_Interfaces,
        const std::unordered_map<std::string, std::string>& p_RoomNameToFolderName,
        std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
        std::map<std::string, std::vector<std::string>>& p_PrimMatis,
        bool p_OnlyCollidableMeshes
    );
    void FindZPrimitiveProxyEntityMesh(
        std::vector<NavKitMeshEntity>& p_Entities,
        const std::shared_ptr<EntityTreeNode>& p_Node,
        const TArray<SInterfaceData>& p_Interfaces,
        const std::unordered_map<std::string, std::string>& p_RoomNameToFolderName,
        std::map<std::string, NavKitMatiTextures>& p_MatiTextures,
        std::map<std::string, std::vector<std::string>>& p_PrimMatis,
        bool p_OnlyCollidableMeshes
    );

#if defined(NAVKIT_GAME_HM3)
    DECLARE_PLUGIN_DETOUR(NavKitSDKMod, bool, OnLoadScene, ZEntitySceneContext* th, SSceneInitParameters& p_Parameters);
#else
    DECLARE_PLUGIN_DETOUR(NavKitSDKMod, void, OnCreateScene, ZEntitySceneContext* th);
#endif
    DECLARE_PLUGIN_DETOUR(NavKitSDKMod, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene);

private:
    std::mutex m_TaskQueueMutex;
    std::vector<std::function<void()>> m_TaskQueue;

#if defined(NAVKIT_GAME_HM3)
    CameraView m_CameraView;
#endif

    std::shared_mutex m_EntityTreeMutex;
    std::shared_ptr<EntityTreeNode> m_EntityTree;
    std::shared_ptr<EntityTreeNode> m_UnparentedEntitiesNode;
    std::unordered_map<ZEntityRef, std::shared_ptr<EntityTreeNode>> m_EntityTreeMap;
    std::unordered_map<ZEntityRef, ZEntityBlueprintFactoryBase*> m_BlueprintFactoryMap;
    // The template factories of the scene's bricks and their sub-templates, by the blueprint factories they made.
    std::unordered_map<const void*, ZTemplateEntityFactory*> m_TemplateFactoryMap;
    // The blueprint factories that made each entity of the tree, with the entity's index in each, from the outermost
    // in: the root entity of a template is also its parent's instance of the template.
    std::unordered_map<ZEntityRef, std::vector<std::pair<ZEntityBlueprintFactoryBase*, uint32_t>>> m_SubEntitySlots;

    // Declared last, so it shuts down before the tree and the task queue that its requests use.
    NavKitServer m_Server;
};

#if defined(NAVKIT_GAME_HM3)
DECLARE_ZHM_PLUGIN(NavKitSDKMod)
#else
DECLARE_ZKNT_PLUGIN(NavKitSDKMod)
#endif

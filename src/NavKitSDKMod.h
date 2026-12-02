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

#include <IPluginInterface.h>

#include <Glacier/ZEntity.h>
#include <Glacier/ZMath.h>
#include <Glacier/ZScene.h>

#include "EntityTreeNode.h"
#include "NavKitScene.h"
#include "NavKitServer.h"

class NavKitSDKMod : public IPluginInterface {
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

    // Runs the task on the game's update thread, where the scene can be read.
    void QueueTask(std::function<void()> p_Task);

    // Entity tree. RebuildEntityTree runs on the update thread.
    void RebuildEntityTree();
    bool HasEntityTree();
    std::string GetEntityName(ZEntityRef p_Entity, bool p_WithID = true);

    // Scene export. These run on the update thread, after the entity tree has been built.
    void FindNavKitSceneMeshes(bool p_OnlyCollidableMeshes, const MeshBatchCallback& p_SendMeshBatch);
    SceneEntities FindEntitiesByType(const std::string& p_EntityType, const std::string& p_Hash);
    static Quat GetWorldQuat(ZEntityRef p_Entity);

private:
    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void ProcessTasks();

    void BuildEntityTree(
        std::unordered_map<ZEntityRef, std::shared_ptr<EntityTreeNode>>& p_NodeMap,
        const std::shared_ptr<EntityTreeNode>& p_SceneNode,
        const std::shared_ptr<EntityTreeNode>& p_UnparentedNode,
        const std::vector<ZEntityRef>& p_Entities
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
        bool p_OnlyCollidableMeshes
    );

    DECLARE_PLUGIN_DETOUR(NavKitSDKMod, bool, OnLoadScene, ZEntitySceneContext* th, SSceneInitParameters& p_Parameters);
    DECLARE_PLUGIN_DETOUR(NavKitSDKMod, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene);

private:
    std::mutex m_TaskQueueMutex;
    std::vector<std::function<void()>> m_TaskQueue;

    std::shared_mutex m_EntityTreeMutex;
    std::shared_ptr<EntityTreeNode> m_EntityTree;
    std::shared_ptr<EntityTreeNode> m_UnparentedEntitiesNode;
    std::unordered_map<ZEntityRef, std::shared_ptr<EntityTreeNode>> m_EntityTreeMap;

    // Declared last, so it shuts down before the tree and the task queue that its requests use.
    NavKitServer m_Server;
};

DECLARE_ZHM_PLUGIN(NavKitSDKMod)

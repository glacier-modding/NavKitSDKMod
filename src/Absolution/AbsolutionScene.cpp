#include "Absolution/AbsolutionScene.h"

#include <format>
#include <sstream>
#include <unordered_set>

#include <Glacier/ZModule.h>
#include <Glacier/ZRender.h>
#include <Glacier/ZResource.h>
#include <Glacier/ZScene.h>

#include <Globals.h>
#include <Logging.h>

#include "GameInfo.h"
#include "JsonHelpers.h"

#include "Absolution/NavKitSDKMod.h"

namespace {
    // A template inside a template inside a brick is deep already; this only stops a cycle.
    constexpr int c_MaxDepth = 64;

    bool IsTemplateFactory(const IEntityBlueprintFactory* p_Factory) {
        return p_Factory && *reinterpret_cast<void* const*>(p_Factory) == Globals::ZTemplateEntityBlueprintFactoryVFTbl;
    }

    bool IsAspectFactory(const IEntityBlueprintFactory* p_Factory) {
        return p_Factory && *reinterpret_cast<void* const*>(p_Factory) == Globals::ZAspectEntityBlueprintFactoryVFTbl;
    }

    /// The template an entity is built from: the factory itself, or the first factory of an aspect, followed through
    /// aspects of aspects. Null when it is not built from a template.
    ZTemplateEntityBlueprintFactory* TemplateFactoryOf(IEntityBlueprintFactory* p_Factory) {
        for (int i = 0; i < 16 && IsAspectFactory(p_Factory); ++i) {
            const auto s_AspectFactory = static_cast<ZAspectEntityBlueprintFactory*>(p_Factory);
            p_Factory = s_AspectFactory->m_aspectFactories.Size() > 0 ? s_AspectFactory->m_aspectFactories[0] : nullptr;
        }

        return IsTemplateFactory(p_Factory) ? static_cast<ZTemplateEntityBlueprintFactory*>(p_Factory) : nullptr;
    }

    // The runtime resource ID of a resource, in hex. NavKit finds the PRIM by it in the header libraries of the game's
    // install, which list a resource in a library by the same ID the game gives it: the library flag and the
    // resource's index in its high half, and the library in its low half, such as 80000292BA2C5E17.
    std::string ResourceHash(const ZRuntimeResourceID& p_Resource) {
        return std::format("{:016X}", p_Resource.GetID());
    }

    ZEntitySceneContext* GetSceneContext() {
        return Globals::Hitman5Module ? Globals::Hitman5Module->m_pSceneContext : nullptr;
    }
}

void AbsolutionScene::Clear() {
    m_Built = false;
    m_Entities.clear();
}

void AbsolutionScene::Rebuild() {
    Clear();

    const auto s_SceneCtx = GetSceneContext();

    if (!s_SceneCtx || !s_SceneCtx->m_pLoadedScene.m_pEntityTypePtrPtr) {
        Logger::Warn("[NavKitSDKMod] Cannot build the entity tree because no scene is loaded.");
        return;
    }

    const auto s_SceneFactory = s_SceneCtx->m_sceneBlueprintResource.GetRawPointer();

    if (!IsTemplateFactory(s_SceneFactory)) {
        Logger::Warn("[NavKitSDKMod] Cannot build the entity tree because the scene's blueprint is not loaded.");
        return;
    }

    Walk(s_SceneCtx->m_pLoadedScene, static_cast<ZTemplateEntityBlueprintFactory*>(s_SceneFactory), 0);
    m_Built = true;

    Logger::Info("[NavKitSDKMod] Built the entity tree ({} entities).", m_Entities.size());
}

// Like the Editor mod's AddChildren and AddReferencedChildren: each sub-entity of a template is found at its offset from
// the template's root entity, and a sub-entity built from another template (or an aspect of one) is the root of that
// template's entities. That includes the template's own root, which is often built from yet another template.
void AbsolutionScene::Walk(const ZEntityRef p_Root, ZTemplateEntityBlueprintFactory* p_Factory, const int p_Depth) {
    if (!p_Root.m_pEntityTypePtrPtr || !p_Factory || p_Depth > c_MaxDepth) {
        return;
    }

    const auto s_Count = p_Factory->m_blueprintResources.Size();

    if (p_Factory->m_aSubEntityOffsets.Size() < s_Count) {
        return;
    }

    for (uint32_t i = 0; i < s_Count; ++i) {
        const ZEntityRef s_SubEntity = p_Factory->GetSubEntity(p_Root.m_pEntityTypePtrPtr, static_cast<int32_t>(i));

        if (!s_SubEntity.m_pEntityTypePtrPtr || !*s_SubEntity.m_pEntityTypePtrPtr) {
            continue;
        }

        // The root of a template is the entity of the template that holds it, which was visited there, under the name
        // it is known by. Only the scene's root is visited as a root.
        if (i != static_cast<uint32_t>(p_Factory->m_rootEntityIndex) || p_Depth == 0) {
            Visit(s_SubEntity, p_Factory, static_cast<int32_t>(i));
        }

        if (ZTemplateEntityBlueprintFactory* s_SubFactory = TemplateFactoryOf(p_Factory->GetBlueprintResource(i))) {
            Walk(s_SubEntity, s_SubFactory, p_Depth + 1);
        }
    }
}

void AbsolutionScene::Visit(const ZEntityRef p_Entity, const ZTemplateEntityBlueprintFactory* p_Factory, const int32_t p_Index) {
    const uint64_t s_BlueprintId = p_Factory->m_ridResource.GetID();
    std::string s_Name = Mod()->GetBlueprintEntityName(s_BlueprintId, p_Index);

    if (s_Name.empty()) {
        // The blueprint was loaded before the mod, so its names were not seen.
        s_Name = std::format("Entity {}", p_Index);
    }

    m_Entities.push_back({p_Entity, s_BlueprintId, p_Index, std::move(s_Name)});
}

std::string AbsolutionScene::EntityId(const Entity& p_Entity) {
    // Absolution's blueprints index their entities instead of giving them IDs. The low half of the blueprint's runtime
    // resource ID and the index tell the entity apart from the others in the scene.
    return std::format("{:08x}{:08x}", static_cast<uint32_t>(p_Entity.BlueprintId), static_cast<uint32_t>(p_Entity.Index));
}

std::vector<AbsolutionScene::Mesh> AbsolutionScene::FindMeshes() const {
    std::vector<Mesh> s_Meshes;
    std::unordered_set<ZEntityType**> s_Seen;

    for (size_t i = 0; i < m_Entities.size(); ++i) {
        const auto& s_Entity = m_Entities[i];

        if (!s_Seen.insert(s_Entity.Ref.m_pEntityTypePtrPtr).second) {
            continue;
        }

        const auto s_Geom = s_Entity.Ref.QueryInterfacePtr<ZGeomEntity>();

        if (!s_Geom) {
            continue;
        }

        const ZResourcePtr s_Prim = s_Geom->GetResourcePtr();

        if (!s_Prim.m_pResourceStub) {
            continue;
        }

        const auto s_Transform = s_Geom->GetObjectToWorldMatrix().Decompose();
        const auto& s_Quat = s_Transform.m_Quaternion.m;

        Mesh s_Mesh;
        s_Mesh.EntityIndex = i;
        s_Mesh.PrimResource = ResourceHash(s_Prim.m_pResourceStub->m_ridResource);
        s_Mesh.Position = s_Transform.m_Position;
        s_Mesh.Rotation = SVector4(s_Quat.x, s_Quat.y, s_Quat.z, s_Quat.w);
        s_Mesh.Scale = s_Transform.m_Scale;
        // Static collision is an aspect of the geometry entity.
        s_Mesh.IsCollidable =
            s_Entity.Ref.HasInterface("ZStaticPhysicsAspect") || s_Entity.Ref.HasInterface("IStaticPhysics");
        s_Meshes.push_back(std::move(s_Mesh));
    }

    return s_Meshes;
}

std::string AbsolutionScene::WriteEntityJson(
    const std::string& p_Id, const std::string& p_Name, const SVector3& p_Position, const SVector4& p_Rotation,
    const SVector3& p_Scale
) {
    std::ostringstream s_Stream;
    s_Stream << "{" << write_json("id") << ":" << write_json(p_Id) << ",";
    s_Stream << write_json("name") << ":" << write_json(p_Name) << ",";
    s_Stream << write_json("position") << ":{" << write_json("x") << ":" << write_json(p_Position.x) << ","
        << write_json("y") << ":" << write_json(p_Position.y) << "," << write_json("z") << ":"
        << write_json(p_Position.z) << "},";
    s_Stream << write_json("rotation") << ":{" << write_json("x") << ":" << write_json(p_Rotation.x) << ","
        << write_json("y") << ":" << write_json(p_Rotation.y) << "," << write_json("z") << ":"
        << write_json(p_Rotation.z) << "," << write_json("w") << ":" << write_json(p_Rotation.w) << "},";
    s_Stream << write_json("scale") << ":{" << write_json("type") << ":" << write_json("SVector3") << ","
        << write_json("data") << ":{" << write_json("x") << ":" << write_json(p_Scale.x) << "," << write_json("y")
        << ":" << write_json(p_Scale.y) << "," << write_json("z") << ":" << write_json(p_Scale.z) << "}}";
    s_Stream << "}";
    return s_Stream.str();
}

void AbsolutionScene::Send(
    const bool p_OnlyCollidableMeshes, const std::vector<std::string>& p_SeedPoints, const INavKitGame::SendFn& p_Send
) const {
    const auto s_Meshes = FindMeshes();
    size_t s_CollidableCount = 0;

    for (const auto& s_Mesh : s_Meshes) {
        s_CollidableCount += s_Mesh.IsCollidable ? 1 : 0;
    }

    // Which geometry has collision is read from the aspects of its entity. If none was found, that reading does not
    // work for this scene, and all of the geometry is better than none.
    const bool s_FilterCollidable = p_OnlyCollidableMeshes && s_CollidableCount > 0;

    if (p_OnlyCollidableMeshes && s_CollidableCount == 0 && !s_Meshes.empty()) {
        Logger::Warn("[NavKitSDKMod] Found no geometry with collision, so sending all {} meshes.", s_Meshes.size());
    }

    Logger::Info(
        "[NavKitSDKMod] Sending {} of {} meshes ({} with collision).",
        s_FilterCollidable ? s_CollidableCount : s_Meshes.size(), s_Meshes.size(), s_CollidableCount
    );

    p_Send(std::string(R"({"version":1,"game":)") + write_json(c_NavKitGameId) + R"(,"meshes":[)");

    constexpr size_t c_BatchSize = 500;
    std::ostringstream s_Batch;
    size_t s_InBatch = 0;
    bool s_AnySent = false;

    const auto s_Flush = [&] {
        if (s_InBatch == 0) {
            return;
        }

        if (s_AnySent) {
            p_Send(",");
        }

        p_Send(s_Batch.str());
        s_Batch.str({});
        s_Batch.clear();
        s_InBatch = 0;
        s_AnySent = true;
    };

    for (const auto& s_Mesh : s_Meshes) {
        if (s_FilterCollidable && !s_Mesh.IsCollidable) {
            continue;
        }

        const auto& s_Entity = m_Entities[s_Mesh.EntityIndex];

        if (s_InBatch > 0) {
            s_Batch << ",";
        }

        // Absolution has no ALOC collision resources and no rooms that NavKit uses.
        s_Batch << "{" << write_json("alocHash") << ":" << write_json("") << ",";
        s_Batch << write_json("primHash") << ":" << write_json(s_Mesh.PrimResource) << ",";
        s_Batch << write_json("roomName") << ":" << write_json("") << ",";
        s_Batch << write_json("roomFolderName") << ":" << write_json("") << ",";
        s_Batch << write_json("isWater") << ":false,";
        s_Batch << write_json("entity") << ":"
            << WriteEntityJson(EntityId(s_Entity), s_Entity.Name, s_Mesh.Position, s_Mesh.Rotation, s_Mesh.Scale);
        s_Batch << "}";

        if (++s_InBatch == c_BatchSize) {
            s_Flush();
        }
    }

    s_Flush();

    p_Send("],\"pfBoxes\":[],\"pfSeedPoints\":[");

    for (size_t i = 0; i < p_SeedPoints.size(); ++i) {
        p_Send(i == 0 ? p_SeedPoints[i] : "," + p_SeedPoints[i]);
    }

    // The sections of HITMAN 3's scene that Absolution has no entities for, so the scene has the same shape.
    for (const char* s_Key : {
             "gates", "rooms", "roomVolumes", "aiAreaWorld", "aiArea", "volumeBoxes", "volumeSpheres",
             "volumeShapes", "mapSpaceConfigs", "uiControls", "scatters", "voxelSpaces", "backdrops", "crowds", "matis",
             "primMatis"
         }) {
        p_Send(std::format("],\"{}\":[", s_Key));
    }

    p_Send("]}");
}

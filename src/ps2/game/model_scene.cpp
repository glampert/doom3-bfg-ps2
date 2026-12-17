// ================================================================================================
// File: model_scene.cpp
// Brief: ps2_models (debug builds): md5 models placed in Common's render world as render entities with
// no game entity behind them, posed by id's code (the model's default pose, or
// idGameEdit::ANIM_CreateAnimFrame at a time, as idAnimator builds a frame), and drawn by the world
// pass through id's CPU skinning (world_models.cpp). An attached model (a head) stands at a joint of
// another and turns with it from the bind pose, as idActor::SetupHead binds a head. 'skin vu' draws the
// models' cooked D3SK batches (the mesh's .d3sk beside it) through VU1 skinning instead. 'play' poses an
// entity every frame at its animation on the scene clock (16 ms a Common frame while it runs, wrapped by
// the animation's length), as the game's idAnimator would at game time. 'weapon' sets an entity's
// weaponDepthHack and 'viewids' its allowSurfaceInViewID and suppressSurfaceInViewID, as idWeapon and
// idPlayer set the view weapon's and the player's own. R4's reference scene
// (docs/plans/ENTITY_RENDERING.md, E1, E3 to E5; model_reference.py models the same).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/model_scene.h"

#if PS2_D3BFG_DEBUG

#include "ps2/renderer/pipeline_wait.h"
#include "ps2/renderer/skin_format.h"
#include "ps2/renderer/world.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"
#include "ps2/ui/hud.h"

#include <kernel.h>

#include <idlib/precompiled.h>

// Kept after precompiled.h, which declares the game's types.
#include <d3xp/Game_local.h>

#include <cstring>
#include <new>

namespace
{

using ps2::Log;
using ps2::LogLevel;

static constexpr int kMaxEntities = static_cast<int>(ps2::renderer::world::kMaxSceneModels);

// Culling bounds: the reference pose's, grown by this much for a pose that reaches further.
static constexpr float kBoundsMargin = 64.0f;

struct SceneEntity
{
    idStrStatic<32> name;
    idRenderModel * model;
    idJointMat * joints;
    renderEntity_t parms;
    qhandle_t handle;
    int parent;       // the entity it is attached to, or -1
    jointHandle_t joint;
    idMat3 bindAxis;  // the parent joint's rotation in the parent's default pose
    const idMD5Anim * playing; // the animation it plays on the scene clock, or null
};

static int s_count = 0;

// The cooked skins of the scene's meshes, one per mesh: the file (64-byte aligned) and the batches'
// joint colours, both written back from the data cache since the DMA reads them.
struct LoadedSkin
{
    const idRenderModel * model;
    void * file;
    u32 * colors;
    ps2::renderer::world::SceneSkin skin;
};

static int s_skinCount = 0;

// The scene clock playing entities sample (ms): it advances a game frame's 16 ms each Common frame while
// it runs. The last frame's posing: the entities and joints posed, and the EE cycles of its three steps.
static constexpr int kFrameMs = 16;
static int s_clock = 0;
static bool s_clockRunning = false;

struct AnimCost
{
    u32 entities;
    u32 joints;
    u32 decodeCycles;  // ConvertTimeToFrame and GetInterpolatedFrame: the frames decoded and blended
    u32 convertCycles; // ConvertJointQuatsToJointMats
    u32 chainCycles;   // the parent chain
};

static AnimCost s_animCost = {};

// A playing entity's frame as id decodes it, and the joint list it decodes (every joint): an md5 model
// has at most 256 joints (vertices name them by byte).
static constexpr int kMaxModelJoints = 256;

// The scene's state lives on the heap while the scene holds a model (TAG_DEBUG): a debug image that
// never places one keeps its memory.
struct SceneState
{
    SceneEntity entities[kMaxEntities];
    LoadedSkin skins[kMaxEntities];
    alignas(16) idJointQuat frame[kMaxModelJoints];
    int allJoints[kMaxModelJoints];
    int parents[kMaxModelJoints];
};

static SceneState * s_state = nullptr;
static SceneEntity * s_entities = nullptr;
static LoadedSkin * s_skins = nullptr;
static idJointQuat * s_frame = nullptr;
static int * s_allJoints = nullptr;
static int * s_parents = nullptr;

// Allocates the scene's state for its first model; false, logged, when there is no memory for it.
PS2_COLD_FUNC bool AcquireState()
{
    if (s_state != nullptr)
    {
        return true;
    }

    void * const block = ps2::system::heap::TryAlloc(sizeof(SceneState), TAG_DEBUG, alignof(SceneState));

    if (block == nullptr)
    {
        Log(LogLevel::Error, "[D3BFG] MODELS refused: no memory for the scene (%u bytes)\n", static_cast<u32>(sizeof(SceneState)));
        return false;
    }

    s_state = new (block) SceneState();
    s_entities = s_state->entities;
    s_skins = s_state->skins;
    s_frame = s_state->frame;
    s_allJoints = s_state->allJoints;
    s_parents = s_state->parents;
    return true;
}

PS2_COLD_FUNC void ReleaseState()
{
    if (s_state == nullptr)
    {
        return;
    }

    s_state->~SceneState();
    ps2::system::heap::Free(s_state);
    s_state = nullptr;
    s_entities = nullptr;
    s_skins = nullptr;
    s_frame = nullptr;
    s_allJoints = nullptr;
    s_parents = nullptr;
}

// The cycles as microseconds: COP0 Count runs at 294.912 MHz.
u32 Microseconds(u32 cycles)
{
    return static_cast<u32>(static_cast<u64>(cycles) * 1000U / 294912U);
}

// The bytes of a joint array of 'count' joints, rounded as id rounds them (SIMD_ROUND_JOINTS).
int JointBytes(int count)
{
    return SIMD_ROUND_JOINTS(count) * static_cast<int>(sizeof(idJointMat));
}

// The cooked skin of 'mesh' (its .d3sk), loaded once per model; null, logged, when there is none.
PS2_COLD_FUNC const ps2::renderer::world::SceneSkin * LoadSkin(const idRenderModel & model, const char * mesh)
{
    for (int index = 0; index < s_skinCount; ++index)
    {
        if (s_skins[index].model == &model)
        {
            return &s_skins[index].skin;
        }
    }

    idStrStatic<MAX_OSPATH> path = mesh;
    path.SetFileExtension(".d3sk");
    idFile * const file = fileSystem->OpenFileRead(path.c_str());

    if (file == nullptr)
    {
        Log(LogLevel::Warning, "[D3BFG] MODELS no cooked skin %s: the VU path leaves %s out\n", path.c_str(), mesh);
        return nullptr;
    }

    const int length = file->Length();
    void * const storage = length > 0 && static_cast<u32>(length) <= ps2::renderer::skin::kMaxFileBytes
                               ? ps2::system::heap::TryAlloc(static_cast<size_t>(length), TAG_RENDER, ps2::renderer::skin::kPacketAlignment)
                               : nullptr;
    const bool read = storage != nullptr && file->Read(storage, length) == length;
    delete file;

    LoadedSkin & loaded = s_skins[s_skinCount];
    const char * const refused = read ? ps2::renderer::skin::Validate(static_cast<const u8 *>(storage), static_cast<u32>(length), loaded.skin.sections)
                                      : "unreadable";

    if (refused != nullptr || loaded.skin.sections.jointCount != static_cast<u32>(model.NumJoints()))
    {
        Log(LogLevel::Error, "[D3BFG] MODELS skin %s refused: %s\n", path.c_str(), refused != nullptr ? refused : "not the mesh's joints");

        if (storage != nullptr)
        {
            ps2::system::heap::Free(storage);
        }

        loaded = {};
        return nullptr;
    }

    const u32 colorBytes = loaded.skin.sections.batchCount * ps2::renderer::world::kMaxBatchColorWords * static_cast<u32>(sizeof(u32));
    loaded.colors = static_cast<u32 *>(ps2::system::heap::TryAlloc(colorBytes, TAG_RENDER, 64));

    if (loaded.colors == nullptr)
    {
        Log(LogLevel::Error, "[D3BFG] MODELS skin %s refused: no memory for its colours\n", path.c_str());
        ps2::system::heap::Free(storage);
        loaded = {};
        return nullptr;
    }

    ps2::renderer::world::WriteSkinJointColors(loaded.skin.sections, loaded.colors);
    SyncDCache(storage, static_cast<u8 *>(storage) + length);
    SyncDCache(loaded.colors, reinterpret_cast<u8 *>(loaded.colors) + colorBytes);
    loaded.model = &model;
    loaded.file = storage;
    loaded.skin.colors = loaded.colors;
    ++s_skinCount;
    Log(LogLevel::Info, "[D3BFG] MODELS skin %s surfaces=%u batches=%u bytes=%d\n", path.c_str(), static_cast<u32>(loaded.skin.sections.surfaceCount),
        static_cast<u32>(loaded.skin.sections.batchCount), length);
    return &loaded.skin;
}

// id's skinning cvar for 'skinning': the CPU path skins in TransformVertsAndTangents, the VU path takes
// the bind pose's surfaces and jointsInverted alone.
PS2_COLD_FUNC void ApplySkinning(ps2::renderer::world::ModelSkinning skinning)
{
    cvarSystem->SetCVarBool("r_useGPUSkinning", skinning == ps2::renderer::world::ModelSkinning::Vu);
}

int Find(const char * name)
{
    for (int index = 0; index < s_count; ++index)
    {
        if (s_entities[index].name.Icmp(name) == 0)
        {
            return index;
        }
    }

    return -1;
}

// The model's default pose, model space: ConvertJointQuatsToJointMats and the parent chain.
void DefaultPose(const idRenderModel & model, idJointMat * joints)
{
    const int count = model.NumJoints();
    const idMD5Joint * const md5 = model.GetJoints();
    SIMDProcessor->ConvertJointQuatsToJointMats(joints, model.GetDefaultPose(), count);

    for (int joint = 1; joint < count; ++joint)
    {
        joints[joint] *= joints[md5[joint].parent - md5];
    }
}

// An attached entity at its parent's joint now: origin = parent's + joint * parent axis, axis = the
// joint's turn since the bind pose, then the parent's axis.
void PlaceAttached(SceneEntity & entity)
{
    const SceneEntity & parent = s_entities[entity.parent];
    const idJointMat & joint = parent.joints[entity.joint];
    entity.parms.origin = parent.parms.origin + joint.ToVec3() * parent.parms.axis;
    entity.parms.axis = entity.bindAxis.Transpose() * joint.ToMat3() * parent.parms.axis;
}

void Update(SceneEntity & entity)
{
    idRenderWorld * const world = common->RW();

    if (entity.parent >= 0)
    {
        PlaceAttached(entity);
    }

    world->UpdateEntityDef(entity.handle, &entity.parms);

    // Its attached entities follow.
    for (int index = 0; index < s_count; ++index)
    {
        if (s_entities[index].parent >= 0 && &s_entities[s_entities[index].parent] == &entity)
        {
            Update(s_entities[index]);
        }
    }
}

PS2_COLD_FUNC bool Add(const char * name, const char * mesh, int parent, const char * jointName, const idVec3 & origin, float yaw)
{
    if (!AcquireState())
    {
        return false;
    }

    if (s_count == kMaxEntities || Find(name) >= 0)
    {
        Log(LogLevel::Error, "[D3BFG] MODELS add refused: %s exists or the scene is full\n", name);
        return false;
    }

    idRenderModel * const model = renderModelManager->FindModel(mesh);

    if (model == nullptr || model->IsDefaultModel() || model->NumJoints() <= 0)
    {
        Log(LogLevel::Error, "[D3BFG] MODELS add refused: %s is no md5 mesh\n", mesh);
        return false;
    }

    SceneEntity & entity = s_entities[s_count];
    entity.name = name;
    entity.model = model;
    entity.parent = parent;
    entity.joint = INVALID_JOINT;
    entity.playing = nullptr;
    entity.bindAxis.Identity();

    if (parent >= 0)
    {
        const SceneEntity & owner = s_entities[parent];
        entity.joint = owner.model->GetJointHandle(jointName);

        if (entity.joint == INVALID_JOINT)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS attach refused: %s has no joint %s\n", owner.name.c_str(), jointName);
            return false;
        }

        idJointMat * const bind = static_cast<idJointMat *>(Mem_Alloc16(JointBytes(owner.model->NumJoints()), TAG_JOINTMAT));
        DefaultPose(*owner.model, bind);
        entity.bindAxis = bind[entity.joint].ToMat3();
        Mem_Free16(bind);
    }

    const int count = model->NumJoints();
    entity.joints = static_cast<idJointMat *>(Mem_Alloc16(JointBytes(count), TAG_JOINTMAT));
    DefaultPose(*model, entity.joints);

    memset(static_cast<void *>(&entity.parms), 0, sizeof(entity.parms));
    entity.parms.hModel = model;
    entity.parms.numJoints = count;
    entity.parms.joints = entity.joints;
    entity.parms.origin = origin;
    entity.parms.axis = idAngles(0.0f, yaw, 0.0f).ToMat3();
    entity.parms.bounds = model->Bounds(nullptr).Expand(kBoundsMargin);

    for (int parm = 0; parm < 4; ++parm)
    {
        entity.parms.shaderParms[parm] = 1.0f;
    }

    if (parent >= 0)
    {
        PlaceAttached(entity);
    }

    // The first model sets id's skinning for the scene's path.
    if (s_count == 0)
    {
        ApplySkinning(ps2::renderer::world::GetModelSkinning());
    }

    entity.handle = common->RW()->AddEntityDef(&entity.parms);
    ps2::renderer::world::SetSceneModel(entity.handle, true, LoadSkin(*model, mesh));
    ++s_count;
    Log(LogLevel::Info, "[D3BFG] MODELS added %s mesh=%s joints=%d surfaces=%d handle=%d\n", name, mesh, count, model->NumSurfaces(), entity.handle);
    return true;
}

PS2_COLD_FUNC void Clear()
{
    idRenderWorld * const world = common->RW();

    for (int index = 0; index < s_count; ++index)
    {
        world->FreeEntityDef(s_entities[index].handle);
        Mem_Free16(s_entities[index].joints);
        s_entities[index] = {};
    }

    s_count = 0;

    // The skins go once no chain reads them: FreeModels waits for the DMA.
    ps2::renderer::world::FreeModels();

    for (int index = 0; index < s_skinCount; ++index)
    {
        ps2::system::heap::Free(s_skins[index].file);
        ps2::system::heap::Free(s_skins[index].colors);
        s_skins[index] = {};
    }

    s_skinCount = 0;
    ReleaseState();
    s_clock = 0;
    s_clockRunning = false;
    s_animCost = {};
    ApplySkinning(ps2::renderer::world::ModelSkinning::Vu);
}

PS2_COLD_FUNC void Status()
{
    const ps2::renderer::world::ModelStats & stats = ps2::renderer::world::LastModelStats();
    // The EE's cost in microseconds: COP0 Count runs at 294.912 MHz.
    const u32 skinUs = static_cast<u32>(static_cast<u64>(stats.skinCycles) * 1000U / 294912U);
    const u32 packUs = static_cast<u32>(static_cast<u64>(stats.packCycles) * 1000U / 294912U);
    const AnimCost & anim = s_animCost;
    int residentAnims = 0;
    int cacheBytes = 0;
    int cacheLoads = 0;
    int cacheUnloads = 0;
    idMD5Anim::FrameCacheStats(residentAnims, cacheBytes, cacheLoads, cacheUnloads);
    Log(LogLevel::Info,
        "[D3BFG] MODELS scene=%d entities=%u surfaces=%u skipped=%u batches=%u textured=%u triangles=%u vertices=%u skinned=%u skin_us=%u "
        "pack_us=%u packet_bytes=%u peak_bytes=%u dropped=%u palette_qwords=%u depth_hacks=%u ambient_probed=%u ambient_fallbacks=%u game_entities=%u game_skins=%u translucent=%u sprites=%u clock=%d animated=%u anim_joints=%u anim_us=%u decode_us=%u convert_us=%u chain_us=%u anim_cache_bytes=%d vu0_joints=%d path=%s skipped_materials=%s "
        "decals=%u decal_batches=%u decal_vertices=%u decals_left_out=%u overlays=%u overlay_batches=%u overlays_left_out=%u "
        "overlay_builds=%u overlay_create_us=%u overlay_build_us=%u particles=%u particle_batches=%u particle_quads=%u particles_left_out=%u "
        "particle_us=%u fading=%u faded_out=%u entity_quads=%u entity_quad_batches=%u entity_quads_left_out=%u blobs=%u blobs_left_out=%u planar_shadows=%u light_shadows=%u light_glows=%u\n",
        s_count, stats.entities, stats.surfaces, stats.skipped, stats.batches, stats.textured, stats.triangles, stats.vertices,
        stats.skinnedVertices, skinUs, packUs, stats.packetBytes, stats.peakPacketBytes, stats.dropped, stats.paletteQwords, stats.depthHacks, stats.ambientProbed, stats.ambientFallbacks, stats.gameEntities, stats.gameSkins, stats.translucent, stats.sprites, s_clock, anim.entities, anim.joints,
        Microseconds(anim.decodeCycles + anim.convertCycles + anim.chainCycles), Microseconds(anim.decodeCycles), Microseconds(anim.convertCycles),
        Microseconds(anim.chainCycles), cacheBytes, strcmp(SIMDProcessor->GetName(), "PS2 VU0 joints") == 0 ? 1 : 0,
        stats.skinning == ps2::renderer::world::ModelSkinning::Vu ? "vu" : "cpu", stats.skippedNames[0] != '\0' ? stats.skippedNames : "-", stats.decals,
        stats.decalBatches, stats.decalVertices, stats.decalsLeftOut, stats.overlays, stats.overlayBatches, stats.overlaysLeftOut, stats.overlayBuilds,
        Microseconds(stats.overlayCreateCycles), Microseconds(stats.overlayBuildCycles), stats.particleSystems, stats.particleBatches, stats.particleQuads,
        stats.particlesLeftOut, Microseconds(stats.particleCycles), stats.fading, stats.fadedOut, stats.entityQuads, stats.entityQuadBatches,
        stats.entityQuadsLeftOut, stats.blobs, stats.blobsLeftOut, stats.planarShadows, stats.lightShadows, stats.lightGlows);
}

PS2_COLD_FUNC void Dump(const SceneEntity & entity)
{
    for (int joint = 0; joint < entity.parms.numJoints; ++joint)
    {
        const float * const m = entity.joints[joint].ToFloatPtr();
        Log(LogLevel::Info, "[D3BFG] MODELJOINT %s %d %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n", entity.name.c_str(), joint,
            static_cast<double>(m[0]), static_cast<double>(m[1]), static_cast<double>(m[2]), static_cast<double>(m[3]), static_cast<double>(m[4]),
            static_cast<double>(m[5]), static_cast<double>(m[6]), static_cast<double>(m[7]), static_cast<double>(m[8]), static_cast<double>(m[9]),
            static_cast<double>(m[10]), static_cast<double>(m[11]));
    }
}

// Logs each spawned game entity drawn by an md5 model (or only 'only'): where it stands (its model's
// bounds in the world), whether it is hidden, the animations its channels play and a hash of its joints
// this frame, so two lines frames apart tell an animating entity from a still one.
PS2_COLD_FUNC void GameEntities(const char * only)
{
    int listed = 0;

    for (idEntity * entity = gameLocal.spawnedEntities.Next(); entity != nullptr; entity = entity->spawnNode.Next())
    {
        const renderEntity_t * const parms = entity->GetRenderEntity();
        const idRenderModel * const model = parms != nullptr ? parms->hModel : nullptr;

        if (model == nullptr || model->IsDynamicModel() != DM_CACHED || model->NumJoints() == 0)
        {
            continue;
        }

        if (only != nullptr && idStr::Icmp(entity->GetName(), only) != 0)
        {
            continue;
        }

        // FNV-1a over the joints' bytes: the pose this frame.
        u32 pose = 2166136261U;
        const u8 * const bytes = static_cast<const u8 *>(static_cast<const void *>(parms->joints));
        const int byteCount = parms->joints != nullptr ? parms->numJoints * static_cast<int>(sizeof(idJointMat)) : 0;

        for (int index = 0; index < byteCount; ++index)
        {
            pose = (pose ^ bytes[index]) * 16777619U;
        }

        idAnimator * const animator = entity->GetAnimator();
        idStr anims;

        for (int channel = ANIMCHANNEL_ALL; channel <= ANIMCHANNEL_EYELIDS && animator != nullptr; ++channel)
        {
            const idAnimBlend * const blend = animator->CurrentAnim(channel);
            const char * const name = blend != nullptr ? blend->AnimName() : "";
            anims += va(channel == ANIMCHANNEL_ALL ? "%s" : ",%s", name[0] != '\0' ? name : "-");
        }

        // The hands' joints in the world, as this frame's pose draws them (the walk's close-ups aim there).
        idStr hands;

        for (const char * const joint : { "Rhand", "Lhand" })
        {
            const jointHandle_t handle = animator != nullptr ? animator->GetJointHandle(joint) : INVALID_JOINT;

            if (handle == INVALID_JOINT || parms->joints == nullptr || handle >= parms->numJoints)
            {
                continue;
            }

            const idVec3 at = parms->origin + parms->joints[handle].ToVec3() * parms->axis;
            hands += va("%s%.1f,%.1f,%.1f", hands.IsEmpty() ? "" : ";", static_cast<double>(at.x), static_cast<double>(at.y),
                        static_cast<double>(at.z));
        }

        idBounds bounds;
        bounds.FromTransformedBounds(parms->bounds, parms->origin, parms->axis);
        Log(LogLevel::Info,
            "[D3BFG] MODELPLACE entity=%s class=%s model=%s hidden=%d bounds=%.1f,%.1f,%.1f,%.1f,%.1f,%.1f yaw=%.1f anims=%s pose=%08x "
            "hands=%s time=%d\n",
            entity->GetName(), entity->GetClassname(), model->Name(), entity->IsHidden() ? 1 : 0, static_cast<double>(bounds[0].x),
            static_cast<double>(bounds[0].y), static_cast<double>(bounds[0].z), static_cast<double>(bounds[1].x), static_cast<double>(bounds[1].y),
            static_cast<double>(bounds[1].z), static_cast<double>(parms->axis.ToAngles().yaw), anims.IsEmpty() ? "-" : anims.c_str(), pose,
            hands.IsEmpty() ? "-" : hands.c_str(), gameLocal.time);
        ++listed;
    }

    Log(LogLevel::Info, "[D3BFG] MODELPLACES listed=%d time=%d\n", listed, gameLocal.time);
}

// ps2_models add NAME MESH X Y Z YAW | attach NAME MESH PARENT JOINT | pose NAME ANIM TIME_MS |
// bind NAME | play NAME ANIM | clock run|stop|MS | weapon NAME 0|1 | viewids NAME ALLOW SUPPRESS | skin cpu|vu | clear | status |
// dump NAME | game [NAME] (the game's md5 entities, GameEntities). Every model takes the world ps2_world loaded; clear before unloading it.
PS2_COLD_FUNC void Models(const idCmdArgs & args)
{
    const char * const verb = args.Argc() >= 2 ? args.Argv(1) : "";

    if (strcmp(verb, "add") == 0 && args.Argc() == 8)
    {
        const idVec3 origin(static_cast<float>(atof(args.Argv(4))), static_cast<float>(atof(args.Argv(5))), static_cast<float>(atof(args.Argv(6))));
        Add(args.Argv(2), args.Argv(3), -1, nullptr, origin, static_cast<float>(atof(args.Argv(7))));
        return;
    }

    if (strcmp(verb, "attach") == 0 && args.Argc() == 6)
    {
        const int parent = Find(args.Argv(4));

        if (parent < 0)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS attach refused: no %s\n", args.Argv(4));
            return;
        }

        Add(args.Argv(2), args.Argv(3), parent, args.Argv(5), vec3_origin, 0.0f);
        return;
    }

    if ((strcmp(verb, "pose") == 0 && args.Argc() == 5) || (strcmp(verb, "bind") == 0 && args.Argc() == 3))
    {
        const int index = Find(args.Argv(2));

        if (index < 0)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS %s refused: no %s\n", verb, args.Argv(2));
            return;
        }

        SceneEntity & entity = s_entities[index];
        entity.playing = nullptr;

        if (verb[0] == 'b')
        {
            DefaultPose(*entity.model, entity.joints);
        }
        else
        {
            const idMD5Anim * const anim = animationLib.GetAnim(args.Argv(3));

            if (anim == nullptr || anim->NumJoints() != entity.parms.numJoints)
            {
                Log(LogLevel::Error, "[D3BFG] MODELS pose refused: %s is no animation of %s's joints\n", args.Argv(3), entity.name.c_str());
                return;
            }

            gameEdit->ANIM_CreateAnimFrame(entity.model, anim, entity.parms.numJoints, entity.joints, atoi(args.Argv(4)), vec3_origin, false);
        }

        Update(entity);
        Log(LogLevel::Info, "[D3BFG] MODELS %s %s\n", verb[0] == 'b' ? "bound" : "posed", entity.name.c_str());
        return;
    }

    if (strcmp(verb, "play") == 0 && args.Argc() == 4)
    {
        const int index = Find(args.Argv(2));
        const idMD5Anim * const anim = index >= 0 ? animationLib.GetAnim(args.Argv(3)) : nullptr;

        if (anim == nullptr || anim->NumJoints() != s_entities[index].parms.numJoints || anim->NumJoints() > kMaxModelJoints)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS play refused: %s is no animation of %s's joints\n", args.Argv(3), args.Argv(2));
            return;
        }

        s_entities[index].playing = anim;
        Log(LogLevel::Info, "[D3BFG] MODELS playing %s %s length=%d cooked=%d\n", args.Argv(2), args.Argv(3), anim->Length(), anim->IsCooked() ? 1 : 0);
        return;
    }

    if (strcmp(verb, "clock") == 0 && args.Argc() == 3)
    {
        const char * const how = args.Argv(2);

        if (strcmp(how, "run") == 0 || strcmp(how, "stop") == 0)
        {
            s_clockRunning = how[0] == 'r';
        }
        else
        {
            s_clock = atoi(how);
        }

        Log(LogLevel::Info, "[D3BFG] MODELS clock time=%d running=%d\n", s_clock, s_clockRunning ? 1 : 0);
        return;
    }

    if ((strcmp(verb, "weapon") == 0 && args.Argc() == 4) || (strcmp(verb, "viewids") == 0 && args.Argc() == 5))
    {
        const int index = Find(args.Argv(2));

        if (index < 0)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS %s refused: no %s\n", verb, args.Argv(2));
            return;
        }

        SceneEntity & entity = s_entities[index];

        if (verb[0] == 'w')
        {
            entity.parms.weaponDepthHack = atoi(args.Argv(3)) != 0;
        }
        else
        {
            entity.parms.allowSurfaceInViewID = atoi(args.Argv(3));
            entity.parms.suppressSurfaceInViewID = atoi(args.Argv(4));
        }

        Update(entity);
        Log(LogLevel::Info, "[D3BFG] MODELS %s weapon_depth_hack=%d allow_view=%d suppress_view=%d\n", entity.name.c_str(),
            entity.parms.weaponDepthHack ? 1 : 0, entity.parms.allowSurfaceInViewID, entity.parms.suppressSurfaceInViewID);
        return;
    }

    if (strcmp(verb, "skin") == 0 && args.Argc() == 3 && (strcmp(args.Argv(2), "cpu") == 0 || strcmp(args.Argv(2), "vu") == 0))
    {
        const auto skinning = args.Argv(2)[0] == 'v' ? ps2::renderer::world::ModelSkinning::Vu : ps2::renderer::world::ModelSkinning::Cpu;
        ps2::renderer::world::SetModelSkinning(skinning);

        if (s_count != 0)
        {
            ApplySkinning(skinning);
        }

        Log(LogLevel::Info, "[D3BFG] MODELS skinning %s\n", args.Argv(2));
        return;
    }

    // The light shadows (CHARACTER_SHADOWS.md, SH2b) for a capture's A/B; ps2_shadows 2 still chooses them.
    if (strcmp(verb, "lightshadows") == 0 && args.Argc() == 3 && (strcmp(args.Argv(2), "on") == 0 || strcmp(args.Argv(2), "off") == 0))
    {
        ps2::renderer::world::SetLightShadows(strcmp(args.Argv(2), "on") == 0);
        Log(LogLevel::Info, "[D3BFG] MODELS lightshadows %s\n", args.Argv(2));
        return;
    }

    // A mirror's view's glows on the lights pointed at it (OFFSCREEN_RENDERING.md), for a capture's A/B.
    if (strcmp(verb, "lightglows") == 0 && args.Argc() == 3 && (strcmp(args.Argv(2), "on") == 0 || strcmp(args.Argv(2), "off") == 0))
    {
        ps2::renderer::world::SetLightGlows(strcmp(args.Argv(2), "on") == 0);
        Log(LogLevel::Info, "[D3BFG] MODELS lightglows %s\n", args.Argv(2));
        return;
    }

    if (strcmp(verb, "clear") == 0 && args.Argc() == 2)
    {
        Clear();
        Log(LogLevel::Info, "[D3BFG] MODELS cleared\n");
        return;
    }

    if (strcmp(verb, "status") == 0 && args.Argc() == 2)
    {
        Status();
        return;
    }

    if (strcmp(verb, "game") == 0 && (args.Argc() == 2 || args.Argc() == 3))
    {
        GameEntities(args.Argc() == 3 ? args.Argv(2) : nullptr);
        return;
    }

    // A map without weapons (mars_city1's worldspawn no_Weapons) lets the player hold them: the key
    // cleared for this map, then the player's enableWeapon, and with NAME (a weapon def the player
    // carries) its selectWeapon: id ignores the weapon impulses on any map named mars_city1.
    if (strcmp(verb, "weapons") == 0 && (args.Argc() == 2 || args.Argc() == 3))
    {
        idPlayer * const player = gameLocal.GetLocalPlayer();

        if (player == nullptr || gameLocal.world == nullptr)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS weapons refused: no map with a player\n");
            return;
        }

        // The events update the HUD's weapon states: its movie runs in the HUD's scope, which a console
        // command outside the game frame opens itself.
        const ps2::ui::HudScope hudScope;
        gameLocal.world->spawnArgs.SetBool("no_Weapons", false);
        player->ProcessEvent(&EV_Player_EnableWeapon);

        if (args.Argc() == 3)
        {
            player->ProcessEvent(&EV_Player_SelectWeapon, args.Argv(2));
        }

        Log(LogLevel::Info, "[D3BFG] MODELS weapons enabled%s%s\n", args.Argc() == 3 ? ", selected " : "", args.Argc() == 3 ? args.Argv(2) : "");
        return;
    }

    // The flashlight's button (impulse 16, which mars_city1 does not block): on after 'weapons', with
    // enough battery (flashlight_batteryDrainTimeMS -1 keeps it on).
    if (strcmp(verb, "flashlight") == 0 && args.Argc() == 2)
    {
        idPlayer * const player = gameLocal.GetLocalPlayer();

        if (player == nullptr)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS flashlight refused: no map with a player\n");
            return;
        }

        const ps2::ui::HudScope hudScope;
        player->PerformImpulse(IMPULSE_16);
        Log(LogLevel::Info, "[D3BFG] MODELS flashlight toggled\n");
        return;
    }

    // The GUI the player looks at (idPlayer::UpdateFocus): its entity, file and cursor in GUI units, and
    // with KEY one of its state values (the arcade's "score").
    if (strcmp(verb, "focus") == 0 && (args.Argc() == 2 || args.Argc() == 3))
    {
        const idPlayer * const player = gameLocal.GetLocalPlayer();

        if (player == nullptr)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS focus refused: no map with a player\n");
            return;
        }

        const idEntity * const entity = player->FocusGuiEntity();
        idUserInterface * const gui = player->FocusGui();
        const idVec3 eye = player->GetEyePosition();
        const idAngles angles = player->viewAngles;

        if (entity == nullptr || gui == nullptr)
        {
            Log(LogLevel::Info, "[D3BFG] MODELS focus none eye=%d,%d,%d angles=%d,%d\n", static_cast<int>(eye.x), static_cast<int>(eye.y),
                static_cast<int>(eye.z), static_cast<int>(angles.pitch), static_cast<int>(angles.yaw));
            return;
        }

        const char * const key = args.Argc() == 3 ? args.Argv(2) : nullptr;
        Log(LogLevel::Info, "[D3BFG] MODELS focus entity=%s gui=%s cursor=%d,%d%s%s%s%s eye=%d,%d,%d angles=%d,%d\n",
            entity->GetName(), gui->Name(), static_cast<int>(gui->CursorX()), static_cast<int>(gui->CursorY()), key != nullptr ? " " : "", key != nullptr ? key : "",
            key != nullptr ? "=" : "", key != nullptr ? gui->State().GetString(key) : "", static_cast<int>(eye.x), static_cast<int>(eye.y),
            static_cast<int>(eye.z), static_cast<int>(angles.pitch), static_cast<int>(angles.yaw));
        return;
    }

    // As a weapon's firing does: the game entity's SHADERPARM_TIMEOFFSET at the game time, which a
    // muzzle flash's stages compare with the material time.
    if (strcmp(verb, "fire") == 0 && args.Argc() == 3)
    {
        idEntity * const entity = gameLocal.FindEntity(args.Argv(2));

        if (entity == nullptr)
        {
            Log(LogLevel::Error, "[D3BFG] MODELS fire refused: no game entity %s\n", args.Argv(2));
            return;
        }

        entity->SetShaderParm(SHADERPARM_TIMEOFFSET, -MS2SEC(static_cast<float>(gameLocal.time)));
        Log(LogLevel::Info, "[D3BFG] MODELS fired %s time=%d\n", args.Argv(2), gameLocal.time);
        return;
    }

    // As a hit does (idAnimatedEntity::AddDamageEffect): a wound of MATERIAL (hurt02, the flesh wound, by
    // default) SIZE units wide (id's 20) at the centre of the entity's posed model (its render bounds, which
    // follow the animation where a cinematic carries the mesh away from the physics origin), projected along
    // the player's view of it, with no damage. idActor passes it on to its bleeding attachments.
    if (strcmp(verb, "wound") == 0 && args.Argc() >= 3 && args.Argc() <= 5)
    {
        idEntity * const entity = gameLocal.FindEntity(args.Argv(2));
        const idPlayer * const player = gameLocal.GetLocalPlayer();
        const float size = args.Argc() == 5 ? static_cast<float>(atof(args.Argv(4))) : 20.0f;

        if (entity == nullptr || player == nullptr || !(size > 0.0f))
        {
            Log(LogLevel::Error, "[D3BFG] MODELS wound refused: no game entity %s, no player or a size not above 0\n", args.Argv(2));
            return;
        }

        const renderEntity_t & parms = *entity->GetRenderEntity();
        const idVec3 centre = parms.origin + parms.bounds.GetCenter() * parms.axis;
        idVec3 direction = centre - player->GetEyePosition();
        direction.Normalize();
        entity->ProjectOverlay(centre, direction, size, args.Argc() >= 4 ? args.Argv(3) : "textures/decals/hurt02");
        Log(LogLevel::Info, "[D3BFG] MODELS wound %s at=%d,%d,%d size=%d time=%d\n", args.Argv(2), static_cast<int>(centre.x), static_cast<int>(centre.y),
            static_cast<int>(centre.z), static_cast<int>(size), gameLocal.time);
        return;
    }

    if (strcmp(verb, "dump") == 0 && args.Argc() == 3 && Find(args.Argv(2)) >= 0)
    {
        Dump(s_entities[Find(args.Argv(2))]);
        return;
    }

    Log(LogLevel::Error, "[D3BFG] MODELS refused: ps2_models needs add NAME MESH X Y Z YAW, attach NAME MESH PARENT JOINT, pose NAME ANIM TIME, bind NAME, play NAME ANIM, "
                    "clock run|stop|MS, weapon NAME 0|1, viewids NAME ALLOW SUPPRESS, skin cpu|vu, clear, status, dump NAME, game [NAME], fire NAME, weapons [WEAPON], flashlight, focus [KEY] or wound NAME [MATERIAL [SIZE]]\n");
}

} // namespace

namespace ps2::game
{

void UpdateModelScene()
{
    if (s_clockRunning)
    {
        s_clock += kFrameMs;
    }

    AnimCost cost = {};

    for (int index = 0; index < s_count; ++index)
    {
        SceneEntity & entity = s_entities[index];

        if (entity.playing == nullptr)
        {
            continue;
        }

        // ANIM_CreateAnimFrame's steps, each timed: the frame for the time (looped, as a cycling animation
        // plays), the quaternions as matrices, then the parent chain, through id's SIMD processor as
        // idAnimator::CreateFrame chains them (VU0 macro mode under PS2_D3BFG_VU0_JOINTS). The origin joint keeps no
        // translation, as an actor's animator removes it (idAnimator::RemoveOriginOffset): the entity stands
        // where it was placed.
        const idMD5Anim & anim = *entity.playing;
        const int count = entity.parms.numJoints;
        const int length = anim.Length();
        int * const all = s_allJoints;
        idJointQuat * const frame = s_frame;

        const idMD5Joint * const md5 = entity.model->GetJoints();
        s_parents[0] = -1;

        for (int joint = 0; joint < count; ++joint)
        {
            all[joint] = joint;

            if (joint > 0)
            {
                s_parents[joint] = static_cast<int>(md5[joint].parent - md5);
            }
        }

        const u32 start = ps2::renderer::gs::ReadCycles();
        frameBlend_t blend;
        anim.ConvertTimeToFrame(length > 0 ? s_clock % length : 0, 1, blend);
        anim.GetInterpolatedFrame(blend, frame, all, count);
        const u32 decoded = ps2::renderer::gs::ReadCycles();
        SIMDProcessor->ConvertJointQuatsToJointMats(entity.joints, frame, count);
        entity.joints[0].SetTranslation(vec3_origin);
        const u32 converted = ps2::renderer::gs::ReadCycles();
        SIMDProcessor->TransformJoints(entity.joints, s_parents, 1, count - 1);

        const u32 chained = ps2::renderer::gs::ReadCycles();
        cost.decodeCycles += decoded - start;
        cost.convertCycles += converted - decoded;
        cost.chainCycles += chained - converted;
        cost.joints += static_cast<u32>(count);
        ++cost.entities;
        Update(entity);
    }

    s_animCost = cost;
}

PS2_COLD_FUNC void InitModelScene()
{
    cmdSystem->AddCommand("ps2_models", Models, CMD_FL_SYSTEM, CMD_DESC("place, pose and report md5 models in the loaded render world"));
}

} // namespace ps2::game

#endif // PS2_D3BFG_DEBUG

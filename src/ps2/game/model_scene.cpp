// ================================================================================================
// File: model_scene.cpp
// Brief: ps2_models (debug builds): md5 models placed in Common's render world as render entities with
// no game entity behind them, posed by id's code (the model's default pose, or
// idGameEdit::ANIM_CreateAnimFrame at a time, as idAnimator builds a frame), and drawn by the world
// pass through id's CPU skinning (world_models.cpp). An attached model (a head) stands at a joint of
// another and turns with it from the bind pose, as idActor::SetupHead binds a head. 'skin vu' draws the
// models' cooked D3SK batches (the mesh's .d3sk beside it) through VU1 skinning instead. R4's reference
// scene (docs/plans/ENTITY_RENDERING.md, E1 and E3; model_reference.py models the same).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/model_scene.h"

#if PS2_D3BFG_DEBUG

#include "ps2/renderer/skin_format.h"
#include "ps2/renderer/world.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"

#include <kernel.h>

#include <idlib/precompiled.h>

// Kept after precompiled.h, which declares the game's types.
#include <d3xp/Game_local.h>

#include <cstring>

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
};

static SceneEntity s_entities[kMaxEntities];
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

static LoadedSkin s_skins[kMaxEntities];
static int s_skinCount = 0;

// The bytes of a joint array of 'count' joints, rounded as id rounds them (SIMD_ROUND_JOINTS).
int JointBytes(int count)
{
    return SIMD_ROUND_JOINTS(count) * static_cast<int>(sizeof(idJointMat));
}

// Each batch's vertex colours: the joint each vertex weights most (its first palette offset), as the
// CPU path colours it (ModelJointColor), alpha 0x80; zero after the last vertex.
PS2_COLD_FUNC void WriteJointColors(const ps2::renderer::skin::Sections & sections, u32 * colors)
{
    namespace world = ps2::renderer::world;
    memset(colors, 0, sections.batchCount * world::kMaxBatchColorWords * sizeof(u32));

    for (u32 index = 0; index < sections.batchCount; ++index)
    {
        const ps2::renderer::skin::BatchRecord & batch = sections.batches[index];
        const u8 * const joints = sections.packets + batch.packetOffset + 4U * ps2::renderer::skin::PacketJointWords(batch);

        for (u32 vertex = 0; vertex < batch.vertexCount; ++vertex)
        {
            const u32 slot = joints[4U * vertex] / ps2::renderer::skin::kPaletteJointQwords;
            u8 rgb[3] = {};
            world::ModelJointColor(sections.palette[batch.firstPalette + slot], rgb);
            colors[index * world::kMaxBatchColorWords + vertex] = rgb[0] | (static_cast<u32>(rgb[1]) << 8) | (static_cast<u32>(rgb[2]) << 16) | (0x80U << 24);
        }
    }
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

    WriteJointColors(loaded.skin.sections, loaded.colors);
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
    ApplySkinning(ps2::renderer::world::ModelSkinning::Vu);
}

PS2_COLD_FUNC void Status()
{
    const ps2::renderer::world::ModelStats & stats = ps2::renderer::world::LastModelStats();
    // The EE's cost in microseconds: COP0 Count runs at 294.912 MHz.
    const u32 skinUs = static_cast<u32>(static_cast<u64>(stats.skinCycles) * 1000U / 294912U);
    const u32 packUs = static_cast<u32>(static_cast<u64>(stats.packCycles) * 1000U / 294912U);
    Log(LogLevel::Info,
        "[D3BFG] MODELS scene=%d entities=%u surfaces=%u skipped=%u batches=%u textured=%u triangles=%u vertices=%u skinned=%u skin_us=%u "
        "pack_us=%u packet_bytes=%u peak_bytes=%u dropped=%u palette_qwords=%u path=%s skipped_materials=%s\n",
        s_count, stats.entities, stats.surfaces, stats.skipped, stats.batches, stats.textured, stats.triangles, stats.vertices,
        stats.skinnedVertices, skinUs, packUs, stats.packetBytes, stats.peakPacketBytes, stats.dropped, stats.paletteQwords,
        stats.skinning == ps2::renderer::world::ModelSkinning::Vu ? "vu" : "cpu", stats.skippedNames[0] != '\0' ? stats.skippedNames : "-");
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

// ps2_models add NAME MESH X Y Z YAW | attach NAME MESH PARENT JOINT | pose NAME ANIM TIME_MS |
// bind NAME | skin cpu|vu | clear | status | dump NAME. Every model takes the world ps2_world loaded; clear before
// unloading it.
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

    if (strcmp(verb, "dump") == 0 && args.Argc() == 3 && Find(args.Argv(2)) >= 0)
    {
        Dump(s_entities[Find(args.Argv(2))]);
        return;
    }

    ps2::FatalError("ps2_models needs add NAME MESH X Y Z YAW, attach NAME MESH PARENT JOINT, pose NAME ANIM TIME, bind NAME, skin cpu|vu, "
                    "clear, status or dump NAME");
}

} // namespace

namespace ps2::game
{

PS2_COLD_FUNC void InitModelScene()
{
    cmdSystem->AddCommand("ps2_models", Models, CMD_FL_SYSTEM, CMD_DESC("place, pose and report md5 models in the loaded render world"));
}

} // namespace ps2::game

#endif // PS2_D3BFG_DEBUG

// ================================================================================================
// File: model_scene.cpp
// Brief: ps2_models (debug builds): md5 models placed in Common's render world as render entities with
// no game entity behind them, posed by id's code (the model's default pose, or
// idGameEdit::ANIM_CreateAnimFrame at a time, as idAnimator builds a frame), and drawn by the world
// pass through id's CPU skinning (world_models.cpp). An attached model (a head) stands at a joint of
// another and turns with it from the bind pose, as idActor::SetupHead binds a head. R4's reference
// scene (docs/plans/ENTITY_RENDERING.md, E1; model_reference.py models the same).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/model_scene.h"

#if PS2_D3BFG_DEBUG

#include "ps2/renderer/world.h"
#include "ps2/system/log.h"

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

// The scene skins on the CPU (id's TransformVertsAndTangents) while it holds a model.
static bool s_cpuSkinning = false;

// The bytes of a joint array of 'count' joints, rounded as id rounds them (SIMD_ROUND_JOINTS).
int JointBytes(int count)
{
    return SIMD_ROUND_JOINTS(count) * static_cast<int>(sizeof(idJointMat));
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

    // The scene draws through id's CPU skinning.
    if (!s_cpuSkinning)
    {
        cvarSystem->SetCVarBool("r_useGPUSkinning", false);
        s_cpuSkinning = true;
    }

    entity.handle = common->RW()->AddEntityDef(&entity.parms);
    ps2::renderer::world::SetSceneModel(entity.handle, true);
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
    ps2::renderer::world::FreeModels();

    if (s_cpuSkinning)
    {
        cvarSystem->SetCVarBool("r_useGPUSkinning", true);
        s_cpuSkinning = false;
    }
}

PS2_COLD_FUNC void Status()
{
    const ps2::renderer::world::ModelStats & stats = ps2::renderer::world::LastModelStats();
    // The EE's cost in microseconds: COP0 Count runs at 294.912 MHz.
    const u32 skinUs = static_cast<u32>(static_cast<u64>(stats.skinCycles) * 1000U / 294912U);
    const u32 packUs = static_cast<u32>(static_cast<u64>(stats.packCycles) * 1000U / 294912U);
    Log(LogLevel::Info,
        "[D3BFG] MODELS scene=%d entities=%u surfaces=%u skipped=%u batches=%u textured=%u triangles=%u vertices=%u skinned=%u skin_us=%u "
        "pack_us=%u packet_bytes=%u peak_bytes=%u dropped=%u skipped_materials=%s\n",
        s_count, stats.entities, stats.surfaces, stats.skipped, stats.batches, stats.textured, stats.triangles, stats.vertices,
        stats.skinnedVertices, skinUs, packUs, stats.packetBytes, stats.peakPacketBytes, stats.dropped, stats.skippedNames[0] != '\0' ? stats.skippedNames : "-");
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
// bind NAME | clear | status | dump NAME. Every model takes the world ps2_world loaded; clear before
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

    ps2::FatalError("ps2_models needs add NAME MESH X Y Z YAW, attach NAME MESH PARENT JOINT, pose NAME ANIM TIME, bind NAME, clear, status "
                    "or dump NAME");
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

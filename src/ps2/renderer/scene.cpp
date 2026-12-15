// ================================================================================================
// File: scene.cpp
// Brief: Take id's views after the portal flow and draw the world areas they reach. Each area's
// model entity lands on the view entity list only when a portal chain to it is visible, so
// drawing those areas is id's portal culling; batch culling and entities come later. Visible
// entities build their pending decals here, as id's model pass did; drawing them comes later.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/scene.h"
#include "ps2/math/math.h"
#include "ps2/math/vec_mat.h"
#include "ps2/qwords.h"
#include "ps2/renderer/gs.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/world.h"
#include "ps2/system/log.h"
#include "ps2/ui/draw.h"

#include <idlib/precompiled.h>
#include <renderer/tr_local.h>

// Native world declarations depend on frontend types from tr_local.h.
#include <renderer/RenderWorld_local.h>

namespace ps2::renderer::scene
{
namespace
{

static bool s_initialized = false;
static Stats s_stats = {};

#if PS2_D3BFG_DEBUG
static const char * s_eyeProjector = nullptr;
static u32 s_eyeProjectorCount = 1;
static bool s_dynamicLights = true;
#endif

#if PS2_D3BFG_DEBUG
// The debug light's projector rows (vu_memory.vush's Projector): a world position times them gives
// S = x + z / 2 and T = z / 2 - y over Q = z, with x, y and z the position's right, up and forward
// distances from the eye (the image's UV spans the frustum, 640 to each side at 1,280 ahead), and F,
// the distance over 1,280 in id's 64-texel falloff image's texels, less half a texel.
static vu::Projector EyeProjector(const renderView_t & camera)
{
    static constexpr float kTarget = 1280.0f;
    static constexpr float kFalloffTexels = 64.0f;
    const idVec3 & eye = camera.vieworg;
    const idVec3 forward = camera.viewaxis[0];
    const idVec3 s = -camera.viewaxis[1] + forward * 0.5f;
    const idVec3 t = forward * 0.5f - camera.viewaxis[2];
    const idVec3 f = forward * (kFalloffTexels / kTarget);
    const idVec3 rows[4] = {s, t, forward, f};
    math::Mat4 m = {};

    for (u32 column = 0; column < 4; ++column)
    {
        for (u32 axis = 0; axis < 3; ++axis)
        {
            m.m[axis][column] = rows[column][static_cast<int>(axis)];
        }

        m.m[3][column] = -(rows[column] * eye);
    }

    m.m[3][3] -= 0.5f;
    alignas(16) vu::Projector projector = {};
    CopyQwords<4>(&projector.rows, &m);
    projector.falloffEnd = kFalloffTexels - 1.0f;
    return projector;
}
#endif // PS2_D3BFG_DEBUG

// The projector rows (vu_memory.vush's Projector) of a light: id's lightProject planes in world space,
// S, T and Q in the first three (the image's UV S / Q and T / Q) and the falloff coordinate in the
// fourth. A projected light's falloff runs from 0 at its start to 1 at its end, which the rows give in
// the 64 texels of id's falloff image, less half a texel: the world programs' tent of one texel at
// each end is all but flat. A point light's runs across its box along z; scaled to 0..2 the tent
// peaks at the light's height and fades to its top and bottom, as id's default falloff image does.
// A light stage's texture matrix (a rotating impact flash) goes into S and T as id's backend bakes it
// into the light's texgen (RB_BakeTextureMatrixIntoTexgen): its third column multiplies Q.
static vu::Projector LightProjector(const idRenderLightLocal & light, const float (*textureMatrix)[3])
{
    const bool point = light.parms.pointLight;
    const float falloffScale = point ? 2.0f : 64.0f;
    math::Mat4 m = {};

    for (u32 column = 0; column < 4; ++column)
    {
        const idPlane & plane = light.lightProject[column];
        const float scale = column == 3 ? falloffScale : 1.0f;

        for (u32 axis = 0; axis < 4; ++axis)
        {
            m.m[axis][column] = plane[static_cast<int>(axis)] * scale;
        }
    }

    if (textureMatrix != nullptr)
    {
        for (u32 axis = 0; axis < 4; ++axis)
        {
            const float s = m.m[axis][0];
            const float t = m.m[axis][1];
            const float q = m.m[axis][2];
            m.m[axis][0]  = textureMatrix[0][0] * s + textureMatrix[0][1] * t + textureMatrix[0][2] * q;
            m.m[axis][1]  = textureMatrix[1][0] * s + textureMatrix[1][1] * t + textureMatrix[1][2] * q;
        }
    }

    if (!point)
    {
        m.m[3][3] -= 0.5f;
    }

    alignas(16) vu::Projector projector = {};
    CopyQwords<4>(&projector.rows, &m);
    projector.falloffEnd = point ? 2.0f : falloffScale - 1.0f;
    return projector;
}

// A light's look this view, from its shader's registers as id's front end evaluates them
// (R_AddSingleLight): its colour, every stage whose condition holds summed per channel (each under 0.001
// dropped), and the texture matrix of the first such stage that has one.
struct LightLook
{
    idVec3 color;
    float matrix[2][3];
    bool hasMatrix;
};

static LightLook EvaluateLight(const idRenderLightLocal & light, const viewDef_t & view)
{
    const idMaterial * const shader = light.lightShader;
    LightLook look = {};
    idVec3 & color = look.color;
    color.Zero();

    if (shader == nullptr || shader->GetNumRegisters() <= 0)
    {
        return look;
    }

    float * const registers = static_cast<float *>(R_FrameAlloc(shader->GetNumRegisters() * static_cast<int>(sizeof(float)), FRAME_ALLOC_SHADER_REGISTER));
    shader->EvaluateRegisters(registers, light.parms.shaderParms, view.renderView.shaderParms, static_cast<float>(view.renderView.time[0]) * 0.001f,
                              light.parms.referenceSound);

    for (int stage = 0; stage < shader->GetNumStages(); ++stage)
    {
        const shaderStage_t * const lightStage = shader->GetStage(stage);

        if (registers[lightStage->conditionRegister] == 0.0f)
        {
            continue;
        }

        for (int channel = 0; channel < 3; ++channel)
        {
            const float value = registers[lightStage->color.registers[channel]];
            color[channel] += value >= 0.001f ? value : 0.0f;
        }

        if (lightStage->texture.hasMatrix && !look.hasMatrix)
        {
            for (int row = 0; row < 2; ++row)
            {
                for (int column = 0; column < 3; ++column)
                {
                    look.matrix[row][column] = registers[lightStage->texture.matrix[row][column]];
                }

                // id keeps scrolls from growing the offset without bound (RB_GetShaderTextureMatrix).
                float & offset = look.matrix[row][2];

                if (offset < -40.0f || offset > 40.0f)
                {
                    offset -= static_cast<float>(static_cast<int>(offset));
                }
            }

            look.hasMatrix = true;
        }
    }

    return look;
}

// Gives the world pass the lights it projects this view (RENDERING_ARCHITECTURE.md 8.4): of the lights
// the portal flow reached (viewCount), those the cook did not bake (world::IsBakedLightDef: the
// player's flashlight, muzzle flashes, lights bound to movers), whose shader is one of the level's
// projector materials, that this view may see (allowLightInViewID, suppressLightInViewID), and that
// shine (a colour above zero), the world::kMaxProjectors that give the eye the most: the brightest
// channel over one plus the eye's distance squared in units of the light's reach.
static void ApplyProjectors(const idRenderWorldLocal & world, const world::Level & level, const viewDef_t & view)
{
    static constexpr u8 kWhite[4] = {0x80, 0x80, 0x80, 0x80};
    const renderView_t & camera = view.renderView;

#if PS2_D3BFG_DEBUG
    if (s_eyeProjector != nullptr)
    {
        const vu::Projector projector = EyeProjector(camera);

        for (u32 slot = 0; slot < s_eyeProjectorCount; ++slot)
        {
            world::SetProjector(slot, &projector, kWhite, s_eyeProjector);
        }

        if (s_eyeProjectorCount < world::kMaxProjectors)
        {
            world::SetProjector(s_eyeProjectorCount, nullptr, kWhite, nullptr);
        }

        return;
    }

    if (!s_dynamicLights)
    {
        world::SetProjector(0, nullptr, kWhite, nullptr);
        return;
    }
#endif

    struct Chosen
    {
        const idRenderLightLocal * light;
        LightLook look;
        float score;
    };

    Chosen chosen[world::kMaxProjectors] = {};
    u32 count = 0;

    for (int index = 0; index < world.lightDefs.Num(); ++index)
    {
        const idRenderLightLocal * const light = world.lightDefs[index];

        if (light == nullptr || light->viewCount != tr.viewCount || light->parms.parallel || light->lightShader == nullptr ||
            light->lightShader->IsFogLight() || light->lightShader->IsBlendLight() || light->lightShader->IsAmbientLight() ||
            (light->parms.allowLightInViewID != 0 && light->parms.allowLightInViewID != camera.viewID) ||
            (light->parms.suppressLightInViewID != 0 && light->parms.suppressLightInViewID == camera.viewID) ||
            world::IsBakedLightDef(level, index) || !world::IsProjectorMaterial(level, light->lightShader->GetName()))
        {
            continue;
        }

        const LightLook look = EvaluateLight(*light, view);
        const idVec3 & color = look.color;
        const float brightest = Max(color.x, Max(color.y, color.z));

        if (brightest <= 0.0f)
        {
            continue;
        }

        const idVec3 & radius = light->parms.lightRadius;
        const float reach = light->parms.pointLight ? Max(radius.x, Max(radius.y, radius.z)) : light->parms.target.Length();
        const float distanceSquared = (light->parms.origin - camera.vieworg).LengthSqr();
        const float score = brightest / (1.0f + distanceSquared / Max(reach * reach, 1.0f));

        // Kept best first.
        u32 at = count < world::kMaxProjectors ? count++ : world::kMaxProjectors;

        while (at > 0 && chosen[at - 1].score < score)
        {
            if (at < world::kMaxProjectors)
            {
                chosen[at] = chosen[at - 1];
            }

            --at;
        }

        if (at < world::kMaxProjectors)
        {
            chosen[at] = { light, look, score };
        }
    }

    for (u32 slot = 0; slot < count; ++slot)
    {
        u8 color[4] = {0x80, 0x80, 0x80, 0x80};

        for (int channel = 0; channel < 3; ++channel)
        {
            const float value = chosen[slot].look.color[channel] * 128.0f;
            color[channel] = static_cast<u8>(value <= 0.0f ? 0.0f : value >= 255.0f ? 255.0f : value + 0.5f);
        }

        const LightLook & look = chosen[slot].look;
        const vu::Projector projector = LightProjector(*chosen[slot].light, look.hasMatrix ? look.matrix : nullptr);
        world::SetProjector(slot, &projector, color, chosen[slot].light->lightShader->GetName());
    }

    if (count < world::kMaxProjectors)
    {
        world::SetProjector(count, nullptr, kWhite, nullptr);
    }
}

// id projects to a far plane at infinity, which the clip space cannot hold; world_lm.vusl skips a
// triangle with a corner past this one. Retail sky boxes reach past 8,192 units from inside a level
// (mars_city1's spans 14,000), and with depth going as 1 / distance the plane costs no precision.
static constexpr float kFarPlane = 65536.0f;

// The world pass's clip space (math::PerspectiveProjection) for id's camera: eye space as
// math::LookAt builds it (x right, y up, z behind the eye) from id's forward, left and up axes.
math::Mat4 ViewProjection(const viewDef_t & view)
{
    const renderView_t & camera = view.renderView;
    const idMat3 & axis = camera.viewaxis;

    const math::Vec3 right = { -axis[1].x, -axis[1].y, -axis[1].z };
    const math::Vec3 up    = {  axis[2].x,  axis[2].y,  axis[2].z };
    const math::Vec3 back  = { -axis[0].x, -axis[0].y, -axis[0].z };
    const math::Vec3 eye   = { camera.vieworg.x, camera.vieworg.y, camera.vieworg.z };

    const math::Mat4 viewMatrix = {{ { right.x, up.x, back.x, 0.0f },
                                     { right.y, up.y, back.y, 0.0f },
                                     { right.z, up.z, back.z, 0.0f },
                                     { -math::Dot(right, eye), -math::Dot(up, eye), -math::Dot(back, eye), 1.0f } }};

    // R_SetupProjectionMatrix's near plane and field of view; the aspect carries fov_x. r_znear
    // reaches down to 0.001, nearer than the clipper's buffers allow (vu::kClipMinNear): debug
    // builds stop on it, release draws from the nearest plane the clipper holds.
    const float idNear = camera.cramZNear ? r_znear.GetFloat() * 0.25f : r_znear.GetFloat();
#if PS2_D3BFG_ASSERTS
    if (idNear < vu::kClipMinNear) [[unlikely]]
    {
        FatalError("Assert Failed: the near plane at %g (r_znear %g%s) is nearer than the world clipper's %g (%s:%d)",
                   static_cast<double>(idNear), static_cast<double>(r_znear.GetFloat()), camera.cramZNear ? ", quartered by cramZNear" : "",
                   static_cast<double>(vu::kClipMinNear), __FILE__, __LINE__);
    }
#endif

    const float zNear  = idNear < vu::kClipMinNear ? vu::kClipMinNear : idNear;
    const float tanX   = idMath::Tan(camera.fov_x * idMath::PI / 360.0f);
    const float tanY   = idMath::Tan(camera.fov_y * idMath::PI / 360.0f);
    const float width  = static_cast<float>(gs::Width());
    const float height = static_cast<float>(gs::Height());

    return viewMatrix * math::PerspectiveProjection(math::DegToRad(camera.fov_y), tanX / tanY, width, height, zNear, kFarPlane);
}

// The area a cooked world's area model draws, or -1 for any other entity. An area model's
// entity has a single reference, into its own area, and is that area's local model.
int EntityArea(const idRenderWorldLocal & renderWorld, const viewEntity_t & entity)
{
    const idRenderEntityLocal * def = entity.entityDef;
    const idRenderModel * model = def->parms.hModel;

    if (model == nullptr || !model->IsStaticWorldModel() || def->entityRefs == nullptr)
    {
        return -1;
    }

    const int area = def->entityRefs->area->areaNum;
    const bool owned = area >= 0 && area < renderWorld.localModels.Num() && renderWorld.localModels[area] == model;
    return owned ? area : -1;
}

// The area a view entity draws: an area model in view (an empty scissor lists it for shadows alone)
// of a cooked world, or -1.
int DrawnArea(const idRenderWorldLocal & renderWorld, const world::Level * level, const viewEntity_t & entity)
{
    return level != nullptr && !entity.scissorRect.IsEmpty() ? EntityArea(renderWorld, entity) : -1;
}

// The drawn record a view entity in view draws: a game entity bound to one of a cooked world the game
// owns, or -1.
int DrawnRecord(const world::Level * level, const viewEntity_t & entity)
{
    return level != nullptr && level->entities != nullptr && !entity.scissorRect.IsEmpty() ? world::BoundRecord(*level, entity.entityDef->parms)
                                                                                           : -1;
}

// How far from its rest pose an entity still draws as cooked: the game builds the same pose from the
// map's keys, its rotations through the EE's polynomials.
static constexpr float kRestOriginEpsilon = 0.01f;
static constexpr float kRestAxisEpsilon = 1.0e-4f;

// Plans a rigid entity: at its record's rest pose with the areas' batches, otherwise with the
// transform that takes its rest pose to where 'parms' holds it (row vectors: a world point w at rest
// lands at w x restAxis^T x axis + origin - restOrigin x restAxis^T x axis).
void PlanRigidEntity(const world::Level & level, u32 record, const renderEntity_t & parms)
{
    const world::EntityRecord & rest = level.sections.entities[record];
    const idVec3 restOrigin(rest.origin[0], rest.origin[1], rest.origin[2]);
    const idMat3 restAxis(idVec3(rest.axis[0][0], rest.axis[0][1], rest.axis[0][2]), idVec3(rest.axis[1][0], rest.axis[1][1], rest.axis[1][2]),
                          idVec3(rest.axis[2][0], rest.axis[2][1], rest.axis[2][2]));

    if (parms.origin.Compare(restOrigin, kRestOriginEpsilon) && parms.axis.Compare(restAxis, kRestAxisEpsilon))
    {
        world::PlanEntity(level, record, nullptr);
        return;
    }

    const idMat3 delta = restAxis.Transpose() * parms.axis;
    const idVec3 offset = parms.origin - restOrigin * delta;
    alignas(16) const math::Mat4 transform = {{ { delta[0].x, delta[0].y, delta[0].z, 0.0f },
                                                { delta[1].x, delta[1].y, delta[1].z, 0.0f },
                                                { delta[2].x, delta[2].y, delta[2].z, 0.0f },
                                                { offset.x, offset.y, offset.z, 1.0f } }};
    world::PlanEntity(level, record, &transform);
}

// Builds the decals projected onto a visible entity since it was last seen (R_AddSingleModel's
// step): ProjectDecalOntoWorld only queues them, and a queued decal times out unseen.
void CreateDecals(const viewEntity_t & entity)
{
    idRenderEntityLocal * def = entity.entityDef;

    if (def->decals == nullptr)
    {
        return;
    }

    const idRenderModel * model = R_EntityDefDynamicModel(def);

    if (model != nullptr && model->NumSurfaces() > 0)
    {
        def->decals->CreateDeferredDecals(model);
    }
}

} // namespace

PS2_COLD_FUNC void Init()
{
    PS2_AssertMsg(!s_initialized, "scene initialized twice");

    R_InitFrameData();
    s_stats = {};
    s_initialized = true;
}

PS2_COLD_FUNC void Shutdown()
{
    if (!s_initialized)
    {
        return;
    }

    R_ShutdownFrameData();
    s_initialized = false;
}

bool IsInitialized()
{
    return s_initialized;
}

void BeginFrame()
{
    PS2_AssertMsg(s_initialized, "scene frame without its frame arena");

    R_ToggleSmpFrame();
}

void RenderView(const viewDef_t & view)
{
    PS2_AssertMsg(s_initialized && renderer::FrameStarted(), "a view drawn outside a renderer frame");

    // id's RenderScene closes any gui drawing first; the 2D queued so far draws under the view.
    ui::Flush();

    const idRenderWorldLocal & renderWorld = *view.renderWorld;
    const world::Level * level = renderWorld.cookedLevel;

    Stats stats = s_stats;
    stats.views = s_stats.views + 1U;
    stats.frame = renderer::FrameCount() + 1U;
    stats.area = view.areaNum;
    stats.entities = 0;
    stats.areas = 0;
    stats.batches = 0;
    stats.rigid = 0;
    stats.moved = 0;
    stats.guis = 0;

    for (int axis = 0; axis < 3; ++axis)
    {
        stats.eye[axis]     = view.renderView.vieworg[axis];
        stats.forward[axis] = view.renderView.viewaxis[0][axis];
    }

    stats.fovX = view.renderView.fov_x;
    stats.fovY = view.renderView.fov_y;

    // The areas drawn, planned in the order they draw (their textures go in first), and whether any
    // shows the sky: the sky box goes under the whole pass, and every sky surface's depth before any
    // other batch.
    bool drawing = false;
    bool sky = false;

    // The switchable lights' layers take their levels before the areas plan their batches.
    if (level != nullptr)
    {
        world::UpdateLayers(*level, renderWorld, view.renderView);
    }

    for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr; entity = entity->next)
    {
        const int area = DrawnArea(renderWorld, level, *entity);

        if (area >= 0)
        {
            drawing = true;
            sky = world::PlanArea(*level, static_cast<u32>(area)) || sky;
            continue;
        }

        // A rigid entity the game moves draws its cooked record (its area no longer does).
        const int record = DrawnRecord(level, *entity);

        if (record >= 0)
        {
            drawing = true;
            PlanRigidEntity(*level, static_cast<u32>(record), entity->entityDef->parms);
        }
    }

    if (drawing && level->entities != nullptr)
    {
        u32 count = 0;
        const world::EntityDraw * const draws = world::LastPassEntities(*level, count);
        stats.rigid = count;

        for (u32 draw = 0; draw < count; ++draw)
        {
            stats.moved += draws[draw].moved ? 1U : 0U;
        }
    }

    if (drawing)
    {
        // The GUIs in view redraw into their batches, which plan their textures with the pass's.
        alignas(16) const math::Mat4 viewProjection = ViewProjection(view);
        world::CollectGuis(*level, view, viewProjection);
        stats.guis = level->guis != nullptr ? level->guis->drawn : 0U;

        // The decals projected onto the entities in view since a view last saw them, built before the
        // models list them (CollectModels draws every visible entity's decals).
        for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr; entity = entity->next)
        {
            if (!entity->scissorRect.IsEmpty())
            {
                CreateDecals(*entity);
            }
        }

        // The md5 models (the scene's and the game's) list their skinned batches (the CPU path packs them),
        // and every visible entity its decals.
        world::CollectModels(*level, view);

        // The projected light this view sees (the player's flashlight), or the debug light.
        ApplyProjectors(renderWorld, *level, view);

        // World surfaces are time group 0 (renderEntity_t::timeGroup), in milliseconds.
        world::BeginPass(*level, viewProjection, static_cast<float>(view.renderView.time[0]) * 0.001f, sky, view.areaNum);
    }

    for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr && sky; entity = entity->next)
    {
        const int area = DrawnArea(renderWorld, level, *entity);

        if (area >= 0)
        {
            world::DrawAreaSky(*level, static_cast<u32>(area));
        }
    }

    for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr; entity = entity->next)
    {
        ++stats.entities;

        // An empty scissor means the entity is only listed for shadows. A pass that draws built its
        // decals before CollectModels.
        if (!drawing && !entity->scissorRect.IsEmpty())
        {
            CreateDecals(*entity);
        }

        const int area = DrawnArea(renderWorld, level, *entity);

        if (area < 0)
        {
            continue;
        }

        // The area's batches draw at EndPass, with the pass's others in texture order.
        ++stats.areas;
        stats.batches += level->sections.areas[area].batchCount - level->sections.areas[area].layerBatchCount;
    }

    if (drawing)
    {
        world::EndPass();
    }

    const int used = Max(frameData->frameMemoryAllocated.GetValue(), frameData->highWaterAllocated);
    stats.arenaBytes = Max(stats.arenaBytes, static_cast<std::uint32_t>(used));
    s_stats = stats;
}

const Stats & GetStats()
{
    return s_stats;
}

PS2_COLD_FUNC void LogRigidEntities(const idRenderWorld & world, const char * capture)
{
    const world::Level * const level = static_cast<const idRenderWorldLocal &>(world).cookedLevel;

    if (level == nullptr || level->entities == nullptr)
    {
        return;
    }

    u32 count = 0;
    const world::EntityDraw * const draws = world::LastPassEntities(*level, count);
    idStr records;

    for (u32 draw = 0; draw < count; ++draw)
    {
        records += va(draw == 0 ? "%u" : ",%u", draws[draw].record);
    }

    Log(LogLevel::Info, "[D3BFG] RIGID capture=%s drawn=%u records=%s\n", capture, count, count != 0 ? records.c_str() : "-");

    for (u32 draw = 0; draw < count; ++draw)
    {
        if (!draws[draw].moved)
        {
            continue;
        }

        const math::Mat4 & m = draws[draw].transform;
        const char * const name = level->sections.entityNames + level->sections.entities[draws[draw].record].nameOffset;
        Log(LogLevel::Info, "[D3BFG] RIGIDPOSE capture=%s record=%u name=%s rows=%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.4f,%.4f,%.4f\n",
            capture, draws[draw].record, name, static_cast<double>(m.m[0][0]), static_cast<double>(m.m[0][1]), static_cast<double>(m.m[0][2]),
            static_cast<double>(m.m[1][0]), static_cast<double>(m.m[1][1]), static_cast<double>(m.m[1][2]), static_cast<double>(m.m[2][0]),
            static_cast<double>(m.m[2][1]), static_cast<double>(m.m[2][2]), static_cast<double>(m.m[3][0]), static_cast<double>(m.m[3][1]),
            static_cast<double>(m.m[3][2]));
    }
}

PS2_COLD_FUNC void LogLayers(const idRenderWorld & world, const char * capture)
{
    const world::Level * const level = static_cast<const idRenderWorldLocal &>(world).cookedLevel;

    if (level == nullptr || level->lights == nullptr)
    {
        return;
    }

    idStr levels;

    for (u32 layer = 0; layer < level->sections.layerCount; ++layer)
    {
        if (level->lights->levels[layer] != 0)
        {
            levels += va(levels.IsEmpty() ? "%u:%u" : ",%u:%u", layer, static_cast<u32>(level->lights->levels[layer]));
        }
    }

    Log(LogLevel::Info, "[D3BFG] LAYERS capture=%s batches=%u levels=%s\n", capture, level->lights->orderCount, levels.IsEmpty() ? "-" : levels.c_str());
}

PS2_COLD_FUNC void LogAmbient(const idRenderWorld & world, const float (&point)[3])
{
    const world::Level * const level = static_cast<const idRenderWorldLocal &>(world).cookedLevel;

    if (level == nullptr)
    {
        return;
    }

    const int area = world.PointInArea(idVec3(point[0], point[1], point[2]));
    const world::Ambient ambient = world::AmbientLight(*level, area, point);
    Log(LogLevel::Info, "[D3BFG] AMBIENT point=%.1f,%.1f,%.1f area=%d rgb=%u,%u,%u corners=%u nearest=%d fallback=%d probes=%u\n",
        static_cast<double>(point[0]), static_cast<double>(point[1]), static_cast<double>(point[2]), area, static_cast<u32>(ambient.rgb[0]),
        static_cast<u32>(ambient.rgb[1]), static_cast<u32>(ambient.rgb[2]), static_cast<u32>(ambient.corners), ambient.nearest ? 1 : 0,
        ambient.fallback ? 1 : 0, static_cast<u32>(level->sections.probeCount));
}

PS2_COLD_FUNC void LogGuis(const idRenderWorld & world, const char * capture)
{
    const world::Level * const level = static_cast<const idRenderWorldLocal &>(world).cookedLevel;

    if (level == nullptr || level->guis == nullptr)
    {
        return;
    }

    const world::GameGuis & guis = *level->guis;
    const world::Sections & sections = level->sections;
    idStr drawn;

    // The GUIs the last pass drew: each record's entity and which of its GUIs (1-3).
    for (u32 view = 0; view < guis.viewCount; ++view)
    {
        if (guis.viewRecords[view] == world::kNoGuiRecord)
        {
            drawn += drawn.IsEmpty() ? "model/1" : ",model/1";
            continue;
        }

        const world::GuiRecord & record = sections.guis[guis.viewRecords[view]];
        drawn += va(drawn.IsEmpty() ? "%s/%u" : ",%s/%u", sections.guiNames + record.nameOffset, static_cast<u32>(record.gui));
    }

    Log(LogLevel::Info, "[D3BFG] GUIS capture=%s drawn=%u batches=%u dropped=%u packet_bytes=%u peak=%u full_passes=%u text_skipped=%u bound=%u "
        "entities=%s\n",
        capture, guis.drawn, guis.drawCount, guis.dropped, guis.packetBytes, guis.peakPacketBytes, guis.fullPasses, guis.textSkipped,
        guis.bindingCount, drawn.IsEmpty() ? "-" : drawn.c_str());

    // Each drawn GUI's corners in the world (its transform's rows: x, y, normal, origin), for the
    // gate's projection of its rectangle.
    for (u32 view = 0; view < guis.viewCount; ++view)
    {
        const math::Mat4 & rows = guis.transforms[view];
        const bool onModel = guis.viewRecords[view] == world::kNoGuiRecord;
        const world::GuiRecord * const record = onModel ? nullptr : &sections.guis[guis.viewRecords[view]];
        idStr corners;

        for (u32 corner = 0; corner < 4; ++corner)
        {
            const float u = (corner & 1U) != 0 ? 640.0f : 0.0f;
            const float v = (corner & 2U) != 0 ? 480.0f : 0.0f;
            const float point[3] = { rows.m[3][0] + rows.m[0][0] * u + rows.m[1][0] * v, rows.m[3][1] + rows.m[0][1] * u + rows.m[1][1] * v,
                                     rows.m[3][2] + rows.m[0][2] * u + rows.m[1][2] * v };
            corners += va(corner == 0 ? "%.2f,%.2f,%.2f" : ";%.2f,%.2f,%.2f", static_cast<double>(point[0]), static_cast<double>(point[1]),
                          static_cast<double>(point[2]));
        }

        Log(LogLevel::Info, "[D3BFG] GUIVIEW capture=%s entity=%s/%u corners=%s\n", capture, onModel ? "model" : sections.guiNames + record->nameOffset,
            onModel ? 1U : static_cast<u32>(record->gui), corners.c_str());
    }
}

PS2_COLD_FUNC void LogGuiSkips(const idRenderWorld & world)
{
    const world::Level * const level = static_cast<const idRenderWorldLocal &>(world).cookedLevel;

    if (level == nullptr || level->guis == nullptr)
    {
        return;
    }

    const world::GameGuis & guis = *level->guis;
    Log(LogLevel::Info, "[D3BFG] GUISKIPS scissor=%u unbound=%u facing=%u far=%u outside=%u\n", guis.skippedScissor, guis.skippedUnbound,
        guis.skippedFacing, guis.skippedFar, guis.skippedOutside);
}

PS2_COLD_FUNC void LogGuiPlaces(const idRenderWorld & world)
{
    const world::Level * const level = static_cast<const idRenderWorldLocal &>(world).cookedLevel;

    if (level != nullptr)
    {
        world::LogGuiPlaces(*level, world);
    }
}

PS2_COLD_FUNC DecalStats MeasureDecals(const idRenderWorld & world)
{
    const idRenderWorldLocal & local = static_cast<const idRenderWorldLocal &>(world);
    DecalStats stats;
    idBounds bounds;
    bounds.Clear();

    for (int index = 0; index < local.entityDefs.Num(); ++index)
    {
        const idRenderEntityLocal * def = local.entityDefs[index];

        if (def == nullptr || def->decals == nullptr || def->decals->FirstDecal() == def->decals->NextDecal())
        {
            continue;
        }

        ++stats.entities;

        for (unsigned int slot = def->decals->FirstDecal(); slot < def->decals->NextDecal(); ++slot)
        {
            const decal_t & decal = def->decals->Decal(slot);
            ++stats.decals;
            stats.vertices += static_cast<std::uint32_t>(decal.numVerts);

            // Decal vertices are in the entity's space; world areas sit at the origin unrotated.
            for (int vertex = 0; vertex < decal.numVerts; ++vertex)
            {
                bounds.AddPoint(decal.verts[vertex].xyz * def->parms.axis + def->parms.origin);
            }

            for (int corner = 0; corner + 2 < decal.numIndexes; corner += 3)
            {
                // The index list is padded to 16 bytes with (0, 0, 0) triangles.
                if (decal.indexes[corner + 0] == decal.indexes[corner + 1] && decal.indexes[corner + 1] == decal.indexes[corner + 2])
                {
                    continue;
                }

                ++stats.triangles;
                const idVec3 & a = decal.verts[decal.indexes[corner + 0]].xyz;
                const idVec3 & b = decal.verts[decal.indexes[corner + 1]].xyz;
                const idVec3 & c = decal.verts[decal.indexes[corner + 2]].xyz;
                stats.area += 0.5f * (b - a).Cross(c - a).Length();
            }
        }
    }

    for (int axis = 0; axis < 3; ++axis)
    {
        stats.boundsMin[axis] = stats.vertices != 0 ? bounds[0][axis] : 0.0f;
        stats.boundsMax[axis] = stats.vertices != 0 ? bounds[1][axis] : 0.0f;
    }

    return stats;
}

#if PS2_D3BFG_DEBUG
PS2_COLD_FUNC void LogProjectedLights(const idRenderWorld & base)
{
    const idRenderWorldLocal & world = static_cast<const idRenderWorldLocal &>(base);

    for (int index = 0; index < world.lightDefs.Num(); ++index)
    {
        const idRenderLightLocal * const light = world.lightDefs[index];

        if (light == nullptr || light->parms.parallel)
        {
            continue;
        }

        const char * const shader = light->lightShader != nullptr ? light->lightShader->GetName() : "none";
        const bool known = world.cookedLevel != nullptr && world::IsProjectorMaterial(*world.cookedLevel, shader);
        const bool baked = world.cookedLevel != nullptr && world::IsBakedLightDef(*world.cookedLevel, index);

        // The lights the projector could draw: not baked, with a cooked image.
        if (baked || !known)
        {
            continue;
        }

        Log(LogLevel::Info, "[D3BFG] PROJLIGHT %d shader=%s point=%d origin=%.1f,%.1f,%.1f allow=%d suppress=%d seen=%d\n", index, shader,
            light->parms.pointLight ? 1 : 0, static_cast<double>(light->parms.origin.x), static_cast<double>(light->parms.origin.y),
            static_cast<double>(light->parms.origin.z), light->parms.allowLightInViewID, light->parms.suppressLightInViewID,
            light->viewCount == tr.viewCount ? 1 : 0);
    }
}

PS2_COLD_FUNC void SetDynamicLights(bool on)
{
    s_dynamicLights = on;
}

PS2_COLD_FUNC void SetEyeProjector(const char * material, unsigned count)
{
    PS2_AssertMsg(count >= 1 && count <= world::kMaxProjectors, "eye projector count out of range");
    s_eyeProjector = material;
    s_eyeProjectorCount = count;

    if (material == nullptr)
    {
        static constexpr u8 kWhite[4] = {0x80, 0x80, 0x80, 0x80};
        world::SetProjector(0, nullptr, kWhite, nullptr);
    }
}
#endif // PS2_D3BFG_DEBUG

} // namespace ps2::renderer::scene

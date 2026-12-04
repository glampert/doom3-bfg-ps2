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
#include "ps2/renderer/gs.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/world.h"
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

    for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr; entity = entity->next)
    {
        const int area = DrawnArea(renderWorld, level, *entity);

        if (area >= 0)
        {
            drawing = true;
            sky = world::PlanArea(*level, static_cast<u32>(area)) || sky;
        }
    }

    if (drawing)
    {
        // World surfaces are time group 0 (renderEntity_t::timeGroup), in milliseconds.
        world::BeginPass(*level, ViewProjection(view), static_cast<float>(view.renderView.time[0]) * 0.001f, sky, view.areaNum);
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

        // An empty scissor means the entity is only listed for shadows.
        if (!entity->scissorRect.IsEmpty())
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
        stats.batches += level->sections.areas[area].batchCount;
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

} // namespace ps2::renderer::scene

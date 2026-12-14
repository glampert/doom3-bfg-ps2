// ================================================================================================
// File: static_models.cpp
// Brief: Classify func_static brush models and merge the static ones into the area models.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/static_models.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <set>
#include <string>

namespace assets
{
namespace
{

using Vec3f = std::array<float, 3>;
using Axis = std::array<Vec3f, 3>;

// A surface keeps 16-bit indices on the PS2 (proc.h).
static constexpr std::size_t kMaxSurfaceVertices = 65535;

static std::string Lower(std::string text)
{
    for (char & character : text)
    {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }

    return text;
}

static Vec3f Rotate(const Axis & axis, const Vec3f & local)
{
    Vec3f world = {};

    for (std::size_t component = 0; component < 3; ++component)
    {
        world[component] = local[0] * axis[0][component] + local[1] * axis[1][component] + local[2] * axis[2][component];
    }

    return world;
}

// Whether the entity sets any of the parms a material may read: _color (parms 0-2) or shaderParmN.
static bool SetsParms(const MapEntity & entity)
{
    Vec3f color = { 1.0f, 1.0f, 1.0f };

    if (entity.Vector("_color", color) && (color[0] != 1.0f || color[1] != 1.0f || color[2] != 1.0f))
    {
        return true;
    }

    for (const auto & [key, value] : entity.keys)
    {
        if (key.rfind("shaderparm", 0) == 0)
        {
            return true;
        }
    }

    return false;
}

static bool ReadsParms(const MaterialInfo & material)
{
    for (const MaterialStage & stage : material.stages)
    {
        unsigned reads = ExpressionReads(stage.condition);

        for (const MaterialExpression & channel : stage.color)
        {
            reads |= ExpressionReads(channel);
        }

        if ((reads & kExpressionReadsParms) != 0)
        {
            return true;
        }
    }

    return false;
}

// Keys that only place and draw an entity's model, or say whether it is solid: an entity with any
// other (a sound, a GUI, a spawn class, a skill flag, a clip model of its own) may do more, so the
// game must spawn it. "type" is the editor's patch kind, which the game never reads.
static bool FoldableKey(const std::string & key)
{
    static constexpr const char * kKeys[] = { "classname", "name",      "model",         "origin",
                                              "rotation",  "angle",     "_color",        "skin",
                                              "solid",     "type",      "noshadows",     "noselfshadows",
                                              "nodynamicinteractions" };

    if (key.rfind("shaderparm", 0) == 0)
    {
        return true;
    }

    for (const char * known : kKeys)
    {
        if (key == known)
        {
            return true;
        }
    }

    return false;
}

// Every lowercase word of the entity's values but its own name (an inline model's key names its
// entity): the names this entity may look up.
static void AddNamedWords(const MapEntity & entity, std::set<std::string> & words)
{
    const std::string self = Lower(entity.String("name"));

    for (const auto & [key, value] : entity.keys)
    {
        if (key == "name")
        {
            continue;
        }

        const std::string text = Lower(value);
        std::size_t at = 0;

        while (at < text.size())
        {
            while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])) != 0)
            {
                ++at;
            }

            std::size_t end = at;

            while (end < text.size() && std::isspace(static_cast<unsigned char>(text[end])) == 0)
            {
                ++end;
            }

            if (end > at && text.compare(at, end - at, self) != 0)
            {
                words.insert(text.substr(at, end - at));
            }

            at = end;
        }
    }
}

} // namespace

ShaderParms EntityShaderParms(const MapEntity & entity)
{
    ShaderParms parms = {};
    Vec3f color = { 1.0f, 1.0f, 1.0f };
    (void)entity.Vector("_color", color);
    parms[0] = color[0];
    parms[1] = color[1];
    parms[2] = color[2];

    for (std::size_t index = 3; index < parms.size(); ++index)
    {
        parms[index] = entity.Float("shaderparm" + std::to_string(index), index == 3 ? 1.0f : 0.0f);
    }

    return parms;
}

const char * StaticModelRefusal(const MapEntity & entity, const LightContext & context)
{
    const std::string name = Lower(entity.String("name"));

    if (entity.Find("bind") != nullptr || entity.Find("bindtojoint") != nullptr || entity.Find("bindorientated") != nullptr)
    {
        return "bound";
    }

    if (entity.Bool("hide", false))
    {
        return "hidden";
    }

    if (context.targeted.count(name) != 0)
    {
        return "targeted";
    }

    if (ScriptMentions(context, name))
    {
        return "scripted";
    }

    return nullptr;
}

bool SurfaceReadsEntityParms(const MapEntity & entity, const ProcSurface & surface, const std::map<std::string, MaterialInfo> & materials)
{
    if (!SetsParms(entity))
    {
        return false;
    }

    const auto found = materials.find(Lower(surface.material));
    return found != materials.end() && ReadsParms(found->second);
}

bool SurfaceStaysWithEntity(const MapEntity & entity, const ProcSurface & surface, const std::map<std::string, MaterialInfo> & materials)
{
    const auto found = materials.find(Lower(surface.material));
    return found != materials.end() && (found->second.gui || (SurfaceReadsEntityParms(entity, surface, materials) && found->second.translucent));
}

std::string CanonicalDeclName(const std::string & name)
{
    std::string canonical = Lower(name);

    for (char & character : canonical)
    {
        character = character == '\\' ? '/' : character;
    }

    const std::size_t dot = canonical.rfind('.');
    return dot == std::string::npos ? canonical : canonical.substr(0, dot);
}

namespace
{

// R_SurfaceToTextureAxis on a model surface: the GUI's 640x480 placed by its first triangle and the
// floor of its UV bounds' middle, scaled to rows a GUI point multiplies (ProcGuiSurface); false when
// that triangle's UVs are degenerate.
static bool GuiPlacement(const ProcSurface & surface, std::array<std::array<float, 3>, 4> & rows)
{
    if (surface.indices.size() < 3)
    {
        return false;
    }

    float boundsMin[2] = { 999999.0f, 999999.0f };
    float boundsMax[2] = { -999999.0f, -999999.0f };

    for (const ProcVertex & vertex : surface.vertices)
    {
        for (std::size_t axis = 0; axis < 2; ++axis)
        {
            boundsMin[axis] = std::min(boundsMin[axis], vertex.uv[axis]);
            boundsMax[axis] = std::max(boundsMax[axis], vertex.uv[axis]);
        }
    }

    const float originS = std::floor((boundsMin[0] + boundsMax[0]) * 0.5f);
    const float originT = std::floor((boundsMin[1] + boundsMax[1]) * 0.5f);
    const ProcVertex & a = surface.vertices[surface.indices[0]];
    const ProcVertex & b = surface.vertices[surface.indices[1]];
    const ProcVertex & c = surface.vertices[surface.indices[2]];
    float d0[5] = {};
    float d1[5] = {};

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        d0[axis] = b.position[axis] - a.position[axis];
        d1[axis] = c.position[axis] - a.position[axis];
    }

    d0[3] = b.uv[0] - a.uv[0];
    d0[4] = b.uv[1] - a.uv[1];
    d1[3] = c.uv[0] - a.uv[0];
    d1[4] = c.uv[1] - a.uv[1];
    const float area = d0[3] * d1[4] - d0[4] * d1[3];

    if (area == 0.0f)
    {
        return false;
    }

    const float inverse = 1.0f / area;
    std::array<float, 3> s = {};
    std::array<float, 3> t = {};

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        s[axis] = (d0[axis] * d1[4] - d0[4] * d1[axis]) * inverse;
        t[axis] = (d0[3] * d1[axis] - d0[axis] * d1[3]) * inverse;
    }

    // idPlane::FromPoints(a, b, c): (a - b) x (c - b), normalized.
    const std::array<float, 3> u = { a.position[0] - b.position[0], a.position[1] - b.position[1], a.position[2] - b.position[2] };
    const std::array<float, 3> v = { c.position[0] - b.position[0], c.position[1] - b.position[1], c.position[2] - b.position[2] };
    std::array<float, 3> normal = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
    const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);

    for (float & component : normal)
    {
        component = length > 0.0f ? component / length : 0.0f;
    }

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        rows[0][axis] = s[axis] * (1.0f / 640.0f);
        rows[1][axis] = t[axis] * (1.0f / 480.0f);
        rows[2][axis] = normal[axis];
        rows[3][axis] = a.position[axis] + (originS - a.uv[0]) * s[axis] + (originT - a.uv[1]) * t[axis];
    }

    return true;
}

// Records a GUI surface the entity keeps in its model (ProcFile::guiSurfaces): an entity GUI's; a
// GUI file a material names is counted and left out.
// Keeps a parm-coloured translucent surface's quads for its entity (ProcFile::entityQuads): each pair of
// triangles sharing an edge, its corners in winding order (id's R_WindingFromTriangles for a quad). A flare
// deform takes exactly one quad (id draws nothing of another); a surface of no quads is counted refused.
static void RecordEntityQuads(ProcFile & proc, const MapEntity & entity, const ProcSurface & surface,
                              const std::map<std::string, MaterialInfo> & materials, StaticModelStats & stats)
{
    const auto found = materials.find(Lower(surface.material));

    if (found == materials.end() || found->second.gui)
    {
        return;
    }

    const std::string & deform = found->second.deform;
    const std::uint32_t kind = deform == "flare" ? 2U : deform == "sprite" ? 1U : 0U;

    if (surface.indices.empty())
    {
        return;
    }

    if ((!deform.empty() && kind == 0) || surface.indices.size() % 6 != 0 ||
        (kind == 2 && (surface.vertices.size() != 4 || surface.indices.size() != 6)))
    {
        ++stats.entityQuadsRefused;
        return;
    }

    std::vector<ProcEntityQuad> quads;
    // id's flare spread: the deform register with the entity's parms (r_flareSize 1).
    ExpressionInputs inputs;
    inputs.parms = EntityShaderParms(entity);
    const float spread = kind == 2 ? std::max(0.0f, EvaluateExpression(found->second.deformValue, inputs, 16.0f)) : 0.0f;

    for (std::size_t first = 0; first < surface.indices.size(); first += 6)
    {
        const std::uint32_t * const a = &surface.indices[first];
        const std::uint32_t * const b = &surface.indices[first + 3];
        const auto InSecond = [b](std::uint32_t vertex)
        {
            return vertex == b[0] || vertex == b[1] || vertex == b[2];
        };

        int shared = -1;

        for (int edge = 0; edge < 3 && shared < 0; ++edge)
        {
            shared = InSecond(a[edge]) && InSecond(a[(edge + 1) % 3]) ? edge : -1;
        }

        std::uint32_t extra = b[0];

        for (int corner = 0; corner < 3; ++corner)
        {
            extra = b[corner] != a[0] && b[corner] != a[1] && b[corner] != a[2] ? b[corner] : extra;
        }

        if (shared < 0 || extra == a[0] || extra == a[1] || extra == a[2])
        {
            ++stats.entityQuadsRefused;
            return;
        }

        // Across the shared edge from the first triangle's third corner.
        const std::uint32_t winding[4] = { a[shared], extra, a[(shared + 1) % 3], a[(shared + 2) % 3] };
        ProcEntityQuad quad;
        quad.entity = entity.String("name");
        quad.material = surface.material;
        quad.kind = kind;
        quad.spread = spread;

        for (int corner = 0; corner < 4; ++corner)
        {
            quad.corners[static_cast<std::size_t>(corner)] = surface.vertices[winding[corner]].position;
            quad.uvs[static_cast<std::size_t>(corner)] = surface.vertices[winding[corner]].uv;
        }

        quads.push_back(std::move(quad));
    }

    stats.entityQuads += quads.size();
    proc.entityQuads.insert(proc.entityQuads.end(), quads.begin(), quads.end());
}

static void RecordGuiSurface(ProcFile & proc, const MapEntity & entity, const ProcSurface & surface,
                             const std::map<std::string, MaterialInfo> & materials, StaticModelStats & stats)
{
    const auto found = materials.find(Lower(surface.material));

    if (found == materials.end() || !found->second.gui)
    {
        return;
    }

    ProcGuiSurface gui;
    gui.entity = entity.String("name");
    gui.gui = static_cast<std::uint32_t>(found->second.entityGui);

    if (gui.gui == 0 || !GuiPlacement(surface, gui.rows))
    {
        ++stats.guiSurfacesLeftOut;
        return;
    }

    // An inline model kept whole by the static merge reaches the drawn entities' pass too: its GUI is
    // recorded once (a second record would redraw it on the same spot).
    const bool recorded = std::any_of(proc.guiSurfaces.begin(), proc.guiSurfaces.end(), [&gui](const ProcGuiSurface & other)
                                      {
                                          return other.entity == gui.entity && other.gui == gui.gui && other.rows == gui.rows;
                                      });

    if (recorded)
    {
        return;
    }

    ++stats.guiSurfaces;
    proc.guiSurfaces.push_back(gui);
}

// How far off its face a triangle on a brush face looks for its area (world units).
static constexpr float kAreaProbeOffset = 1.0f;

// Places the surfaces of 'model' (the entity's, at its origin and axis) into the area models, each
// triangle into the area holding its centroid (else the point a unit off its face, else a corner,
// else the origin), joining an area
// surface of its material, parms and lighting while that has room. Surfaces that stay with the
// entity go to 'kept'; 'merged' gets bit i for each surface i the areas now draw (bits past 31 are
// not recorded). 'triangles' and 'solid' count what was placed and what fell in solid space.
static void PlaceModel(ProcFile & proc, const std::vector<std::size_t> & areaModels, const MapEntity & entity, const ProcModel & model,
                       bool vertexLit, const std::map<std::string, MaterialInfo> & materials, StaticModelStats & stats, std::vector<ProcSurface> & kept,
                       std::uint32_t & merged, std::size_t & triangles, std::size_t & solid)
{
    Vec3f origin = {};
    Axis axis = {};
    entity.Placement(origin, axis);
    const int originArea = PointInArea(proc, origin);
    const ShaderParms entityParms = EntityShaderParms(entity);
    merged = 0;

    for (std::size_t surfaceIndex = 0; surfaceIndex < model.surfaces.size(); ++surfaceIndex)
    {
        const ProcSurface & surface = model.surfaces[surfaceIndex];

        if (SurfaceStaysWithEntity(entity, surface, materials))
        {
            RecordGuiSurface(proc, entity, surface, materials, stats);

            if (const auto known = materials.find(surface.material); known != materials.end() && !known->second.gui)
            {
                ++stats.parmMaterials[surface.material];
            }

            RecordEntityQuads(proc, entity, surface, materials, stats);

            kept.push_back(surface);
            continue;
        }

        merged |= surfaceIndex < 32 ? 1U << surfaceIndex : 0U;

        // A surface whose material reads the parms keeps the entity's; the rest draw as the world's.
        std::uint32_t parms = 0;

        if (SurfaceReadsEntityParms(entity, surface, materials))
        {
            ++stats.parmSurfaces;
            const auto known = std::find(proc.parmSets.begin(), proc.parmSets.end(), entityParms);
            parms = static_cast<std::uint32_t>(known - proc.parmSets.begin()) + 1U;

            if (known == proc.parmSets.end())
            {
                proc.parmSets.push_back(entityParms);
            }
        }

        std::vector<ProcVertex> world = surface.vertices;

        for (ProcVertex & vertex : world)
        {
            const Vec3f position = Rotate(axis, vertex.position);

            for (std::size_t component = 0; component < 3; ++component)
            {
                vertex.position[component] = origin[component] + position[component];
            }

            vertex.normal = Rotate(axis, vertex.normal);
        }

        // Each triangle's area, then each area's share of the surface.
        std::map<int, std::vector<std::size_t> > byArea;

        for (std::size_t first = 0; first + 2 < surface.indices.size(); first += 3)
        {
            Vec3f centroid = {};

            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                for (std::size_t component = 0; component < 3; ++component)
                {
                    centroid[component] += world[surface.indices[first + corner]].position[component] / 3.0f;
                }
            }

            int area = PointInArea(proc, centroid);

            // A triangle lying on a brush face (a door frame's threshold on the floor) has its centroid
            // and corners on the face's plane, which the area walk puts behind it, in the solid: the
            // area it is seen from lies a unit off its face, along its vertices' normals.
            if (area < 0)
            {
                const Vec3f & a = world[surface.indices[first]].position;
                const Vec3f & b = world[surface.indices[first + 1]].position;
                const Vec3f & c = world[surface.indices[first + 2]].position;
                const Vec3f ab = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
                const Vec3f ac = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
                Vec3f face = { ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0] };
                float facing = 0.0f;
                float length = 0.0f;

                for (std::size_t component = 0; component < 3; ++component)
                {
                    for (std::size_t corner = 0; corner < 3; ++corner)
                    {
                        facing += face[component] * world[surface.indices[first + corner]].normal[component];
                    }

                    length += face[component] * face[component];
                }

                if (length > 0.0f)
                {
                    const float scale = (facing < 0.0f ? -kAreaProbeOffset : kAreaProbeOffset) / std::sqrt(length);
                    const Vec3f probe = { centroid[0] + face[0] * scale, centroid[1] + face[1] * scale, centroid[2] + face[2] * scale };
                    area = PointInArea(proc, probe);
                }
            }

            for (std::size_t corner = 0; corner < 3 && area < 0; ++corner)
            {
                area = PointInArea(proc, world[surface.indices[first + corner]].position);
            }

            area = area >= 0 ? area : originArea;

            if (area < 0)
            {
                ++solid;
                continue;
            }

            byArea[area].push_back(first);
            ++triangles;
        }

        for (const auto & [area, areaTriangles] : byArea)
        {
            ProcModel & target = proc.models[areaModels[static_cast<std::size_t>(area)]];
            // At most three new vertices a triangle.
            const std::size_t needed = std::min(world.size(), 3 * areaTriangles.size());
            ProcSurface * into = nullptr;

            for (ProcSurface & candidate : target.surfaces)
            {
                if (candidate.material == surface.material && candidate.parms == parms && candidate.vertexLit == vertexLit && candidate.entity == 0 &&
                    candidate.vertices.size() + needed <= kMaxSurfaceVertices)
                {
                    into = &candidate;
                    break;
                }
            }

            if (into == nullptr)
            {
                target.surfaces.push_back(ProcSurface{ surface.material, {}, {}, parms, vertexLit });
                into = &target.surfaces.back();
                ++stats.surfacesAdded;
            }

            std::vector<std::uint32_t> remap(world.size(), std::numeric_limits<std::uint32_t>::max());

            for (const std::size_t first : areaTriangles)
            {
                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const std::uint32_t source = surface.indices[first + corner];

                    if (remap[source] == std::numeric_limits<std::uint32_t>::max())
                    {
                        remap[source] = static_cast<std::uint32_t>(into->vertices.size());
                        into->vertices.push_back(world[source]);
                    }

                    into->indices.push_back(remap[source]);
                }
            }
        }
    }
}

static ProcMergedEntity MergedEntity(const MapEntity & entity, std::uint32_t merged, bool partial)
{
    ProcMergedEntity record;
    record.name = entity.String("name");
    record.model = entity.String("model");
    entity.Placement(record.origin, record.axis);
    record.surfaces = partial ? merged : 0xFFFFFFFFU;
    record.partial = partial;
    return record;
}

} // namespace

// The entity's model with its skin's materials: 'skinned' gets the copy, and the return is the model
// to merge; null when the entity names a skin no file declares (or none were scanned).
static const ProcModel * Skinned(const MapEntity & entity, const ProcModel & model, const std::map<std::string, Skin> * skins, ProcModel & skinned)
{
    const std::string * name = entity.Find("skin");

    if (name == nullptr)
    {
        return &model;
    }

    if (skins == nullptr)
    {
        return nullptr;
    }

    const auto found = skins->find(CanonicalDeclName(*name));

    if (found == skins->end())
    {
        return nullptr;
    }

    skinned = model;

    for (ProcSurface & surface : skinned.surfaces)
    {
        surface.material = RemapBySkin(found->second, surface.material);
    }

    return &skinned;
}

bool MergeStaticModels(ProcFile & proc, const std::vector<MapEntity> & entities, const LightContext & context,
                       const std::map<std::string, MaterialInfo> & materials, StaticModelStats & stats, std::string & error,
                       const ResourceReader * readMesh, const std::map<std::string, Skin> * skins)
{
    stats = StaticModelStats();
    proc.mergedEntities.clear();
    std::map<std::string, std::size_t> models;
    std::vector<std::size_t> areaModels(static_cast<std::size_t>(proc.areaCount), proc.models.size());

    for (std::size_t index = 0; index < proc.models.size(); ++index)
    {
        const std::string name = Lower(proc.models[index].name);

        if (name.rfind("_area", 0) == 0)
        {
            char * end = nullptr;
            const long area = std::strtol(name.c_str() + 5, &end, 10);

            if (end != name.c_str() + 5 && *end == '\0' && area >= 0 && area < proc.areaCount)
            {
                areaModels[static_cast<std::size_t>(area)] = index;
            }

            continue;
        }

        models.emplace(name, index);
    }

    if (std::find(areaModels.begin(), areaModels.end(), proc.models.size()) != areaModels.end())
    {
        error = "an area has no model";
        return false;
    }

    // Inline models merged (each once, even when two entities name one), with the mask of the first.
    std::map<std::size_t, std::uint32_t> merged;
    std::map<std::string, ProcModel> meshes;

    for (const MapEntity & entity : entities)
    {
        if (Lower(entity.String("classname")) != "func_static")
        {
            continue;
        }

        const auto found = models.find(Lower(entity.String("model")));
        const std::string meshName = readMesh != nullptr ? GeneratedModelName(entity.String("model")) : std::string();

        if (found != models.end())
        {
            ++stats.inlineModels;
            ProcModel & model = proc.models[found->second];

            if (const char * reason = StaticModelRefusal(entity, context))
            {
                ++stats.kept[reason];
                continue;
            }

            const auto previous = merged.find(found->second);

            if (previous != merged.end())
            {
                // Two entities naming one inline model: id would draw it twice; merge it once, and
                // record the second entity too, so neither draws it again.
                proc.mergedEntities.push_back(MergedEntity(entity, previous->second, false));
                continue;
            }

            // GUI surfaces and translucent surfaces coloured by the entity's parms (flares, glass,
            // glow decals) stay in its model, for the entity to draw with them; the rest join the
            // areas, with the entity's skin's materials.
            ProcModel skinnedModel;
            const ProcModel * placed = Skinned(entity, model, skins, skinnedModel);

            if (placed == nullptr)
            {
                ++stats.kept["skin"];
                continue;
            }

            std::vector<ProcSurface> kept;
            std::uint32_t mask = 0;
            PlaceModel(proc, areaModels, entity, *placed, false, materials, stats, kept, mask, stats.triangles, stats.solidTriangles);

            if (kept.empty())
            {
                merged.emplace(found->second, 0xFFFFFFFFU);
                proc.mergedEntities.push_back(MergedEntity(entity, mask, false));
                ++stats.merged;
                continue;
            }

            stats.keptSurfaces += kept.size();

            if (kept.size() == model.surfaces.size())
            {
                ++stats.kept["surfaces"];
                continue;
            }

            proc.mergedEntities.push_back(MergedEntity(entity, mask, true));
            model.surfaces = std::move(kept);
            ++stats.partial;
            continue;
        }

        if (meshName.empty())
        {
            continue;
        }

        // A mesh model (.lwo, .ase) from its binary render model, read once.
        ++stats.meshModels;

        if (const char * reason = StaticModelRefusal(entity, context))
        {
            ++stats.meshKept[reason];
            continue;
        }

        auto mesh = meshes.find(meshName);

        if (mesh == meshes.end())
        {
            std::vector<std::uint8_t> bytes;
            std::string readError;
            ProcModel model;

            if (!(*readMesh)(meshName, bytes, readError))
            {
                if (!readError.empty())
                {
                    error = meshName + ": " + readError;
                    return false;
                }

                ++stats.meshKept["missing"];
                continue;
            }

            if (!ParseBinaryModel(bytes, model, error))
            {
                error = meshName + ": " + error;
                return false;
            }

            mesh = meshes.emplace(meshName, std::move(model)).first;
        }

        ProcModel skinnedMesh;
        const ProcModel * placedMesh = Skinned(entity, mesh->second, skins, skinnedMesh);

        if (placedMesh == nullptr)
        {
            ++stats.meshKept["skin"];
            continue;
        }

        std::vector<ProcSurface> kept;
        std::uint32_t mask = 0;
        PlaceModel(proc, areaModels, entity, *placedMesh, true, materials, stats, kept, mask, stats.meshTriangles, stats.meshSolidTriangles);

        if (kept.size() == mesh->second.surfaces.size())
        {
            ++stats.meshKept["surfaces"];
            continue;
        }

        // A partial merge must name every surface the areas took.
        if (!kept.empty() && mesh->second.surfaces.size() > 32)
        {
            error = meshName + ": a partial merge of a model with more than 32 surfaces";
            return false;
        }

        proc.mergedEntities.push_back(MergedEntity(entity, mask, !kept.empty()));
        stats.keptSurfaces += kept.size();
        ++(kept.empty() ? stats.meshMerged : stats.meshPartial);
    }

    stats.parmSets = proc.parmSets.size();
    stats.mergedEntities = proc.mergedEntities.size();

    // Merged models leave the file, from the back so indices stay valid.
    for (auto index = merged.rbegin(); index != merged.rend(); ++index)
    {
        proc.models.erase(proc.models.begin() + static_cast<std::ptrdiff_t>(index->first));
    }

    return true;
}

// Classes whose model a rigid entity draws (idMover, idDoor and their kin, lights and items with a
// model, a kept func_static); triggers and everything else carry models no one sees.
static bool DrawnClass(const std::string & classname)
{
    static constexpr const char * kClasses[] = { "func_door", "func_mover", "func_static", "func_splinemover", "func_rotating", "func_bobbing",
                                                 "func_pendulum", "func_plat", "func_elevator", "light", "item_generic" };

    for (const char * name : kClasses)
    {
        if (classname == name)
        {
            return true;
        }
    }

    return false;
}

// Spawn classes whose entities draw their class's model as a rigid body: moveables and items, the
// game's idMoveable and idItem families.
static bool RigidSpawnClass(const EntityDefs & defs, const std::string & classname)
{
    static constexpr const char * kClasses[] = { "idMoveable", "idBarrel", "idExplodingBarrel", "idItem", "idItemPowerup", "idObjective",
                                                 "idVideoCDItem", "idPDAItem", "idMoveableItem", "idMoveablePDAItem" };
    const std::string * const spawnclass = FindEntityDefKey(defs, classname, "spawnclass");

    if (spawnclass == nullptr)
    {
        return false;
    }

    for (const char * name : kClasses)
    {
        if (*spawnclass == name)
        {
            return true;
        }
    }

    return false;
}

// The entity with its class's keys under its own (idDict::SetDefaults over the class and its parents
// through "inherit", nearest first), as SpawnEntityDef gives them to the spawned entity. Editor keys
// stay out.
static MapEntity WithClassKeys(const MapEntity & entity, const EntityDefs & defs, const std::string & classname)
{
    MapEntity merged = entity;
    std::string current = classname;

    for (int depth = 0; depth < 32; ++depth)
    {
        const auto found = defs.find(current);

        if (found == defs.end())
        {
            break;
        }

        for (const auto & [key, value] : found->second.keys)
        {
            if (key != "inherit" && key.rfind("editor_", 0) != 0 && merged.Find(key) == nullptr)
            {
                merged.keys.emplace_back(key, value);
            }
        }

        const auto parent = found->second.keys.find("inherit");

        if (parent == found->second.keys.end())
        {
            break;
        }

        current = Lower(parent->second);
    }

    return merged;
}

bool PlaceEntityModels(ProcFile & proc, const std::vector<MapEntity> & entities, const std::map<std::string, MaterialInfo> & materials,
                       StaticModelStats & stats, std::string & error, const ResourceReader * readMesh, const std::map<std::string, Skin> * skins,
                       const EntityDefs * defs)
{
    std::map<std::string, std::size_t> models;
    std::vector<std::size_t> areaModels(static_cast<std::size_t>(proc.areaCount), proc.models.size());
    std::set<std::string> merged;

    for (std::size_t index = 0; index < proc.models.size(); ++index)
    {
        const std::string name = Lower(proc.models[index].name);
        char * end = nullptr;
        const long area = name.rfind("_area", 0) == 0 ? std::strtol(name.c_str() + 5, &end, 10) : -1;

        if (area >= 0 && end != name.c_str() + 5 && *end == '\0' && area < proc.areaCount)
        {
            areaModels[static_cast<std::size_t>(area)] = index;
        }
        else
        {
            models.emplace(name, index);
        }
    }

    for (const ProcMergedEntity & entity : proc.mergedEntities)
    {
        merged.insert(Lower(entity.name));
    }

    std::map<std::string, ProcModel> meshes;

    for (const MapEntity & mapEntity : entities)
    {
        const std::string classname = Lower(mapEntity.String("classname"));
        const bool classKeys = defs != nullptr && !DrawnClass(classname) && RigidSpawnClass(*defs, classname);
        const MapEntity entity = classKeys ? WithClassKeys(mapEntity, *defs, classname) : mapEntity;
        const std::string key = entity.String("model");

        if (key.empty() || !(classKeys || DrawnClass(classname)) || merged.count(Lower(entity.String("name"))) != 0)
        {
            continue;
        }

        // The model: a proc inline model (the merge left it, whole or but for its kept surfaces) or a
        // mesh; a name the proc and containers lack (an md5, a particle system) is not rigid.
        const auto found = models.find(Lower(key));
        const std::string meshName = readMesh != nullptr ? GeneratedModelName(key) : std::string();
        const ProcModel * model = found != models.end() ? &proc.models[found->second] : nullptr;

        if (model == nullptr && !meshName.empty())
        {
            auto mesh = meshes.find(meshName);

            if (mesh == meshes.end())
            {
                std::vector<std::uint8_t> bytes;
                std::string readError;
                ProcModel read;

                if (!(*readMesh)(meshName, bytes, readError))
                {
                    if (!readError.empty())
                    {
                        error = meshName + ": " + readError;
                        return false;
                    }

                    ++stats.drawnKept["missing"];
                    continue;
                }

                if (!ParseBinaryModel(bytes, read, error))
                {
                    error = meshName + ": " + error;
                    return false;
                }

                mesh = meshes.emplace(meshName, std::move(read)).first;
            }

            model = &mesh->second;
        }

        if (model == nullptr)
        {
            continue;
        }

        if (entity.Bool("hide", false))
        {
            ++stats.drawnKept["hidden"];
            continue;
        }

        ProcModel skinnedModel;
        const ProcModel * placed = Skinned(entity, *model, skins, skinnedModel);

        if (placed == nullptr)
        {
            ++stats.drawnKept["skin"];
            continue;
        }

        Vec3f origin = {};
        Axis axis = {};
        entity.Placement(origin, axis);
        int home = PointInArea(proc, origin);

        // An origin in solid space (a door's hinge in the wall): the area holding a vertex.
        for (std::size_t surface = 0; surface < placed->surfaces.size() && home < 0; ++surface)
        {
            for (std::size_t vertex = 0; vertex < placed->surfaces[surface].vertices.size() && home < 0; ++vertex)
            {
                const Vec3f local = Rotate(axis, placed->surfaces[surface].vertices[vertex].position);
                home = PointInArea(proc, { origin[0] + local[0], origin[1] + local[1], origin[2] + local[2] });
            }
        }

        if (home < 0)
        {
            ++stats.drawnKept["solid"];
            continue;
        }

        const auto ordinal = static_cast<std::uint32_t>(proc.mergedEntities.size()) + 1U;
        ProcModel & target = proc.models[areaModels[static_cast<std::size_t>(home)]];
        const std::size_t before = target.surfaces.size();
        std::uint32_t mask = 0;

        for (std::size_t index = 0; index < placed->surfaces.size(); ++index)
        {
            const ProcSurface & surface = placed->surfaces[index];

            if (SurfaceStaysWithEntity(entity, surface, materials) || surface.indices.empty())
            {
                RecordGuiSurface(proc, entity, surface, materials, stats);

                if (const auto known = materials.find(surface.material); known != materials.end() && !known->second.gui)
                {
                    ++stats.parmMaterials[surface.material];
                }

                RecordEntityQuads(proc, entity, surface, materials, stats);

                continue;
            }

            ProcSurface world = surface;
            world.vertexLit = true;
            world.entity = ordinal;
            world.parms = 0;

            if (SurfaceReadsEntityParms(entity, surface, materials))
            {
                const ShaderParms entityParms = EntityShaderParms(entity);
                const auto known = std::find(proc.parmSets.begin(), proc.parmSets.end(), entityParms);
                world.parms = static_cast<std::uint32_t>(known - proc.parmSets.begin()) + 1U;

                if (known == proc.parmSets.end())
                {
                    proc.parmSets.push_back(entityParms);
                }
            }

            for (ProcVertex & vertex : world.vertices)
            {
                const Vec3f position = Rotate(axis, vertex.position);

                for (std::size_t component = 0; component < 3; ++component)
                {
                    vertex.position[component] = origin[component] + position[component];
                }

                vertex.normal = Rotate(axis, vertex.normal);
            }

            if (world.vertices.size() > kMaxSurfaceVertices)
            {
                error = "the model of entity " + entity.String("name") + " has a surface past 65,535 vertices";
                return false;
            }

            stats.drawnTriangles += world.indices.size() / 3;
            mask |= index < 32 ? 1U << index : 0U;
            target.surfaces.push_back(std::move(world));
        }

        if (target.surfaces.size() == before)
        {
            ++stats.drawnKept["surfaces"];
            continue;
        }

        ProcMergedEntity record = MergedEntity(entity, mask, false);
        record.drawn = true;
        record.area = static_cast<std::uint32_t>(home);
        proc.mergedEntities.push_back(record);
        ++stats.drawnEntities;
        stats.drawnClassEntities += classKeys ? 1U : 0U;
    }

    stats.parmSets = proc.parmSets.size();
    stats.mergedEntities = proc.mergedEntities.size();
    return true;
}

void MarkFoldedEntities(ProcFile & proc, const std::vector<MapEntity> & entities, const LightContext & context, StaticModelStats & stats)
{
    std::set<std::string> named;
    std::map<std::string, const MapEntity *> byName;

    for (const MapEntity & entity : entities)
    {
        AddNamedWords(entity, named);
        byName.emplace(Lower(entity.String("name")), &entity);
    }

    stats.foldedEntities = 0;
    stats.foldKept.clear();

    for (ProcMergedEntity & record : proc.mergedEntities)
    {
        record.folded = false;

        if (record.partial || record.drawn)
        {
            continue;
        }

        const std::string name = Lower(record.name);
        const auto found = byName.find(name);
        const char * reason = nullptr;

        if (found == byName.end())
        {
            reason = "unknown";
        }
        else if (named.count(name) != 0)
        {
            reason = "named";
        }
        else if (context.script.find("\"" + name + "\"") != std::string::npos)
        {
            // sys.getEntity("name") and the like; StaticModelRefusal has refused $name already.
            reason = "scripted";
        }
        else
        {
            for (const auto & pair : found->second->keys)
            {
                if (!FoldableKey(pair.first))
                {
                    reason = "keys";
                    break;
                }
            }
        }

        if (reason != nullptr)
        {
            ++stats.foldKept[reason];
            continue;
        }

        record.folded = true;
        ++stats.foldedEntities;
    }
}

std::string GeneratedModelName(const std::string & model)
{
    std::string name = Lower(model);

    for (char & character : name)
    {
        character = character == '\\' ? '/' : character;
    }

    const std::size_t dot = name.rfind('.');

    if (dot == std::string::npos || (name.compare(dot, std::string::npos, ".lwo") != 0 && name.compare(dot, std::string::npos, ".ase") != 0))
    {
        return std::string();
    }

    return "generated/rendermodels/" + name.substr(0, dot) + ".b" + name.substr(dot + 1);
}

bool CensusMeshModels(const ProcFile & proc, const std::vector<MapEntity> & entities, const LightContext & context,
                      const std::map<std::string, MaterialInfo> & materials, const ResourceReader & read, MeshModelStats & stats,
                      std::string & error)
{
    stats = MeshModelStats();
    stats.areaTriangles.assign(static_cast<std::size_t>(proc.areaCount), 0);
    std::map<std::string, ProcModel> models;
    std::set<std::string> missing;

    for (const MapEntity & entity : entities)
    {
        const std::string key = entity.String("model");
        const std::string name = GeneratedModelName(key);

        if (name.empty())
        {
            continue;
        }

        auto found = models.find(name);

        if (found == models.end())
        {
            if (missing.count(name) != 0)
            {
                ++stats.missing;
                continue;
            }

            std::vector<std::uint8_t> bytes;
            std::string readError;

            if (!read(name, bytes, readError))
            {
                if (!readError.empty())
                {
                    error = name + ": " + readError;
                    return false;
                }

                missing.insert(name);
                ++stats.missing;
                continue;
            }

            ProcModel model;

            if (!ParseBinaryModel(bytes, model, error))
            {
                error = name + ": " + error;
                return false;
            }

            if (Lower(model.name) != Lower(key))
            {
                error = name + " names itself " + model.name + ", not " + key;
                return false;
            }

            std::size_t triangles = 0;

            for (const ProcSurface & surface : model.surfaces)
            {
                triangles += surface.indices.size() / 3;
            }

            ++stats.models;
            stats.modelTriangles += triangles;
            stats.modelBytes += bytes.size();
            found = models.emplace(name, std::move(model)).first;
        }

        const ProcModel & model = found->second;
        MeshModelStats::Count placed;
        placed.entities = 1;

        for (const ProcSurface & surface : model.surfaces)
        {
            placed.triangles += surface.indices.size() / 3;
            placed.vertices += surface.vertices.size();
        }

        const std::string classname = Lower(entity.String("classname"));
        MeshModelStats::Count & byClass = stats.classes[classname];
        byClass.entities += 1;
        byClass.triangles += placed.triangles;
        byClass.vertices += placed.vertices;

        if (classname != "func_static")
        {
            continue;
        }

        if (const char * reason = StaticModelRefusal(entity, context))
        {
            MeshModelStats::Count & refused = stats.kept[reason];
            refused.entities += 1;
            refused.triangles += placed.triangles;
            refused.vertices += placed.vertices;
            continue;
        }

        stats.staticMeshes.entities += 1;
        stats.staticMeshes.triangles += placed.triangles;
        stats.staticMeshes.vertices += placed.vertices;

        if (placed.triangles > stats.largestTriangles)
        {
            stats.largestTriangles = placed.triangles;
            stats.largest = key;
        }

        // Where MergeStaticModels would put each triangle: the area holding its centroid, else a
        // corner, else the entity's origin.
        Vec3f origin = {};
        Axis axis = {};
        entity.Placement(origin, axis);
        const int originArea = PointInArea(proc, origin);

        for (const ProcSurface & surface : model.surfaces)
        {
            const std::size_t triangles = surface.indices.size() / 3;
            const auto material = materials.find(Lower(surface.material));

            if (material == materials.end())
            {
                stats.undeclaredTriangles += triangles;
            }
            else if (material->second.translucent)
            {
                stats.translucentTriangles += triangles;
            }

            if (SurfaceReadsEntityParms(entity, surface, materials))
            {
                stats.parmTriangles += triangles;
            }

            for (std::size_t first = 0; first + 2 < surface.indices.size(); first += 3)
            {
                Vec3f corners[3] = {};
                Vec3f centroid = {};

                for (std::size_t corner = 0; corner < 3; ++corner)
                {
                    const Vec3f local = Rotate(axis, surface.vertices[surface.indices[first + corner]].position);

                    for (std::size_t component = 0; component < 3; ++component)
                    {
                        corners[corner][component] = origin[component] + local[component];
                        centroid[component] += corners[corner][component] / 3.0f;
                    }
                }

                int area = PointInArea(proc, centroid);

                for (std::size_t corner = 0; corner < 3 && area < 0; ++corner)
                {
                    area = PointInArea(proc, corners[corner]);
                }

                area = area >= 0 ? area : originArea;

                if (area < 0)
                {
                    ++stats.solidTriangles;
                    continue;
                }

                ++stats.areaTriangles[static_cast<std::size_t>(area)];
            }
        }
    }

    return true;
}

} // namespace assets

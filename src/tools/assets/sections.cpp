// ================================================================================================
// File: sections.cpp
// Brief: Plan a map's sections from its area graph, cut at the job's doors, and its entities; and
// list each section's entities for its D3ME, cut its render world, and find the model files it may
// load.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/sections.h"

#include "assets/static_models.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace assets
{
namespace
{

using Vec3f = std::array<float, 3>;
using Axis = std::array<Vec3f, 3>;

// How far a collision polygon's or brush's bounds grow (x, y, z) before its areas are looked up
// (SectionCollision): the largest box that moves through a section, plus a unit. dmap fills some space
// the collision leaves open (clip brushes reach into it), and a box standing in an area can reach a
// polygon in that space as far away as the box is wide or tall. aas48's monster box is 48 x 48 x 82,
// the player's 32 x 32 x 74; a map with larger monsters needs more.
static constexpr float kCollisionAreaSlack[3] = { 49.0f, 49.0f, 83.0f };

// How far past its vertices the AAS tree's descent starts (SectionAas): areas of open air reach past
// the floor faces that hold the vertices.
static constexpr float kAasTreeSlack = 1024.0f;

// aasArea_t flags (aas/AASFile.h): an area the routing may enter.
static constexpr std::uint16_t kAreaReachableWalk = 1U << 6;
static constexpr std::uint16_t kAreaReachableFly = 1U << 7;

// The player's class when worldspawn names none (idGameLocal::SpawnPlayer).
static constexpr const char * kDefaultPlayerClass = "player_doommarine";

// The extensions of the model files that have collision models (idRenderModelStatic's formats).
static constexpr const char * kModelFileExtensions[] = { ".lwo", ".ase", ".ma", ".flt" };

// The boxes tried around an origin in solid space, by half extent: an origin a little inside a wall
// or the floor (a prop's, a light's) still lands in the area beside it. The wider box is tried only
// after the entity's links: it reaches through a wall into the next area, which may be another
// section's (an AI path point stored in solid).
static constexpr float kNearExtent = 16.0f;
static constexpr float kFarExtent = 48.0f;

// How far past an entry portal the player stands, tried in order: the door's thickness and the
// player's half width clear at the first.
static constexpr float kStartDistances[] = { 48.0f, 64.0f, 96.0f, 128.0f };
// Points above the feet that must lie in the fringe area too: the knees and the head.
static constexpr float kStartHeights[] = { 16.0f, 64.0f };

static std::string Lower(std::string text)
{
    for (char & character : text)
    {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }

    return text;
}

// The whitespace-separated words of a value, lowercase: the names an entity may look up.
static std::vector<std::string> Words(const std::string & value)
{
    std::vector<std::string> words;
    std::size_t at = 0;

    while (at < value.size())
    {
        while (at < value.size() && std::isspace(static_cast<unsigned char>(value[at])) != 0)
        {
            ++at;
        }

        std::size_t end = at;

        while (end < value.size() && std::isspace(static_cast<unsigned char>(value[end])) == 0)
        {
            ++end;
        }

        if (end > at)
        {
            words.push_back(Lower(value.substr(at, end - at)));
        }

        at = end;
    }

    return words;
}

static void InsertSorted(std::vector<std::size_t> & list, std::size_t value)
{
    const auto at = std::lower_bound(list.begin(), list.end(), value);

    if (at == list.end() || *at != value)
    {
        list.insert(at, value);
    }
}

struct Box
{
    Vec3f min = { std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
    Vec3f max = { -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
    bool valid = false;

    void Add(const Vec3f & point)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            min[axis] = std::min(min[axis], point[axis]);
            max[axis] = std::max(max[axis], point[axis]);
        }

        valid = true;
    }
};

// A local box placed by the entity's origin and axis: the world box of its eight corners.
static Box Place(const Box & local, const Vec3f & origin, const Axis & axis)
{
    Box world;

    for (unsigned corner = 0; corner < 8; ++corner)
    {
        const Vec3f point = { (corner & 1U) != 0 ? local.max[0] : local.min[0], (corner & 2U) != 0 ? local.max[1] : local.min[1],
                              (corner & 4U) != 0 ? local.max[2] : local.min[2] };
        Vec3f placed = origin;

        for (std::size_t component = 0; component < 3; ++component)
        {
            placed[component] += point[0] * axis[0][component] + point[1] * axis[1][component] + point[2] * axis[2][component];
        }

        world.Add(placed);
    }

    return world;
}

// The entity's model bounds in the world: its inline brush model in the proc, or its mesh model.
// False only for a malformed model ('error' set); 'box' stays invalid when nothing bounds it.
static bool ModelBox(const ProcFile & proc, const std::map<std::string, std::size_t> & inlineModels, const MapEntity & entity,
                     const ModelBoundsReader & readBounds, Box & box, std::string & error)
{
    box = Box();
    const std::string * const model = entity.Find("model");

    if (model == nullptr || model->empty())
    {
        return true;
    }

    Box local;
    const auto found = inlineModels.find(Lower(*model));

    if (found != inlineModels.end())
    {
        for (const ProcSurface & surface : proc.models[found->second].surfaces)
        {
            for (const ProcVertex & vertex : surface.vertices)
            {
                local.Add(vertex.position);
            }
        }
    }
    else if (!GeneratedModelName(*model).empty() && readBounds)
    {
        std::string readError;

        if (readBounds(*model, local.min, local.max, readError))
        {
            local.valid = true;
        }
        else if (!readError.empty())
        {
            error = *model + ": " + readError;
            return false;
        }
    }

    if (local.valid)
    {
        Vec3f origin = {};
        Axis axis = {};
        entity.Placement(origin, axis);
        box = Place(local, origin, axis);
    }

    return true;
}

// idRenderWorldLocal::FindPortal: the first portal whose winding's bounds intersect the box, touching
// included; -1 for none.
static int FindPortal(const ProcFile & proc, const Box & box)
{
    for (std::size_t index = 0; index < proc.portals.size(); ++index)
    {
        Box winding;

        for (const Vec3f & point : proc.portals[index].points)
        {
            winding.Add(point);
        }

        bool apart = !winding.valid;

        for (std::size_t axis = 0; axis < 3 && !apart; ++axis)
        {
            apart = winding.max[axis] < box.min[axis] || winding.min[axis] > box.max[axis];
        }

        if (!apart)
        {
            return static_cast<int>(index);
        }
    }

    return -1;
}

// The areas a box of half extent 'extent' around a point reaches.
static std::vector<int> NearAreas(const ProcFile & proc, const Vec3f & origin, float extent)
{
    return BoundsInAreas(proc, { origin[0] - extent, origin[1] - extent, origin[2] - extent }, { origin[0] + extent, origin[1] + extent, origin[2] + extent });
}

// The areas an entity's origin places it in: the origin's area, else the near box around it.
static std::vector<int> OriginAreas(const ProcFile & proc, const Vec3f & origin, SectionPlacement & placement)
{
    const int area = PointInArea(proc, origin);

    if (area >= 0)
    {
        placement = SectionPlacement::Origin;
        return { area };
    }

    std::vector<int> areas = NearAreas(proc, origin, kNearExtent);

    if (!areas.empty())
    {
        placement = SectionPlacement::Near;
    }

    return areas;
}

// A light's volume in the world, as idGameEdit::ParseSpawnArgsToRenderLight builds it: a projected
// light's frustum (its apex, far corners, start and end), else its radius around its centre.
static Box LightBox(const MapEntity & entity)
{
    Vec3f origin = {};
    Axis axis = {};
    entity.Placement(origin, axis);
    Box local;
    Vec3f target = {};

    if (entity.Vector("light_target", target))
    {
        Vec3f up = {};
        Vec3f right = {};
        Vec3f start = {};
        Vec3f end = {};
        entity.Vector("light_up", up);
        entity.Vector("light_right", right);
        local.Add({ 0.0f, 0.0f, 0.0f });

        for (unsigned corner = 0; corner < 4; ++corner)
        {
            const float u = (corner & 1U) != 0 ? 1.0f : -1.0f;
            const float r = (corner & 2U) != 0 ? 1.0f : -1.0f;
            local.Add({ target[0] + u * up[0] + r * right[0], target[1] + u * up[1] + r * right[1], target[2] + u * up[2] + r * right[2] });
        }

        if (entity.Vector("light_start", start))
        {
            local.Add(start);
        }

        if (entity.Vector("light_end", end))
        {
            local.Add(end);
        }
    }
    else
    {
        Vec3f radius = {};
        Vec3f centre = {};

        if (!entity.Vector("light_radius", radius))
        {
            const float size = entity.Float("light", 300.0f);
            radius = { size, size, size };
        }

        entity.Vector("light_center", centre);
        local.Add({ centre[0] - radius[0], centre[1] - radius[1], centre[2] - radius[2] });
        local.Add({ centre[0] + radius[0], centre[1] + radius[1], centre[2] + radius[2] });
    }

    return Place(local, origin, axis);
}

// Where a player entering through 'portal' stands: past it in 'area', the feet at the winding's lowest
// point, facing it. False when no distance puts the feet and the head in the area (or the portal
// lies flat).
static bool EntryStart(const ProcFile & proc, const ProcPortal & portal, int area, Vec3f & start, float & yaw)
{
    Vec3f centre = {};
    Vec3f normal = {};
    float bottom = std::numeric_limits<float>::max();
    const std::size_t count = portal.points.size();

    // The winding's normal by Newell's method.
    for (std::size_t index = 0; index < count; ++index)
    {
        const Vec3f & a = portal.points[index];
        const Vec3f & b = portal.points[(index + 1) % count];
        normal[0] += (a[1] - b[1]) * (a[2] + b[2]);
        normal[1] += (a[2] - b[2]) * (a[0] + b[0]);
        normal[2] += (a[0] - b[0]) * (a[1] + b[1]);

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            centre[axis] += a[axis] / static_cast<float>(count);
        }

        bottom = std::min(bottom, a[2]);
    }

    // Doors stand upright: the player steps across along the normal's horizontal part.
    const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1]);

    if (count < 3 || length < 1e-3f)
    {
        return false;
    }

    const float across[2] = { normal[0] / length, normal[1] / length };

    for (const float distance : kStartDistances)
    {
        for (const float side : { 1.0f, -1.0f })
        {
            const Vec3f feet = { centre[0] + side * distance * across[0], centre[1] + side * distance * across[1], bottom + 1.0f };
            bool inside = true;

            for (const float height : kStartHeights)
            {
                inside = inside && PointInArea(proc, { feet[0], feet[1], feet[2] + height }) == area;
            }

            if (inside)
            {
                // Whole degrees in [0, 360): the map's own angles are written so.
                start = feet;
                yaw = std::fmod(std::round(std::atan2(-side * across[1], -side * across[0]) * (180.0f / 3.14159265358979f)) + 360.0f, 360.0f);
                return true;
            }
        }
    }

    return false;
}

// A coordinate as the map's text spells numbers: no trailing zeros.
static std::string Number(float value)
{
    char text[32] = {};
    std::snprintf(text, sizeof(text), "%g", static_cast<double>(value));
    return text;
}

// ------------------------------------------------------------------------------------------------
// The map script: just enough of id's script syntax to find functions and the names in them.
// ------------------------------------------------------------------------------------------------

struct ScriptToken
{
    enum class Kind : std::uint8_t
    {
        Name,
        String,
        Entity,
        Punctuation
    };

    Kind kind = Kind::Punctuation;
    std::string text;
};

static bool IsNameCharacter(char character)
{
    return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

// Names, strings ("..." with backslash escapes), $entity names and single punctuation characters;
// comments and numbers dropped.
static std::vector<ScriptToken> TokenizeScript(std::string_view script)
{
    std::vector<ScriptToken> tokens;
    std::size_t at = 0;

    while (at < script.size())
    {
        const char character = script[at];

        if (std::isspace(static_cast<unsigned char>(character)) != 0)
        {
            ++at;
        }
        else if (script.compare(at, 2, "//") == 0)
        {
            while (at < script.size() && script[at] != '\n')
            {
                ++at;
            }
        }
        else if (script.compare(at, 2, "/*") == 0)
        {
            const std::size_t end = script.find("*/", at + 2);
            at = end == std::string_view::npos ? script.size() : end + 2;
        }
        else if (character == '"')
        {
            std::string text;
            ++at;

            while (at < script.size() && script[at] != '"')
            {
                if (script[at] == '\\' && at + 1 < script.size())
                {
                    ++at;
                }

                text += script[at++];
            }

            ++at;
            tokens.push_back({ ScriptToken::Kind::String, Lower(std::move(text)) });
        }
        else if (character == '$' || std::isalpha(static_cast<unsigned char>(character)) != 0 || character == '_')
        {
            const std::size_t start = character == '$' ? at + 1 : at;
            std::size_t end = start;

            while (end < script.size() && IsNameCharacter(script[end]))
            {
                ++end;
            }

            tokens.push_back({ character == '$' ? ScriptToken::Kind::Entity : ScriptToken::Kind::Name, Lower(std::string(script.substr(start, end - start))) });
            at = std::max(end, at + 1);
        }
        else if (std::isdigit(static_cast<unsigned char>(character)) != 0)
        {
            while (at < script.size() && (IsNameCharacter(script[at]) || script[at] == '.'))
            {
                ++at;
            }
        }
        else
        {
            tokens.push_back({ ScriptToken::Kind::Punctuation, std::string(1, character) });
            ++at;
        }
    }

    return tokens;
}

static bool IsPunctuation(const std::vector<ScriptToken> & tokens, std::size_t index, char character)
{
    return index < tokens.size() && tokens[index].kind == ScriptToken::Kind::Punctuation && tokens[index].text[0] == character;
}

struct ScriptFunction
{
    std::string name;
    std::set<std::string> names;
};

// Every function body (a name, its parameter list and a brace block, outside any other body), with the
// $names and strings in it; namespaces qualify the names.
static std::vector<ScriptFunction> ScriptFunctions(std::string_view script)
{
    const std::vector<ScriptToken> tokens = TokenizeScript(script);
    std::vector<ScriptFunction> functions;
    // Open namespaces, each with the brace depth its block closes at.
    std::vector<std::pair<std::string, int> > namespaces;
    int depth = 0;
    std::size_t at = 0;

    while (at < tokens.size())
    {
        const ScriptToken & token = tokens[at];

        if (token.kind == ScriptToken::Kind::Name && token.text == "namespace" && at + 2 < tokens.size() &&
            tokens[at + 1].kind == ScriptToken::Kind::Name && IsPunctuation(tokens, at + 2, '{'))
        {
            ++depth;
            namespaces.emplace_back(tokens[at + 1].text, depth);
            at += 3;
            continue;
        }

        if (IsPunctuation(tokens, at, '{'))
        {
            ++depth;
            ++at;
            continue;
        }

        if (IsPunctuation(tokens, at, '}'))
        {
            if (!namespaces.empty() && namespaces.back().second == depth)
            {
                namespaces.pop_back();
            }

            --depth;
            ++at;
            continue;
        }

        // A definition: name ( ... ) { body }, the name possibly 'type::method'.
        if (token.kind == ScriptToken::Kind::Name)
        {
            std::string name = token.text;
            std::size_t next = at + 1;

            while (IsPunctuation(tokens, next, ':') && IsPunctuation(tokens, next + 1, ':') && next + 2 < tokens.size() &&
                   tokens[next + 2].kind == ScriptToken::Kind::Name)
            {
                name += "::" + tokens[next + 2].text;
                next += 3;
            }

            if (IsPunctuation(tokens, next, '('))
            {
                std::size_t close = next + 1;

                while (close < tokens.size() && !IsPunctuation(tokens, close, ')') && !IsPunctuation(tokens, close, '{') &&
                       !IsPunctuation(tokens, close, ';'))
                {
                    ++close;
                }

                if (IsPunctuation(tokens, close, ')') && IsPunctuation(tokens, close + 1, '{'))
                {
                    ScriptFunction function;

                    for (const auto & [space, closes] : namespaces)
                    {
                        (void)closes;
                        function.name += space + "::";
                    }

                    function.name += name;
                    int body = 0;
                    std::size_t walk = close + 1;

                    do
                    {
                        if (IsPunctuation(tokens, walk, '{'))
                        {
                            ++body;
                        }
                        else if (IsPunctuation(tokens, walk, '}'))
                        {
                            --body;
                        }
                        else if (tokens[walk].kind == ScriptToken::Kind::Entity || tokens[walk].kind == ScriptToken::Kind::String)
                        {
                            function.names.insert(tokens[walk].text);
                        }

                        ++walk;
                    } while (walk < tokens.size() && body > 0);

                    functions.push_back(std::move(function));
                    at = walk;
                    continue;
                }
            }

            at = next;
            continue;
        }

        ++at;
    }

    return functions;
}

// A loop-free union of the area graph's components, without the cut portals.
static int Root(std::vector<int> & parents, int area)
{
    while (parents[static_cast<std::size_t>(area)] != area)
    {
        parents[static_cast<std::size_t>(area)] = parents[static_cast<std::size_t>(parents[static_cast<std::size_t>(area)])];
        area = parents[static_cast<std::size_t>(area)];
    }

    return area;
}

// The names of the entities a section spawns, lowercase.
static std::set<std::string> SectionNames(const std::vector<MapEntity> & entities, const SectionPlan & plan, std::size_t section)
{
    std::set<std::string> names;

    for (std::size_t index = 1; index < entities.size() && index < plan.entities.size(); ++index)
    {
        const std::vector<std::size_t> & sections = plan.entities[index].sections;

        if (std::binary_search(sections.begin(), sections.end(), section))
        {
            names.insert(Lower(entities[index].String("name")));
        }
    }

    return names;
}

// Copies a cut model's tree in preorder: each node's kept references renumbered, and a node whose
// children keep nothing made a leaf (traces find nothing below it either way).
struct NodeCopier
{
    const CollisionModel & model;
    const std::vector<bool> & keeps;
    const std::vector<std::int32_t> & polygonMap;
    const std::vector<std::int32_t> & brushMap;
    CollisionModel & output;

    std::int32_t Copy(std::size_t index)
    {
        const CollisionNode & source = model.nodes[index];
        const std::size_t at = output.nodes.size();
        output.nodes.emplace_back();
        output.nodes[at].planeDist = source.planeDist;

        for (const std::int32_t polygon : source.polygons)
        {
            if (polygonMap[static_cast<std::size_t>(polygon)] >= 0)
            {
                output.nodes[at].polygons.push_back(polygonMap[static_cast<std::size_t>(polygon)]);
            }
        }

        for (const std::int32_t brush : source.brushes)
        {
            if (brushMap[static_cast<std::size_t>(brush)] >= 0)
            {
                output.nodes[at].brushes.push_back(brushMap[static_cast<std::size_t>(brush)]);
            }
        }

        if (source.planeType != -1 && (keeps[static_cast<std::size_t>(source.children[0])] || keeps[static_cast<std::size_t>(source.children[1])]))
        {
            output.nodes[at].planeType = source.planeType;
            const std::int32_t first = Copy(static_cast<std::size_t>(source.children[0]));
            output.nodes[at].children[0] = first;
            const std::int32_t second = Copy(static_cast<std::size_t>(source.children[1]));
            output.nodes[at].children[1] = second;
        }

        return static_cast<std::int32_t>(at);
    }
};

// A collision model cut to the polygons and brushes whose bounds reach a kept area (SectionCollision).
static void CutCollisionModel(const CollisionModel & model, const ProcFile & proc, const std::vector<bool> & kept, CollisionModel & output)
{
    // Grown by kCollisionAreaSlack. One that reaches no area even so stays in every section.
    const auto Reaches = [&proc, &kept](const std::array<float, 6> & bounds)
    {
        const float * const slack = kCollisionAreaSlack;
        const std::vector<int> areas = BoundsInAreas(proc, { bounds[0] - slack[0], bounds[1] - slack[1], bounds[2] - slack[2] },
                                                     { bounds[3] + slack[0], bounds[4] + slack[1], bounds[5] + slack[2] });

        for (const int area : areas)
        {
            if (static_cast<std::size_t>(area) < kept.size() && kept[static_cast<std::size_t>(area)])
            {
                return true;
            }
        }

        return areas.empty();
    };

    std::vector<std::int32_t> polygonMap(model.polygons.size(), -1);
    std::vector<std::int32_t> brushMap(model.brushes.size(), -1);
    std::vector<std::int32_t> edgeMap(model.edges.size(), -1);
    std::vector<std::int32_t> vertexMap(model.vertices.size(), -1);
    std::vector<std::int32_t> materialMap(model.materials.size(), -1);
    std::vector<bool> edgeUsed(model.edges.size(), false);
    std::vector<bool> vertexUsed(model.vertices.size(), false);
    std::vector<bool> materialUsed(model.materials.size(), false);
    std::int32_t polygons = 0;
    std::int32_t brushes = 0;

    // The dummy edge 0 stays as it is.
    if (!edgeUsed.empty())
    {
        edgeUsed[0] = true;
    }

    for (std::size_t index = 0; index < model.polygons.size(); ++index)
    {
        const CollisionPolygon & polygon = model.polygons[index];

        if (Reaches(polygon.bounds))
        {
            polygonMap[index] = polygons++;
            materialUsed[static_cast<std::size_t>(polygon.material)] = true;

            for (const std::int32_t edge : polygon.edges)
            {
                edgeUsed[static_cast<std::size_t>(edge < 0 ? -edge : edge)] = true;
            }
        }
    }

    for (std::size_t index = 0; index < model.brushes.size(); ++index)
    {
        if (Reaches(model.brushes[index].bounds))
        {
            brushMap[index] = brushes++;
            materialUsed[static_cast<std::size_t>(model.brushes[index].material)] = true;
        }
    }

    for (std::size_t index = 1; index < model.edges.size(); ++index)
    {
        if (edgeUsed[index])
        {
            vertexUsed[static_cast<std::size_t>(model.edges[index].vertices[0])] = true;
            vertexUsed[static_cast<std::size_t>(model.edges[index].vertices[1])] = true;
        }
    }

    output = model;
    output.vertices.clear();
    output.edges.clear();
    output.materials.clear();
    output.polygons.clear();
    output.brushes.clear();
    output.nodes.clear();

    for (std::size_t index = 0; index < model.vertices.size(); ++index)
    {
        if (vertexUsed[index])
        {
            vertexMap[index] = static_cast<std::int32_t>(output.vertices.size());
            output.vertices.push_back(model.vertices[index]);
        }
    }

    for (std::size_t index = 0; index < model.edges.size(); ++index)
    {
        if (edgeUsed[index])
        {
            CollisionEdge edge = model.edges[index];

            if (index != 0)
            {
                edge.vertices = { vertexMap[static_cast<std::size_t>(edge.vertices[0])], vertexMap[static_cast<std::size_t>(edge.vertices[1])] };
            }

            edgeMap[index] = static_cast<std::int32_t>(output.edges.size());
            output.edges.push_back(edge);
        }
    }

    for (std::size_t index = 0; index < model.materials.size(); ++index)
    {
        if (materialUsed[index])
        {
            materialMap[index] = static_cast<std::int32_t>(output.materials.size());
            output.materials.push_back(model.materials[index]);
        }
    }

    for (std::size_t index = 0; index < model.polygons.size(); ++index)
    {
        if (polygonMap[index] >= 0)
        {
            CollisionPolygon polygon = model.polygons[index];
            polygon.material = materialMap[static_cast<std::size_t>(polygon.material)];

            for (std::int32_t & edge : polygon.edges)
            {
                edge = edge < 0 ? -edgeMap[static_cast<std::size_t>(-edge)] : edgeMap[static_cast<std::size_t>(edge)];
            }

            output.polygons.push_back(std::move(polygon));
        }
    }

    for (std::size_t index = 0; index < model.brushes.size(); ++index)
    {
        if (brushMap[index] >= 0)
        {
            CollisionBrush brush = model.brushes[index];
            brush.material = materialMap[static_cast<std::size_t>(brush.material)];
            output.brushes.push_back(std::move(brush));
        }
    }

    if (model.nodes.empty())
    {
        return;
    }

    // Whether a node's subtree keeps a reference: children follow their parent in preorder.
    std::vector<bool> keeps(model.nodes.size(), false);

    for (std::size_t index = model.nodes.size(); index-- > 0;)
    {
        const CollisionNode & node = model.nodes[index];
        bool any = node.planeType != -1 && (keeps[static_cast<std::size_t>(node.children[0])] || keeps[static_cast<std::size_t>(node.children[1])]);

        for (const std::int32_t polygon : node.polygons)
        {
            any = any || polygonMap[static_cast<std::size_t>(polygon)] >= 0;
        }

        for (const std::int32_t brush : node.brushes)
        {
            any = any || brushMap[static_cast<std::size_t>(brush)] >= 0;
        }

        keeps[index] = any;
    }

    NodeCopier copier{ model, keeps, polygonMap, brushMap, output };
    copier.Copy(0);
}

} // namespace

const char * SectionPlacementName(SectionPlacement placement)
{
    switch (placement)
    {
    case SectionPlacement::World:
        return "world";
    case SectionPlacement::Model:
        return "model";
    case SectionPlacement::Origin:
        return "origin";
    case SectionPlacement::Near:
        return "near";
    case SectionPlacement::Links:
        return "links";
    case SectionPlacement::Light:
        return "light";
    case SectionPlacement::None:
        break;
    }

    return "none";
}

const char * SectionReferenceKindName(SectionReferenceKind kind)
{
    switch (kind)
    {
    case SectionReferenceKind::Target:
        return "target";
    case SectionReferenceKind::Bind:
        return "bind";
    case SectionReferenceKind::Other:
        break;
    }

    return "other";
}

bool PlanSections(const ProcFile & proc, const std::vector<MapEntity> & entities, std::string_view script, const std::vector<std::string> & cuts,
                  const ModelBoundsReader & readBounds, const ClassModelTest & classHasModel, SectionPlan & plan, std::string & error)
{
    plan = SectionPlan();

    if (cuts.empty() || entities.empty() || proc.areaCount <= 0)
    {
        error = "a section plan needs cut doors, entities and areas";
        return false;
    }

    const std::size_t areaCount = static_cast<std::size_t>(proc.areaCount);
    std::map<std::string, std::size_t> names;
    std::map<std::string, std::size_t> inlineModels;

    for (std::size_t index = 0; index < entities.size(); ++index)
    {
        const std::string name = Lower(entities[index].String("name"));

        if (!name.empty())
        {
            names.emplace(name, index);
        }
    }

    for (std::size_t index = 0; index < proc.models.size(); ++index)
    {
        const std::string name = Lower(proc.models[index].name);

        if (name.rfind("_area", 0) != 0)
        {
            inlineModels.emplace(name, index);
        }
    }

    // Every entity's model bounds, once: the doors need them first, the placement after.
    std::vector<Box> boxes(entities.size());

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        if (!ModelBox(proc, inlineModels, entities[index], readBounds, boxes[index], error))
        {
            error = "entity " + entities[index].String("name") + ": " + error;
            return false;
        }
    }

    // The cut doors and their portals.
    std::set<std::string> seenDoors;
    std::set<std::size_t> cutPortals;

    for (const std::string & door : cuts)
    {
        const std::string key = Lower(door);

        if (key.empty() || !seenDoors.insert(key).second)
        {
            error = "cut door '" + door + "' is empty or repeated";
            return false;
        }

        SectionCut cut;
        cut.door = door;
        int portal = -1;

        for (std::size_t index = 1; index < entities.size(); ++index)
        {
            if (Lower(entities[index].String("team")) != key && Lower(entities[index].String("name")) != key)
            {
                continue;
            }

            if (!boxes[index].valid)
            {
                error = "cut door '" + door + "': entity " + entities[index].String("name") + " has no model bounds";
                return false;
            }

            const int found = FindPortal(proc, boxes[index]);

            if (found < 0 || (portal >= 0 && found != portal))
            {
                error = "cut door '" + door + "': entity " + entities[index].String("name") +
                        (found < 0 ? " closes no portal" : " closes another portal than its team");
                return false;
            }

            portal = found;
            cut.entities.push_back(index);
        }

        if (cut.entities.empty())
        {
            error = "cut door '" + door + "' names no entity or team";
            return false;
        }

        cut.portal = static_cast<std::size_t>(portal);

        if (!cutPortals.insert(cut.portal).second)
        {
            error = "cut door '" + door + "' closes a portal another cut door closes";
            return false;
        }

        cut.areas = { proc.portals[cut.portal].areas[0], proc.portals[cut.portal].areas[1] };
        plan.cuts.push_back(std::move(cut));
    }

    // The area graph's components without the cut portals.
    std::vector<int> parents(areaCount);

    for (std::size_t area = 0; area < areaCount; ++area)
    {
        parents[area] = static_cast<int>(area);
    }

    for (std::size_t index = 0; index < proc.portals.size(); ++index)
    {
        if (cutPortals.count(index) == 0)
        {
            const int first = Root(parents, proc.portals[index].areas[0]);
            const int second = Root(parents, proc.portals[index].areas[1]);
            parents[static_cast<std::size_t>(first)] = second;
        }
    }

    for (const SectionCut & cut : plan.cuts)
    {
        if (Root(parents, cut.areas[0]) == Root(parents, cut.areas[1]))
        {
            error = "cut door '" + cut.door + "': a loop of portals joins areas " + std::to_string(cut.areas[0]) + " and " +
                    std::to_string(cut.areas[1]) + ", so it splits nothing";
            return false;
        }
    }

    // The player start's component is section 0; the cuts reach the rest.
    int startArea = -1;

    for (std::size_t index = 1; index < entities.size() && startArea < 0; ++index)
    {
        Vec3f origin = {};

        if (Lower(entities[index].String("classname")) == "info_player_start" && entities[index].Vector("origin", origin))
        {
            SectionPlacement placement = SectionPlacement::None;
            const std::vector<int> areas = OriginAreas(proc, origin, placement);
            startArea = areas.empty() ? -1 : areas.front();
        }
    }

    if (startArea < 0)
    {
        error = "no info_player_start stands in an area";
        return false;
    }

    std::map<int, std::size_t> componentSection;
    std::vector<int> order = { Root(parents, startArea) };
    // The cut that reached each section.
    std::vector<std::size_t> entries = { SectionInfo::kNoEntry };
    componentSection.emplace(order.front(), 0);

    for (std::size_t section = 0; section < order.size(); ++section)
    {
        for (std::size_t index = 0; index < plan.cuts.size(); ++index)
        {
            SectionCut & cut = plan.cuts[index];
            const int sides[2] = { Root(parents, cut.areas[0]), Root(parents, cut.areas[1]) };

            for (int side = 0; side < 2; ++side)
            {
                if (sides[side] == order[section] && componentSection.count(sides[1 - side]) == 0)
                {
                    componentSection.emplace(sides[1 - side], order.size());
                    order.push_back(sides[1 - side]);
                    entries.push_back(index);
                }
            }
        }
    }

    plan.sections.resize(order.size());
    plan.areaSections.resize(areaCount);

    for (std::size_t area = 0; area < areaCount; ++area)
    {
        const auto found = componentSection.find(Root(parents, static_cast<int>(area)));

        if (found != componentSection.end())
        {
            plan.areaSections[area].push_back(found->second);
            plan.sections[found->second].areas.push_back(static_cast<int>(area));
        }
    }

    for (std::size_t index = 0; index < plan.cuts.size(); ++index)
    {
        SectionCut & cut = plan.cuts[index];

        if (plan.areaSections[static_cast<std::size_t>(cut.areas[0])].empty() || plan.areaSections[static_cast<std::size_t>(cut.areas[1])].empty())
        {
            error = "cut door '" + cut.door + "' is not reached from the player start";
            return false;
        }

        for (int side = 0; side < 2; ++side)
        {
            cut.sections[static_cast<std::size_t>(side)] = plan.areaSections[static_cast<std::size_t>(cut.areas[static_cast<std::size_t>(side)])].front();
        }

        for (int side = 0; side < 2; ++side)
        {
            SectionInfo & section = plan.sections[cut.sections[static_cast<std::size_t>(side)]];
            section.cuts.push_back(index);
            section.fringe.push_back(cut.areas[static_cast<std::size_t>(1 - side)]);
        }
    }

    for (SectionInfo & section : plan.sections)
    {
        std::sort(section.fringe.begin(), section.fringe.end());
        section.fringe.erase(std::unique(section.fringe.begin(), section.fringe.end()), section.fringe.end());
    }

    // Each later section's start, past its entry door in the fringe area the player comes from.
    for (std::size_t section = 1; section < plan.sections.size(); ++section)
    {
        SectionInfo & info = plan.sections[section];
        info.entry = entries[section];
        const SectionCut & cut = plan.cuts[info.entry];
        const int area = cut.sections[0] == section ? cut.areas[1] : cut.areas[0];

        if (!EntryStart(proc, proc.portals[cut.portal], area, info.start, info.yaw))
        {
            error = "cut door '" + cut.door + "': no standing point past it in area " + std::to_string(area);
            return false;
        }
    }

    // Each entity's areas and sections: its model's bounds, else its origin or the near box around it.
    plan.entities.resize(entities.size());
    plan.entities[0].placement = SectionPlacement::World;

    for (std::size_t section = 0; section < plan.sections.size(); ++section)
    {
        plan.entities[0].sections.push_back(section);
    }

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        EntitySections & placed = plan.entities[index];

        if (boxes[index].valid)
        {
            placed.areas = BoundsInAreas(proc, boxes[index].min, boxes[index].max);
            placed.placement = SectionPlacement::Model;
        }

        Vec3f origin = {};

        if (placed.areas.empty() && entities[index].Vector("origin", origin))
        {
            placed.areas = OriginAreas(proc, origin, placed.placement);
        }

        if (placed.areas.empty())
        {
            placed.placement = SectionPlacement::None;
        }

        for (const int area : placed.areas)
        {
            for (const std::size_t section : plan.areaSections[static_cast<std::size_t>(area)])
            {
                InsertSorted(placed.sections, section);
            }
        }
    }

    // A cut door stands in both of its sections.
    for (const SectionCut & cut : plan.cuts)
    {
        for (const std::size_t index : cut.entities)
        {
            InsertSorted(plan.entities[index].sections, cut.sections[0]);
            InsertSorted(plan.entities[index].sections, cut.sections[1]);
        }
    }

    // The references: every word of a value naming another entity.
    std::vector<SectionReference> references;
    std::vector<std::vector<std::size_t> > neighbours(entities.size());

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        for (const auto & [key, value] : entities[index].keys)
        {
            // GUI parms are text a screen shows (a location's string id may spell an entity's name).
            if (key == "name" || key.rfind("gui_parm", 0) == 0)
            {
                continue;
            }

            for (const std::string & word : Words(value))
            {
                const auto found = names.find(word);

                if (found == names.end() || found->second == index || found->second == 0)
                {
                    continue;
                }

                SectionReference reference;
                reference.from = index;
                reference.to = found->second;
                reference.key = key;
                reference.kind = key.rfind("target", 0) == 0 ? SectionReferenceKind::Target
                                 : key == "bind"            ? SectionReferenceKind::Bind
                                                            : SectionReferenceKind::Other;
                references.push_back(std::move(reference));
                InsertSorted(neighbours[index], found->second);
                InsertSorted(neighbours[found->second], index);
            }
        }
    }

    // Entities no area of a section placed take the sections of those they name and that name them,
    // until nothing changes (relays chain).
    std::vector<bool> linked(entities.size(), false);

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        linked[index] = plan.entities[index].sections.empty();
    }

    const auto TakeLinks = [&]()
    {
        for (bool changed = true; changed;)
        {
            changed = false;

            for (std::size_t index = 1; index < entities.size(); ++index)
            {
                if (!linked[index])
                {
                    continue;
                }

                EntitySections & placed = plan.entities[index];

                for (const std::size_t neighbour : neighbours[index])
                {
                    for (const std::size_t section : plan.entities[neighbour].sections)
                    {
                        const std::size_t before = placed.sections.size();
                        InsertSorted(placed.sections, section);
                        changed = changed || placed.sections.size() != before;
                    }
                }
            }
        }
    };

    TakeLinks();

    // What links leave out: the wider box around an origin, then a light's volume; then links again,
    // for entities linked only to those.
    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        EntitySections & placed = plan.entities[index];
        Vec3f origin = {};

        if (!placed.sections.empty() || !placed.areas.empty())
        {
            continue;
        }

        if (entities[index].Vector("origin", origin))
        {
            placed.areas = NearAreas(proc, origin, kFarExtent);
            placed.placement = SectionPlacement::Near;
        }

        if (placed.areas.empty() && Lower(entities[index].String("classname")) == "light")
        {
            const Box volume = LightBox(entities[index]);
            placed.areas = BoundsInAreas(proc, volume.min, volume.max);
            placed.placement = SectionPlacement::Light;
        }

        for (const int area : placed.areas)
        {
            for (const std::size_t section : plan.areaSections[static_cast<std::size_t>(area)])
            {
                InsertSorted(placed.sections, section);
            }
        }

        if (placed.areas.empty())
        {
            placed.placement = SectionPlacement::None;
        }

        linked[index] = placed.sections.empty();
    }

    TakeLinks();

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        EntitySections & placed = plan.entities[index];

        if (linked[index] && placed.areas.empty())
        {
            placed.placement = placed.sections.empty() ? SectionPlacement::None : SectionPlacement::Links;
        }

        // A detached area joins the sections of the entities standing in it.
        for (const int area : placed.areas)
        {
            std::vector<std::size_t> & sections = plan.areaSections[static_cast<std::size_t>(area)];

            if (linked[index])
            {
                for (const std::size_t section : placed.sections)
                {
                    InsertSorted(sections, section);
                }
            }
        }
    }

    // A model-less entity named in an Other value spawns in the naming entity's sections too, and what
    // a carried entity names without a model is carried with it (a camera's aim point).
    std::vector<bool> modelLess(entities.size(), false);
    std::vector<std::vector<std::size_t> > outgoing(entities.size());

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        const std::string * const model = entities[index].Find("model");
        modelLess[index] = (model == nullptr || model->empty()) && classHasModel && !classHasModel(entities[index].String("classname"));
    }

    for (std::size_t index = 0; index < references.size(); ++index)
    {
        outgoing[references[index].from].push_back(index);
    }

    std::vector<std::pair<std::size_t, std::size_t> > carry;
    const auto Carry = [&plan, &carry](std::size_t entity, std::size_t section)
    {
        EntitySections & placed = plan.entities[entity];

        if (!std::binary_search(placed.sections.begin(), placed.sections.end(), section))
        {
            InsertSorted(placed.sections, section);
            InsertSorted(placed.carried, section);
            carry.emplace_back(entity, section);
        }
    };

    for (const SectionReference & reference : references)
    {
        if (reference.kind == SectionReferenceKind::Other && modelLess[reference.to])
        {
            for (const std::size_t section : plan.entities[reference.from].sections)
            {
                Carry(reference.to, section);
            }
        }
    }

    while (!carry.empty())
    {
        const auto [entity, section] = carry.back();
        carry.pop_back();

        for (const std::size_t index : outgoing[entity])
        {
            if (modelLess[references[index].to])
            {
                Carry(references[index].to, section);
            }
        }
    }

    for (SectionReference & reference : references)
    {
        const std::vector<std::size_t> & to = plan.entities[reference.to].sections;

        for (const std::size_t section : plan.entities[reference.from].sections)
        {
            if (!std::binary_search(to.begin(), to.end(), section))
            {
                reference.missing.push_back(section);
            }
        }

        if (!reference.missing.empty())
        {
            plan.crossings.push_back(std::move(reference));
        }
    }

    // The script's functions, the entities they name and the entities that call them.
    std::map<std::string, std::vector<std::size_t> > callers;

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        for (const auto & [key, value] : entities[index].keys)
        {
            for (const std::string & word : Words(value))
            {
                if (word.find("::") != std::string::npos || key.rfind("call", 0) == 0)
                {
                    InsertSorted(callers[word], index);
                }
            }
        }
    }

    for (const ScriptFunction & function : ScriptFunctions(script))
    {
        SectionScriptFunction entry;
        entry.name = function.name;

        for (const std::string & name : function.names)
        {
            const auto found = names.find(name);

            if (found != names.end() && found->second != 0)
            {
                InsertSorted(entry.named, found->second);

                for (const std::size_t section : plan.entities[found->second].sections)
                {
                    InsertSorted(entry.sections, section);
                }
            }
        }

        if (entry.named.empty())
        {
            continue;
        }

        // Called by its qualified name, or by the name alone from a 'call' key.
        const std::size_t separator = entry.name.rfind("::");
        const std::string shortName = separator == std::string::npos ? entry.name : entry.name.substr(separator + 2);

        for (const std::string & spelling : { entry.name, shortName })
        {
            const auto found = callers.find(spelling);

            if (found != callers.end())
            {
                for (const std::size_t caller : found->second)
                {
                    InsertSorted(entry.callers, caller);
                }
            }
        }

        plan.functions.push_back(std::move(entry));
    }

    plan.unspawned = UnspawnedLights(entities, script);
    return true;
}

std::vector<bool> UnspawnedLights(const std::vector<MapEntity> & entities, std::string_view script)
{
    // Every word of every value but a name, and the script's strings and $names.
    std::set<std::string> named;

    for (const MapEntity & entity : entities)
    {
        for (const auto & [key, value] : entity.keys)
        {
            if (key != "name")
            {
                for (std::string & word : Words(value))
                {
                    named.insert(std::move(word));
                }
            }
        }
    }

    for (const ScriptToken & token : TokenizeScript(script))
    {
        if (token.kind == ScriptToken::Kind::String || token.kind == ScriptToken::Kind::Entity)
        {
            named.insert(token.text);
        }
    }

    std::vector<bool> unspawned(entities.size(), false);

    for (std::size_t index = 1; index < entities.size(); ++index)
    {
        const MapEntity & entity = entities[index];
        bool keep = Lower(entity.String("classname")) != "light" || !entity.String("model").empty() ||
                    named.count(Lower(entity.String("name"))) != 0;

        for (const auto & [key, value] : entity.keys)
        {
            (void)value;
            keep = keep || key.rfind("s_", 0) == 0 || key.rfind("snd_", 0) == 0;
        }

        unspawned[index] = !keep;
    }

    return unspawned;
}

std::vector<MapEntity> SectionEntities(const std::vector<MapEntity> & entities, const SectionPlan & plan, std::size_t section)
{
    std::vector<MapEntity> output;

    for (std::size_t index = 0; index < entities.size() && index < plan.entities.size(); ++index)
    {
        const std::vector<std::size_t> & sections = plan.entities[index].sections;

        if (index != 0 && (!std::binary_search(sections.begin(), sections.end(), section) ||
                           (index < plan.unspawned.size() && plan.unspawned[index])))
        {
            continue;
        }

        if (section > 0 && Lower(entities[index].String("classname")) == "info_player_start")
        {
            continue;
        }

        output.push_back(entities[index]);
    }

    if (section > 0 && section < plan.sections.size())
    {
        const SectionInfo & info = plan.sections[section];
        MapEntity start;
        start.written = { { "classname", "info_player_start" },
                          { "name", kSectionStartName },
                          { "origin", Number(info.start[0]) + " " + Number(info.start[1]) + " " + Number(info.start[2]) },
                          { "angle", Number(info.yaw) } };
        start.keys = start.written;
        output.push_back(std::move(start));
    }

    return output;
}

std::set<std::string> SectionModelFiles(const std::vector<MapEntity> & entities, const SectionPlan & plan, const EntityDefs & defs,
                                        std::string_view script, std::size_t section)
{
    std::set<std::string> models;
    std::set<std::string> followed;
    std::vector<std::map<std::string, std::string> > work;

    // An entityDef's keys, once each.
    const auto Follow = [&defs, &followed, &work](const std::string & className)
    {
        if (defs.count(className) != 0 && followed.insert(className).second)
        {
            std::map<std::string, std::string> keys;
            CollectEntityDefKeys(defs, className, keys);
            work.push_back(std::move(keys));
        }
    };

    for (std::size_t index = 0; index < entities.size() && index < plan.entities.size(); ++index)
    {
        const std::vector<std::size_t> & sections = plan.entities[index].sections;

        if (index != 0 && !std::binary_search(sections.begin(), sections.end(), section))
        {
            continue;
        }

        std::map<std::string, std::string> keys(entities[index].keys.begin(), entities[index].keys.end());
        CollectEntityDefKeys(defs, entities[index].String("classname"), keys);
        work.push_back(std::move(keys));
    }

    Follow(Lower(entities.empty() ? std::string(kDefaultPlayerClass) : entities[0].String("def_player", kDefaultPlayerClass)));

    for (const ScriptToken & token : TokenizeScript(script))
    {
        if (token.kind == ScriptToken::Kind::String)
        {
            Follow(token.text);
        }
    }

    while (!work.empty())
    {
        const std::map<std::string, std::string> keys = std::move(work.back());
        work.pop_back();

        for (const auto & [key, value] : keys)
        {
            (void)key;

            for (std::string word : Words(value))
            {
                std::replace(word.begin(), word.end(), '\\', '/');

                for (const char * extension : kModelFileExtensions)
                {
                    const std::size_t length = std::char_traits<char>::length(extension);

                    if (word.size() > length && word.compare(word.size() - length, length, extension) == 0)
                    {
                        models.insert(word);
                    }
                }

                Follow(word);
            }
        }
    }

    return models;
}

bool SectionAreas(const World & world, const std::vector<MapEntity> & entities, const SectionPlan & plan, std::size_t section, std::vector<bool> & areas,
                  std::string & error)
{
    areas.assign(world.areas.size(), false);

    if (section >= plan.sections.size() || plan.areaSections.size() != world.areas.size() || plan.entities.size() != entities.size())
    {
        error = "the section plan is another map's";
        return false;
    }

    for (std::size_t area = 0; area < world.areas.size(); ++area)
    {
        areas[area] = std::binary_search(plan.areaSections[area].begin(), plan.areaSections[area].end(), section);
    }

    for (const int area : plan.sections[section].fringe)
    {
        if (area >= 0 && static_cast<std::size_t>(area) < areas.size())
        {
            areas[static_cast<std::size_t>(area)] = true;
        }
    }

    const std::set<std::string> names = SectionNames(entities, plan, section);

    for (const ProcMergedEntity & entity : world.entities)
    {
        if (entity.drawn && names.count(Lower(entity.name)) != 0)
        {
            if (entity.area >= areas.size())
            {
                error = "entity " + entity.name + " is drawn in an area the world lacks";
                return false;
            }

            areas[entity.area] = true;
        }
    }

    return true;
}

bool SectionCollision(const CollisionFile & file, const ProcFile & proc, const std::vector<MapEntity> & entities, const SectionPlan & plan,
                      std::size_t section, const std::vector<bool> & areas, CollisionFile & output, std::string & error)
{
    output = CollisionFile();

    if (file.models.empty() || Lower(file.models[0].name) != "worldmap" || areas.size() != static_cast<std::size_t>(proc.areaCount) ||
        section >= plan.sections.size() || plan.entities.size() != entities.size())
    {
        error = "the collision file or the plan is another map's (no world model first, or other areas)";
        return false;
    }

    // An inline brush model is named by its entity's model key; any word of the section's values counts.
    std::set<std::string> words;

    for (std::size_t index = 0; index < entities.size(); ++index)
    {
        const std::vector<std::size_t> & sections = plan.entities[index].sections;

        if (index == 0 || std::binary_search(sections.begin(), sections.end(), section))
        {
            for (const auto & [key, value] : entities[index].keys)
            {
                (void)key;

                for (const std::string & word : Words(value))
                {
                    words.insert(word);
                }
            }
        }
    }

    output.mapName = file.mapName;
    output.crc = file.crc;
    output.fileId = file.fileId;
    output.fileVersion = file.fileVersion;
    output.models.emplace_back();
    CutCollisionModel(file.models[0], proc, areas, output.models.back());

    for (std::size_t index = 1; index < file.models.size(); ++index)
    {
        if (words.count(Lower(file.models[index].name)) != 0)
        {
            output.models.push_back(file.models[index]);
        }
    }

    return true;
}

bool SectionAas(const AasFile & file, const ProcFile & proc, const std::vector<bool> & areas, AasFile & output, std::size_t & kept,
                std::string & error)
{
    output = AasFile();
    kept = 0;

    if (areas.size() != static_cast<std::size_t>(proc.areaCount) || file.settings.boundingBoxCount == 0 || file.edges.empty() || file.faces.empty())
    {
        error = "the AAS file or the areas are another map's";
        return false;
    }

    namespace aas = ps2::game::aas;
    const float * const box = file.settings.boundingBoxes[0];
    std::vector<bool> keep(file.areas.size(), true);

    // Each area's box from the AAS tree: an area is a leaf, so descending with a box cut at each axial
    // plane bounds it (a slanted plane passes the box to both sides, which only grows it). Only floor
    // faces keep their edges in an AAS file, so faces bound no area that has none. The tree starts
    // from the vertices' bounds grown by kAasTreeSlack.
    Box world;

    for (const aas::Vertex & vertex : file.vertices)
    {
        world.Add({ vertex.x, vertex.y, vertex.z });
    }

    std::vector<Box> boxes(file.areas.size());
    std::vector<std::pair<std::int32_t, Box> > work;

    if (world.valid && file.nodes.size() > 1)
    {
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            world.min[axis] -= kAasTreeSlack;
            world.max[axis] += kAasTreeSlack;
        }

        work.emplace_back(1, world);
    }

    while (!work.empty())
    {
        const auto [node, region] = work.back();
        work.pop_back();

        if (node < 0)
        {
            Box & leaf = boxes[static_cast<std::size_t>(-node)];
            leaf.Add(region.min);
            leaf.Add(region.max);
            continue;
        }

        if (node == 0 || static_cast<std::size_t>(node) >= file.nodes.size())
        {
            continue;
        }

        const aas::Node & record = file.nodes[static_cast<std::size_t>(node)];
        const aas::Plane & plane = file.planes[record.planeNum];
        const float normal[3] = { plane.a, plane.b, plane.c };
        std::size_t axial = 3;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            axial = std::fabs(normal[axis]) > 0.9999f ? axis : axial;
        }

        // The front child takes the plane's positive side (idAASFileLocal::PointAreaNum), both keeping the plane itself.
        if (axial < 3)
        {
            const float cut = -plane.d / normal[axial];
            Box front = region;
            Box back = region;
            (normal[axial] > 0.0f ? front.min : front.max)[axial] = cut;
            (normal[axial] > 0.0f ? back.max : back.min)[axial] = cut;

            if (front.min[axial] <= front.max[axial])
            {
                work.emplace_back(record.children[0], front);
            }

            if (back.min[axial] <= back.max[axial])
            {
                work.emplace_back(record.children[1], back);
            }

            continue;
        }

        float centre = plane.d;
        float radius = 0.0f;

        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            centre += normal[axis] * (region.min[axis] + region.max[axis]) * 0.5f;
            radius += std::fabs(normal[axis]) * (region.max[axis] - region.min[axis]) * 0.5f;
        }

        if (centre + radius >= 0.0f)
        {
            work.emplace_back(record.children[0], region);
        }

        if (centre - radius <= 0.0f)
        {
            work.emplace_back(record.children[1], region);
        }
    }

    // An area the tree never reaches, or whose box reaches no render area, stays.
    for (std::size_t index = 1; index < file.areas.size(); ++index)
    {
        const Box & bounds = boxes[index];

        if (!bounds.valid)
        {
            continue;
        }

        const std::vector<int> reached = BoundsInAreas(proc, { bounds.min[0] + box[0] - 1.0f, bounds.min[1] + box[1] - 1.0f, bounds.min[2] + box[2] - 1.0f },
                                                       { bounds.max[0] + box[3] + 1.0f, bounds.max[1] + box[4] + 1.0f, bounds.max[2] + box[5] + 1.0f });
        bool any = reached.empty();

        for (const int renderArea : reached)
        {
            any = any || areas[static_cast<std::size_t>(renderArea)];
        }

        keep[index] = any;
    }

    output = file;
    output.edgeIndex.clear();
    output.faces.clear();
    output.faceIndex.clear();
    output.reaches.clear();
    output.pairs.clear();

    // The kept areas' reachabilities into kept areas, with their pairs.
    std::size_t reach = 0;
    std::size_t pair = 0;

    for (std::size_t index = 0; index < file.areas.size(); ++index)
    {
        aas::Area & area = output.areas[index];
        std::uint32_t count = 0;

        for (std::uint32_t local = 0; local < file.areas[index].reachCount; ++local, ++reach)
        {
            const aas::Reach & record = file.reaches[reach];

            if (keep[index] && keep[static_cast<std::size_t>(record.toAreaNum)])
            {
                output.reaches.push_back(record);
                output.pairs.insert(output.pairs.end(), file.pairs.begin() + static_cast<std::ptrdiff_t>(pair),
                                    file.pairs.begin() + static_cast<std::ptrdiff_t>(pair + record.pairCount));
                ++count;
            }

            pair += record.pairCount;
        }

        area.reachCount = count;
        kept += keep[index] ? 1U : 0U;

        if (!keep[index])
        {
            area.numFaces = 0;
            area.firstFace = 0;
            area.flags = static_cast<std::uint16_t>(area.flags & ~(kAreaReachableWalk | kAreaReachableFly));
        }
    }

    // The faces kept areas name, the edges those faces and the kept reachabilities cross, their
    // vertices; entry 0 of each stays the dummy it is.
    std::vector<std::int32_t> faceMap(file.faces.size(), -1);
    std::vector<std::int32_t> edgeMap(file.edges.size(), -1);
    std::vector<std::int32_t> vertexMap(file.vertices.size(), -1);
    std::vector<bool> edgeUsed(file.edges.size(), false);
    std::vector<bool> vertexUsed(file.vertices.size(), false);
    faceMap[0] = 0;
    output.faces.push_back(file.faces[0]);
    edgeUsed[0] = true;

    for (std::size_t index = 0; index < file.areas.size(); ++index)
    {
        if (!keep[index])
        {
            continue;
        }

        const aas::Area & area = file.areas[index];

        for (std::int32_t entry = area.firstFace; entry < area.firstFace + area.numFaces; ++entry)
        {
            const std::size_t face = static_cast<std::size_t>(std::abs(file.faceIndex[static_cast<std::size_t>(entry)]));

            if (faceMap[face] < 0)
            {
                faceMap[face] = static_cast<std::int32_t>(output.faces.size());
                output.faces.push_back(file.faces[face]);

                for (std::int32_t edge = file.faces[face].firstEdge; edge < file.faces[face].firstEdge + file.faces[face].numEdges; ++edge)
                {
                    edgeUsed[static_cast<std::size_t>(std::abs(file.edgeIndex[static_cast<std::size_t>(edge)]))] = true;
                }
            }
        }
    }

    for (const aas::Reach & record : output.reaches)
    {
        edgeUsed[static_cast<std::size_t>(std::abs(record.edgeNum))] = true;
    }

    for (std::size_t index = 1; index < file.edges.size(); ++index)
    {
        if (edgeUsed[index])
        {
            vertexUsed[static_cast<std::size_t>(file.edges[index].vertexNum[0])] = true;
            vertexUsed[static_cast<std::size_t>(file.edges[index].vertexNum[1])] = true;
        }
    }

    output.vertices.clear();

    for (std::size_t index = 0; index < file.vertices.size(); ++index)
    {
        if (vertexUsed[index])
        {
            vertexMap[index] = static_cast<std::int32_t>(output.vertices.size());
            output.vertices.push_back(file.vertices[index]);
        }
    }

    output.edges.clear();

    for (std::size_t index = 0; index < file.edges.size(); ++index)
    {
        if (edgeUsed[index])
        {
            aas::Edge edge = file.edges[index];

            if (index != 0)
            {
                edge.vertexNum[0] = vertexMap[static_cast<std::size_t>(edge.vertexNum[0])];
                edge.vertexNum[1] = vertexMap[static_cast<std::size_t>(edge.vertexNum[1])];
            }

            edgeMap[index] = static_cast<std::int32_t>(output.edges.size());
            output.edges.push_back(edge);
        }
    }

    const auto Remapped = [](const std::vector<std::int32_t> & map, std::int32_t entry)
    {
        return entry < 0 ? -map[static_cast<std::size_t>(-entry)] : map[static_cast<std::size_t>(entry)];
    };

    // Each kept face's edges, in the new face order.
    for (std::size_t index = 1; index < output.faces.size(); ++index)
    {
        aas::Face & face = output.faces[index];
        const std::int32_t first = static_cast<std::int32_t>(output.edgeIndex.size());

        for (std::int32_t edge = face.firstEdge; edge < face.firstEdge + face.numEdges; ++edge)
        {
            output.edgeIndex.push_back(Remapped(edgeMap, file.edgeIndex[static_cast<std::size_t>(edge)]));
        }

        face.firstEdge = first;
    }

    for (std::size_t index = 0; index < file.areas.size(); ++index)
    {
        aas::Area & area = output.areas[index];
        const std::int32_t first = static_cast<std::int32_t>(output.faceIndex.size());

        for (std::int32_t entry = area.firstFace; entry < area.firstFace + area.numFaces; ++entry)
        {
            output.faceIndex.push_back(Remapped(faceMap, file.faceIndex[static_cast<std::size_t>(entry)]));
        }

        area.firstFace = keep[index] ? first : 0;
    }

    for (aas::Reach & record : output.reaches)
    {
        record.edgeNum = Remapped(edgeMap, record.edgeNum);
    }

    return true;
}

bool SectionWorld(const World & world, const std::vector<MapEntity> & entities, const SectionPlan & plan, std::size_t section, World & output,
                  std::string & error)
{
    output = World();
    std::vector<bool> kept;

    if (!SectionAreas(world, entities, plan, section, kept, error))
    {
        return false;
    }

    const std::set<std::string> names = SectionNames(entities, plan, section);
    std::vector<const ProcMergedEntity *> records;

    for (const ProcMergedEntity & entity : world.entities)
    {
        if (names.count(Lower(entity.name)) != 0)
        {
            records.push_back(&entity);
        }
    }

    output = world;
    output.surfaces.clear();
    output.mirrorPositions.clear();
    output.mirrorIndices.clear();
    output.entities.clear();

    for (std::size_t area = 0; area < world.areas.size(); ++area)
    {
        const WorldArea & source = world.areas[area];
        WorldArea & target = output.areas[area];
        target.firstSurface = static_cast<std::uint32_t>(output.surfaces.size());
        target.surfaceCount = kept[area] ? source.surfaceCount : 0U;

        for (std::uint32_t index = 0; index < target.surfaceCount; ++index)
        {
            WorldSurface surface = world.surfaces[source.firstSurface + index];
            const auto positions = world.mirrorPositions.begin() + static_cast<std::ptrdiff_t>(surface.firstVertex);
            const auto indices = world.mirrorIndices.begin() + static_cast<std::ptrdiff_t>(surface.firstIndex);

            // Mirror indices count from their surface's first vertex: they move with it unchanged.
            surface.firstVertex = static_cast<std::uint32_t>(output.mirrorPositions.size());
            surface.firstIndex = static_cast<std::uint32_t>(output.mirrorIndices.size());
            output.mirrorPositions.insert(output.mirrorPositions.end(), positions, positions + static_cast<std::ptrdiff_t>(surface.vertexCount));
            output.mirrorIndices.insert(output.mirrorIndices.end(), indices, indices + static_cast<std::ptrdiff_t>(surface.indexCount));
            output.surfaces.push_back(surface);
        }
    }

    for (const ProcMergedEntity * entity : records)
    {
        ProcMergedEntity record = *entity;

        if (record.drawn)
        {
            record.firstSurface = record.firstSurface - world.areas[record.area].firstSurface + output.areas[record.area].firstSurface;
        }

        output.entities.push_back(std::move(record));
    }

    return true;
}

} // namespace assets

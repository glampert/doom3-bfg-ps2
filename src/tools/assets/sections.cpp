// ================================================================================================
// File: sections.cpp
// Brief: Plan a map's sections from its area graph, cut at the job's doors, and its entities.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/sections.h"

#include "assets/static_models.h"

#include <algorithm>
#include <cctype>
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

// The boxes tried around an origin in solid space, by half extent: an origin a little inside a wall
// or the floor (a prop's, a light's) still lands in the area beside it.
static constexpr float kNearExtents[] = { 16.0f, 48.0f };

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

// The areas an entity's origin places it in: the origin's area, else a box around it.
static std::vector<int> OriginAreas(const ProcFile & proc, const Vec3f & origin, SectionPlacement & placement)
{
    const int area = PointInArea(proc, origin);

    if (area >= 0)
    {
        placement = SectionPlacement::Origin;
        return { area };
    }

    for (const float extent : kNearExtents)
    {
        std::vector<int> areas =
            BoundsInAreas(proc, { origin[0] - extent, origin[1] - extent, origin[2] - extent }, { origin[0] + extent, origin[1] + extent, origin[2] + extent });

        if (!areas.empty())
        {
            placement = SectionPlacement::Near;
            return areas;
        }
    }

    return {};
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
                  const ModelBoundsReader & readBounds, SectionPlan & plan, std::string & error)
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

    // Each entity's areas and sections: its model's bounds, else its origin.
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
            if (key == "name")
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

    return true;
}

} // namespace assets

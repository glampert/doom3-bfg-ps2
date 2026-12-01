// ================================================================================================
// File: sections.h
// Brief: Plan a map's sections: a map too large for the PS2's heap is played a section at a time,
// the sections meeting at doors the world job names. The plan holds each section's areas, the fringe
// past each of its cut doors, the sections every entity spawns in, and every reference that crosses
// a cut: targets the game queues until their section loads, binds and other names it cannot, and the
// map script's names. The section cooks (entities, render world, collision, AAS) build on it.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/map_entities.h"
#include "assets/proc.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace assets
{

// A mesh model's bounds in its own space, for a model key naming a .lwo or .ase ("models/x/y.lwo"):
// false with 'error' empty when no container holds it, false with 'error' set when it is malformed.
using ModelBoundsReader =
    std::function<bool(const std::string & model, std::array<float, 3> & min, std::array<float, 3> & max, std::string & error)>;

// How an entity was placed.
enum class SectionPlacement : std::uint8_t
{
    // Worldspawn: every section.
    World,
    // Its model's bounds (an inline brush model of the proc, or a mesh model) reach these areas.
    Model,
    // Its origin lies in an area.
    Origin,
    // A box around its origin reaches these areas (an origin a little inside a wall or the floor).
    Near,
    // No area of a section: it takes the sections of the entities it names and that name it.
    Links,
    // Nothing places it.
    None
};

// A door the job cuts at, and the portal it closes (idRenderWorld::FindPortal on its bounds).
struct SectionCut
{
    // As the job names it: a door team, or an entity's name.
    std::string door;
    // The door's entities (every member of the team), in map order.
    std::vector<std::size_t> entities;
    std::size_t portal = 0;
    // The portal's areas, and the section on each side.
    std::array<int, 2> areas = {};
    std::array<std::size_t, 2> sections = {};
};

struct SectionInfo
{
    // Ascending.
    std::vector<int> areas;
    // The area past each of its cut doors, ascending: the player stands there while the next section
    // loads, so the section keeps its collision, but none of its entities.
    std::vector<int> fringe;
    // Its cut doors (indexes into SectionPlan::cuts), in job order.
    std::vector<std::size_t> cuts;
};

struct EntitySections
{
    // Ascending; empty when nothing places the entity.
    std::vector<std::size_t> sections;
    // The areas that placed it (none for World, Links and None).
    std::vector<int> areas;
    SectionPlacement placement = SectionPlacement::None;
};

enum class SectionReferenceKind : std::uint8_t
{
    // A target* key: the game queues the activation until the target's section loads.
    Target,
    // bind: the master must spawn with the entity.
    Bind,
    // Any other value naming an entity (a path, a buddy, a light target, ...).
    Other
};

// An entity naming another in one of its values, where the named one does not spawn in every section
// the naming one does.
struct SectionReference
{
    std::size_t from = 0;
    std::size_t to = 0;
    // As the entity spells it, lowercase.
    std::string key;
    SectionReferenceKind kind = SectionReferenceKind::Other;
    // The sections 'from' spawns in that 'to' does not.
    std::vector<std::size_t> missing;
};

// A map script function that names entities ($name, or a string equal to an entity's name).
struct SectionScriptFunction
{
    // Namespace-qualified: "map_marscity1::main".
    std::string name;
    // The entities it names, ascending, and the sections they spawn in.
    std::vector<std::size_t> named;
    std::vector<std::size_t> sections;
    // The entities whose values name the function (a 'call' key, a trigger's script), ascending.
    std::vector<std::size_t> callers;
};

struct SectionPlan
{
    std::vector<SectionCut> cuts;
    // The section holding the player start first, then the others in the order the cuts reach them
    // (breadth first, each section's cuts in job order).
    std::vector<SectionInfo> sections;
    // Per area: the sections it belongs to. One for an area a portal path joins to a section;
    // detached areas (no portal path to one, as a cinematic's closed set) take the sections of the
    // entities standing in them, or none.
    std::vector<std::vector<std::size_t> > areaSections;
    // Per map entity.
    std::vector<EntitySections> entities;
    // References that cross a cut, in map order.
    std::vector<SectionReference> crossings;
    // Every script function that names an entity, in script order.
    std::vector<SectionScriptFunction> functions;
};

// Plans the sections 'cuts' (door teams or entity names, at least one) make of the map: each door's
// entities need bounds (a mesh model through 'readBounds', or an inline model of 'proc'), must find
// the same portal, and must split the area graph there; no two doors may close one portal. 'script'
// is the map's script text (may be empty).
bool PlanSections(const ProcFile & proc, const std::vector<MapEntity> & entities, std::string_view script, const std::vector<std::string> & cuts,
                  const ModelBoundsReader & readBounds, SectionPlan & plan, std::string & error);

const char * SectionPlacementName(SectionPlacement placement);
const char * SectionReferenceKindName(SectionReferenceKind kind);

} // namespace assets

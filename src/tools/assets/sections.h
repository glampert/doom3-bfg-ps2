// ================================================================================================
// File: sections.h
// Brief: Plan a map's sections: a map too large for the PS2's heap is played a section at a time,
// the sections meeting at doors the world job names. The plan holds each section's areas, the fringe
// past each of its cut doors, the sections every entity spawns in, and every reference that crosses
// a cut: targets the game queues until their section loads, binds and other names it cannot, and the
// map script's names. The section cooks (entities, render world, collision, AAS) build on it; the
// entity lists, render worlds, collision, AAS and the model files a section may load are here.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "assets/aas_cook.h"
#include "assets/collision_file.h"
#include "assets/entity_defs.h"
#include "assets/map_entities.h"
#include "assets/proc.h"
#include "assets/world.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace assets
{

// A mesh model's bounds in its own space, for a model key naming a .lwo or .ase ("models/x/y.lwo"):
// false with 'error' empty when no container holds it, false with 'error' set when it is malformed.
using ModelBoundsReader =
    std::function<bool(const std::string & model, std::array<float, 3> & min, std::array<float, 3> & max, std::string & error)>;

// Whether a class's entityDef (or a parent's) names a model; an unknown class counts as one that does.
using ClassModelTest = std::function<bool(const std::string & className)>;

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
    // A light in solid, linked to nothing: the areas its volume reaches.
    Light,
    // Nothing places it: it spawns in no section.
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
    // The cut the player enters it through (the first that reaches it from the sections before it);
    // the section holding the player start has none.
    std::size_t entry = kNoEntry;
    // Where a player entering it stands: in the fringe area past the entry door, facing the door
    // ('yaw' degrees). The section's entities replace the map's player starts with one here.
    std::array<float, 3> start = {};
    float yaw = 0.0f;

    static constexpr std::size_t kNoEntry = static_cast<std::size_t>(-1);
};

struct EntitySections
{
    // Ascending; empty when nothing places the entity.
    std::vector<std::size_t> sections;
    // The areas that placed it (none for World, Links and None).
    std::vector<int> areas;
    SectionPlacement placement = SectionPlacement::None;
    // The sections it spawns in only because an entity there names it in a value other than a target
    // or a bind, and it has no model (a camera, a path, a location): ascending, a subset of 'sections'.
    std::vector<std::size_t> carried;
};

enum class SectionReferenceKind : std::uint8_t
{
    // A target* key: the game queues the activation until the target's section loads.
    Target,
    // bind: the master must spawn with the entity.
    Bind,
    // Any other value naming an entity (a path, a buddy, a light target, ...): a model-less entity is
    // carried into the naming one's sections, so only those with a model cross.
    Other
};

// An entity naming another in one of its values (GUI text apart), where the named one does not spawn
// in every section the naming one does.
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
    // Per map entity: a light no section spawns (UnspawnedLights).
    std::vector<bool> unspawned;
};

// Plans the sections 'cuts' (door teams or entity names, at least one) make of the map: each door's
// entities need bounds (a mesh model through 'readBounds', or an inline model of 'proc'), must find
// the same portal, and must split the area graph there; no two doors may close one portal, and each
// entry door needs a standing point past it. 'script' is the map's script text (may be empty).
bool PlanSections(const ProcFile & proc, const std::vector<MapEntity> & entities, std::string_view script, const std::vector<std::string> & cuts,
                  const ModelBoundsReader & readBounds, const ClassModelTest & classHasModel, SectionPlan & plan, std::string & error);

// The lights a PS2 spawn leaves out, per map entity: a light (class light) with no model and no sound
// key (s_ or snd_), named by no other entity's value and by no string or $name of the map script. Its
// light is baked into the cooked world and the PS2 draws no dynamic light, so spawning it would cost
// its entity, render light and dict for nothing. The map cook and the section cook leave them out.
std::vector<bool> UnspawnedLights(const std::vector<MapEntity> & entities, std::string_view script);

// The entities a section spawns, in map order: worldspawn and every entity whose sections hold it,
// but the lights no section spawns (SectionPlan::unspawned). A section after the first drops the map's
// player starts and ends with one at its entry (SectionInfo::start), named kSectionStartName.
std::vector<MapEntity> SectionEntities(const std::vector<MapEntity> & entities, const SectionPlan & plan, std::size_t section);

static constexpr const char * kSectionStartName = "ps2_section_start";

// The areas a section plays in: its own and the detached areas joined to it, its fringe, and the areas
// its drawn entities stand in (the cooked world's records). False when the plan is another map's.
bool SectionAreas(const World & world, const std::vector<MapEntity> & entities, const SectionPlan & plan, std::size_t section, std::vector<bool> & areas,
                  std::string & error);

// A section's collision from the map's .bcm: the world model's polygons and brushes whose bounds reach
// one of 'areas' (SectionAreas; by the proc's area BSP, a touching plane counting), its edges and
// vertices renumbered with their flags as written (an internal edge stays one, so traces inside the
// section answer as the whole map's), its emptied subtrees collapsed to leaves, its unused materials
// dropped and its bounds kept; and the inline brush models the section's entities name. The header
// and geometry CRC stay the map's. False when the file has no world model first.
bool SectionCollision(const CollisionFile & file, const ProcFile & proc, const std::vector<MapEntity> & entities, const SectionPlan & plan,
                      std::size_t section, const std::vector<bool> & areas, CollisionFile & output, std::string & error);

// A section's AAS from the map's: every area keeps its index, cluster and cluster number, and the
// planes, nodes, portals and clusters stay, so routing keeps its structure. An area whose bounds,
// grown by the file's first bounding box and a unit (its points are the box's origin), reach none of
// 'areas' (SectionAreas) but some area keeps no faces and no reachabilities and is no longer
// reachable; a kept area loses its reachabilities into the dropped ones. The faces, edges and vertices
// only dropped areas used go, the rest renumbered. 'kept' receives how many areas stay.
bool SectionAas(const AasFile & file, const ProcFile & proc, const std::vector<bool> & areas, AasFile & output, std::size_t & kept,
                std::string & error);

// A section's render world from the map's cooked one: every area, portal, node, batch and packet (the
// far side of an open door still draws), but the surfaces and CPU mirror of the areas the section
// plays in only (its own, the detached areas joined to it, its fringe and the areas its drawn entities
// stand in; the others keep none) and the entity records of the entities it spawns. False when the
// plan is another map's.
bool SectionWorld(const World & world, const std::vector<MapEntity> & entities, const SectionPlan & plan, std::size_t section, World & output,
                  std::string & error);

// The model files (.lwo, .ase, .ma, .flt values, lowercase with forward slashes) a section may load:
// the values of worldspawn, of each entity it spawns and of their classes (entityDefs and their
// parents), of the player's class (worldspawn's def_player, else player_doommarine) and of the classes
// the map script names, and of every entityDef any of those values names, followed in turn (a
// monster's projectile and gibs, a weapon's brass, a dropped item).
std::set<std::string> SectionModelFiles(const std::vector<MapEntity> & entities, const SectionPlan & plan, const EntityDefs & defs,
                                        std::string_view script, std::size_t section);

const char * SectionPlacementName(SectionPlacement placement);
const char * SectionReferenceKindName(SectionReferenceKind kind);

} // namespace assets

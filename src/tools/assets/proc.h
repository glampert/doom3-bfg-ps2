// ================================================================================================
// File: proc.h
// Brief: Read dmap's .proc render geometry (text mapProcFile003, or id's binary .bproc cache): area
// models, inter-area portals and the area BSP, the input of the world cook. Checked as strictly as
// id's loader would need.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace assets
{

// One ( x y z s t nx ny nz ) record, as idRenderWorldLocal::ParseModel reads it.
struct ProcVertex
{
    std::array<float, 3> position = {};
    std::array<float, 2> uv = {};
    std::array<float, 3> normal = {};
};

// An entity's twelve shader parms (renderEntity_t::shaderParms), which material registers read.
using ShaderParms = std::array<float, 12>;

// What id gives the world's area models: parms 0-3 one, the rest zero (RenderWorld_load.cpp).
ShaderParms WorldShaderParms();

struct ProcSurface
{
    std::string material;
    std::vector<ProcVertex> vertices;
    // Triangles wound clockwise seen from the front (idPlane::FromPoints).
    std::vector<std::uint32_t> indices;
    // The parms its material reads: 0 for the world's, N for ProcFile::parmSets[N - 1] (a merged
    // entity's, static_models.h).
    std::uint32_t parms = 0;
    // Lit per vertex by the bake, never in lightmap charts: a merged entity mesh (a prop's many small
    // triangles would each take a chart).
    bool vertexLit = false;
    // An entity drawn at its rest pose (ProcFile::mergedEntities[entity - 1], 'drawn'): its surfaces
    // never join another's. 0 for area geometry and merged models.
    std::uint32_t entity = 0;
};

struct ProcModel
{
    std::string name;
    std::vector<ProcSurface> surfaces;
};

// An entity whose model the cook merged into the area models (static_models.h): when the game
// spawns it, its render model must not draw again.
struct ProcMergedEntity
{
    std::string name;
    std::string model;
    std::array<float, 3> origin = {};
    // Rows: a model point p lands at origin + p[0] * axis[0] + p[1] * axis[1] + p[2] * axis[2].
    std::array<std::array<float, 3>, 3> axis = {};
    // Bit i: the areas draw the model's surface i. All set when the whole model merged; a partial
    // merge keeps the rest in the entity's model.
    std::uint32_t surfaces = 0;
    bool partial = false;
    // Merged whole and named by nothing in the map or its script: the game may leave it unspawned and
    // keep only its collision (MarkFoldedEntities).
    bool folded = false;
    // A rigid entity that may move (a door, a mover, a bound model): its model was placed whole in
    // 'area' at its rest pose, in surfaces of its own, so the game can draw them with the entity's
    // transform instead. The world cook fills 'firstSurface' and 'surfaceCount' (D3WD numbering).
    bool drawn = false;
    std::uint32_t area = 0;
    std::uint32_t firstSurface = 0;
    std::uint32_t surfaceCount = 0;
};

// A GUI surface of an entity's model (static_models.h): the entity's GUI 'gui' (1 to 3,
// renderEntity_t::gui[gui - 1]) shows on it through 'rows', R_SurfaceToTextureAxis's placement from the
// GUI's 640x480 to the model: a GUI point (x, y) lands at x * rows[0] + y * rows[1] + rows[3] (rows[2]
// is the surface's normal), which the entity's render pose then places as id's R_RenderGuiSurf does.
struct ProcGuiSurface
{
    std::string entity;
    std::uint32_t gui = 1;
    std::array<std::array<float, 3>, 4> rows = {};
};

// A translucent quad of an entity's model that its parms colour (static_models.h): kept with the entity,
// which draws it each view (a light flare, a sprite flare, a lock light). Its corners in winding order, in
// the model's space; 'kind' 0 as cooked, 1 a sprite deform's, 2 a flare deform's.
struct ProcEntityQuad
{
    std::string entity;
    std::string material;
    std::uint32_t kind = 0;
    // A flare's spread: id's deform register, evaluated with the entity's parms.
    float spread = 0.0f;
    std::array<std::array<float, 3>, 4> corners = {};
    std::array<std::array<float, 2>, 4> uvs = {};
};

struct ProcPortal
{
    // The winding faces the first area, from which the second is seen through it.
    int areas[2] = {};
    std::vector<std::array<float, 3>> points;
};

struct ProcNode
{
    // Distance = n.p + d; children[0] takes the positive side. A child > 0 is a node index, 0 is
    // solid and < 0 is area -1 - child.
    std::array<float, 4> plane = {};
    int children[2] = {};
};

struct ProcFile
{
    // Every model in file order; area N is the model named "_areaN".
    std::vector<ProcModel> models;
    int areaCount = 0;
    std::vector<ProcPortal> portals;
    std::vector<ProcNode> nodes;
    // Shadow models are parsed and dropped (static shadow volumes are a later gate).
    int shadowModelCount = 0;
    // The parm sets surfaces other than the world's draw with (ProcSurface::parms).
    std::vector<ShaderParms> parmSets;
    // The entities whose models the areas now draw, in map order.
    std::vector<ProcMergedEntity> mergedEntities;
    // The GUI surfaces of the entities the cook merged or placed, which their GUIs draw on.
    std::vector<ProcGuiSurface> guiSurfaces;
    // The quads the merge kept with their entities for their parms (ProcEntityQuad).
    std::vector<ProcEntityQuad> entityQuads;
};

// A surface's parms.
const ShaderParms & SurfaceParms(const ProcFile & proc, const ProcSurface & surface);

// Surfaces keep at most 65,535 vertices (16-bit indices on the PS2). Every area 0..N-1 named by
// the portal section must have its model, and node children must stay in range.
bool ParseProc(std::string_view text, ProcFile & output, std::string & error);

// The same geometry from the binary cache retail containers ship (generated/maps/<map>.bproc),
// parsed to its exact end under the same checks. Vertex positions, texture coordinates and normals
// are kept; colours (garbage in the retail _area vertices), tangents and the precomputed shadow and
// silhouette data are skipped. Prelight shadow models are counted, as the text parser does.
bool ParseBinaryProc(std::span<const std::uint8_t> data, ProcFile & output, std::string & error);

// A standalone binary render model as the retail containers ship a mesh model's
// (generated/rendermodels/<path>.blwo for a .lwo, .base for an .ase: idRenderModelStatic's
// WriteBinaryModel, already triangulated), parsed to its exact end with the same checks and the same
// fields kept. 'output.name' is the name the file gives itself (its source path).
bool ParseBinaryModel(std::span<const std::uint8_t> data, ProcModel & output, std::string & error);

// The same record at the start of a longer file (an md5 mesh's generated/rendermodels/<path>.bmd5mesh
// starts with it); 'consumed' receives the bytes it takes.
bool ParseBinaryModelPrefix(std::span<const std::uint8_t> data, ProcModel & output, std::size_t & consumed, std::string & error);

// The area holding 'point' by the area BSP (idRenderWorld::PointInArea), or -1 in solid space.
int PointInArea(const ProcFile & proc, const std::array<float, 3> & point);

// The areas the box from 'min' to 'max' reaches by the area BSP (idRenderWorld::BoundsInAreas, a
// plane touching the box taking both sides), ascending and once each.
std::vector<int> BoundsInAreas(const ProcFile & proc, const std::array<float, 3> & min, const std::array<float, 3> & max);

// The model of area 'area', or null.
const ProcModel * FindAreaModel(const ProcFile & proc, int area);

} // namespace assets

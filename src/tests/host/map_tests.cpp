// ================================================================================================
// File: map_tests.cpp
// Brief: The D3ME map cook against the target's validator: a parsed .map's entities round trip with
// their keys' spelling, repeated keys and stripped trailing whitespace; every corrupted field is
// refused; and the geometry CRC readers take the retail .bcm and .aas headers' layouts. The D3AS
// AAS cook: the authored headless map's AAS cooks to the tables id's parser would build, a special
// reachability keeps its pairs, and the target refuses corrupted or inconsistent files. The section
// planner: a row of areas cut at a door team and a named door gives the sections in the player's
// order, their fringes and entry starts, every entity's sections (by model bounds, origin, a box near
// it, links before a wider box, a light's volume, a detached area joining through a bind, a
// model-less entity carried into the sections naming it), the targets and script functions that
// cross a cut, the lights nothing names left unspawned, each section's entities cooked for the
// target's validator, and refuses doors that are missing, unbounded, repeated, bridged by a loop of
// portals or without a standing point past them.
// The entityDef reader: inherit chains, the default type, and a block left open swallowing the rest
// of its file as id's lexer does. The model files a section may load, through its entities' classes,
// the player's and the script's, and the entityDefs their values name; and the preload manifest's
// byte layout, round trip and refusals. The binary collision file's round trip and refusals, and a
// section's cut of it: the world model's faces and brushes by the areas their grown bounds reach
// (those in solid kept everywhere), edges, vertices and materials renumbered, emptied subtrees made
// leaves, and the inline models its entities name. A section's cut of an AAS file: areas past the
// section emptied and made unroutable, reachabilities into them dropped with their pairs, faces,
// edges and vertices renumbered, the routing's tables kept, and the D3AS round trip.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/aas_cook.h"
#include "assets/bytes.h"
#include "assets/collision_file.h"
#include "assets/entity_defs.h"
#include "assets/map_cook.h"
#include "assets/map_entities.h"
#include "assets/proc.h"
#include "assets/sections.h"
#include "ps2/game/aas_format.h"
#include "ps2/game/map_format.h"
#include "ps2/game/skin_table_format.h"
#include "ps2/renderer/quad_format.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

namespace
{

using namespace assets;
namespace map = ps2::game::map;
namespace aas = ps2::game::aas;

alignas(16) static std::uint8_t s_aligned[64 * 1024];

static bool Check(bool passed, const char * name)
{
    if (!passed)
    {
        std::fprintf(stderr, "FAIL: %s\n", name);
    }

    return passed;
}

static bool TargetValidate(const std::vector<std::uint8_t> & file, map::View & view, const char *& error)
{
    if (file.size() > sizeof(s_aligned))
    {
        error = "file larger than the test buffer";
        return false;
    }

    std::memcpy(s_aligned, file.data(), file.size());
    return map::Validate(s_aligned, file.size(), view, error);
}

// Two entities as a level editor writes them: a worldspawn with a brush, and a light whose key is
// spelt in capitals, repeated, and followed by trailing spaces in its value.
static const char kMapText[] = "Version 3\n"
                               "// entity 0\n"
                               "{\n"
                               "\"classname\" \"worldspawn\"\n"
                               "// primitive 0\n"
                               "{\n"
                               " brushDef3\n"
                               " {\n"
                               "  ( 0 0 1 -64 ) ( ( 0.0078125 0 0 ) ( 0 0.0078125 0 ) ) \"textures/base_wall/a\" 0 0 0\n"
                               " }\n"
                               "}\n"
                               "}\n"
                               "// entity 1\n"
                               "{\n"
                               "\"classname\" \"light\"\n"
                               "\"Origin\" \"8 16 32  \"\n"
                               "\"name\" \"light_1\"\n"
                               "\"ORIGIN\" \"1 2 3\"\n"
                               "}\n";

static bool RoundTrip()
{
    std::vector<MapEntity> entities;
    std::string error;
    bool passed = Check(ParseMapEntities(kMapText, entities, error) && entities.size() == 2, "the test map parses");

    std::vector<std::uint8_t> file;
    passed = Check(WriteCookedMap(entities, 0x8B89B51CU, file, error), "the cook writes the test map") && passed;

    map::View view;
    const char * targetError = "";
    passed = Check(TargetValidate(file, view, targetError), "the target accepts the cooked map") && passed;

    if (!passed)
    {
        return false;
    }

    passed = Check(view.header->geometryCrc == 0x8B89B51CU && view.header->entityCount == 2 && view.header->pairCount == 5,
                   "the header carries the CRC and the counts");
    passed = Check(view.pairCounts[0] == 1 && view.pairCounts[1] == 4, "each entity keeps its pairs") && passed;

    // The light's pairs in file order, spelt as written, the trailing spaces gone: the target sets
    // them in this order, so "ORIGIN" replaces "Origin"'s value under the first spelling.
    const map::Pair * const light = view.pairs + 1;
    passed = Check(std::strcmp(view.String(light[0].key), "classname") == 0 && std::strcmp(view.String(light[0].value), "light") == 0,
                   "the light's classname") && passed;
    passed = Check(std::strcmp(view.String(light[1].key), "Origin") == 0 && std::strcmp(view.String(light[1].value), "8 16 32") == 0,
                   "a key keeps its spelling and its value loses trailing whitespace") && passed;
    passed = Check(std::strcmp(view.String(light[3].key), "ORIGIN") == 0 && std::strcmp(view.String(light[3].value), "1 2 3") == 0,
                   "a repeated key stays, in order") && passed;
    passed = Check(std::strcmp(view.String(view.pairs[0].value), "worldspawn") == 0, "the worldspawn's classname") && passed;
    passed = Check(view.pairs[0].key == light[0].key, "a string is stored once") && passed;
    return passed;
}

static bool Refusals()
{
    std::vector<MapEntity> entities;
    std::string error;
    std::vector<std::uint8_t> file;

    if (!Check(ParseMapEntities(kMapText, entities, error) && WriteCookedMap(entities, 1U, file, error) && file.size() > map::kHeaderBytes,
               "the refusal fixture cooks"))
    {
        return false;
    }

    // Rewrites the checksum after a change, so the field under test is what the target refuses.
    const auto Reseal = [](std::vector<std::uint8_t> & bytes)
    {
        WriteLe32(bytes.data() + 24, Fnv1a32(std::span<const std::uint8_t>(bytes).subspan(map::kHeaderBytes)));
    };

    const auto Refused = [](const std::vector<std::uint8_t> & bytes)
    {
        map::View view;
        const char * reason = "";
        return !TargetValidate(bytes, view, reason) && view.header == nullptr;
    };

    bool passed = true;
    std::vector<std::uint8_t> bad = file;
    bad[0] ^= 1U;
    passed = Check(Refused(bad), "a wrong magic is refused") && passed;

    bad = file;
    WriteLe32(bad.data() + 4, 2U);
    passed = Check(Refused(bad), "another version is refused") && passed;

    bad = file;
    bad.back() ^= 0x20U;
    passed = Check(Refused(bad), "a changed byte fails the checksum") && passed;

    bad = file;
    bad.pop_back();
    passed = Check(Refused(bad), "a truncated file is refused") && passed;

    bad = file;
    WriteLe32(bad.data() + 12, 0U);
    passed = Check(Refused(bad), "no entities is refused") && passed;

    bad = file;
    WriteLe32(bad.data() + map::kHeaderBytes, 2U);
    Reseal(bad);
    passed = Check(Refused(bad), "pair counts that miss the pairs are refused") && passed;

    bad = file;
    WriteLe32(bad.data() + map::kHeaderBytes + 8U, 0xFFFFU);
    Reseal(bad);
    passed = Check(Refused(bad), "a string outside the block is refused") && passed;

    bad = file;
    bad[bad.size() - 1] = 'x';
    Reseal(bad);
    passed = Check(Refused(bad), "a block not ending in NUL is refused") && passed;

    // The light's first key moved to the worldspawn value's terminating NUL: an empty key.
    bad = file;
    const std::uint32_t worldValue = ReadLe32(bad.data() + map::kHeaderBytes + 8U + 4U);
    const std::uint32_t emptyAt = worldValue + static_cast<std::uint32_t>(std::strlen("worldspawn"));
    WriteLe32(bad.data() + map::kHeaderBytes + 8U + 8U, emptyAt);
    Reseal(bad);
    passed = Check(Refused(bad), "an empty key is refused") && passed;

    map::View view;
    const char * reason = "";
    passed = Check(!map::Validate(s_aligned + 1, file.size(), view, reason), "an unaligned buffer is refused") && passed;
    return passed;
}

static bool CrcReaders()
{
    // The retail mars_city1.bcm's first bytes: 425 models, an empty map name, then the CRC.
    const std::vector<std::uint8_t> bcm = { 0x00, 0x00, 0x01, 0xA9, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x89, 0xB5, 0x1C, 0x02, 0x00 };
    std::uint32_t crc = 0;
    std::string error;
    bool passed = Check(CollisionGeometryCrc(bcm, crc, error) && crc == 0x8B89B51CU, "the .bcm header's CRC");

    const std::vector<std::uint8_t> named = { 0x00, 0x00, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00, 'a', 'b', 'c', 0x12, 0x34, 0x56, 0x78 };
    passed = Check(CollisionGeometryCrc(named, crc, error) && crc == 0x12345678U, "a named .bcm's CRC follows the name") && passed;

    const std::vector<std::uint8_t> shortName = { 0x00, 0x00, 0x00, 0x01, 0x09, 0x00, 0x00, 0x00, 'a', 0, 0, 0 };
    passed = Check(!CollisionGeometryCrc(shortName, crc, error), "a name past the file is refused") && passed;

    // The retail mars_city1.aas48's first lines.
    passed = Check(AasGeometryCrc("DewmAAS \"1.07\"\r\n\r\n2341057820\r\n\r\nsettings\r\n", crc, error) && crc == 0x8B89B51CU,
                   "the .aas header's CRC") && passed;
    passed = Check(!AasGeometryCrc("DewmAAS \"1.07\"\r\n\r\nsettings\r\n", crc, error), "an AAS without a CRC is refused") && passed;
    passed = Check(!AasGeometryCrc("Version 3\n", crc, error), "a file that is not AAS is refused") && passed;
    return passed;
}

static bool AasValidate(const std::vector<std::uint8_t> & file, aas::Tables & tables)
{
    if (file.size() > sizeof(s_aligned))
    {
        return false;
    }

    std::memcpy(s_aligned, file.data(), file.size());
    const char * reason = "";
    return aas::Validate(s_aligned, file.size(), tables, reason);
}

// The authored headless map's AAS: its counts, settings (the file's and the ctor's defaults), a
// plane's negated distance, a face's narrowed fields and both reachabilities.
static bool AasRoundTrip()
{
    std::string text;
    std::FILE * const stream = std::fopen("src/tests/data/headless_map/maps/headless.aas48", "rb");

    if (stream != nullptr)
    {
        char chunk[4096];
        std::size_t read = 0;

        while ((read = std::fread(chunk, 1, sizeof(chunk), stream)) > 0)
        {
            text.append(chunk, read);
        }

        std::fclose(stream);
    }

    std::vector<std::uint8_t> file;
    std::uint32_t crc = 0;
    std::string error;

    if (!Check(!text.empty() && CookAas(text, file, crc, error), "the headless AAS cooks"))
    {
        std::fprintf(stderr, "  %s\n", error.c_str());
        return false;
    }

    aas::Tables tables;
    if (!Check(AasValidate(file, tables), "the target accepts the cooked AAS"))
    {
        return false;
    }

    const aas::Header & header = *tables.header;
    bool passed = Check(crc == 1090519040U && header.geometryCrc == crc, "the AAS's CRC");
    passed = Check(header.planeCount == 14 && header.vertexCount == 12 && header.edgeCount == 21 && header.edgeIndexCount == 48 &&
                       header.faceCount == 12 && header.faceIndexCount == 12 && header.areaCount == 3 && header.nodeCount == 8 &&
                       header.portalCount == 1 && header.portalIndexCount == 0 && header.clusterCount == 2 && header.reachCount == 2 &&
                       header.pairCount == 0,
                   "every table's count") &&
             passed;

    const aas::Settings & settings = *tables.settings;
    passed = Check(settings.boundingBoxCount == 1 && settings.boundingBoxes[0][0] == -8.0f && settings.boundingBoxes[0][5] == 32.0f,
                   "the file's bounding box") &&
             passed;
    passed = Check(settings.gravity[2] == -512.0f && settings.maxStepHeight == 16.0f && settings.maxBarrierHeight == 32.0f &&
                       settings.minFloorCos == 0.7f && settings.ttWaterJump == 100 && settings.flags == 0,
                   "the file's settings over the defaults") &&
             passed;
    passed = Check(std::strcmp(tables.strings + settings.fileExtension, "aas48") == 0, "the file extension") && passed;
    passed = Check(tables.planes[2].c == -1.0f && tables.planes[2].d == 96.0f, "a plane's negated distance") && passed;
    passed = Check(tables.faces[4].planeNum == 6 && tables.faces[4].areas[0] == 1 && tables.faces[4].areas[1] == 2 &&
                       tables.faces[4].firstEdge == 12 && tables.faces[4].numEdges == 4,
                   "a face's fields in their order") &&
             passed;
    passed = Check(tables.areas[1].flags == 65 && tables.areas[1].numFaces == 6 && tables.areas[2].firstFace == 6 &&
                       tables.areas[2].clusterAreaNum == 1 && tables.areas[1].reachCount == 1,
                   "an area's fields") &&
             passed;
    passed = Check(tables.reaches[0].travelType == 2 && tables.reaches[0].toAreaNum == 2 && tables.reaches[0].start[0] == -1.0f &&
                       tables.reaches[0].start[2] == 0.25f && tables.reaches[1].toAreaNum == 1 && tables.reaches[1].travelTime == 1,
                   "the reachabilities in file order") &&
             passed;
    passed = Check(tables.nodes[7].children[0] == -2 && tables.nodes[7].children[1] == -1 && tables.clusters[1].numReachableAreas == 2,
                   "a node's area children and a cluster") &&
             passed;
    return passed;
}

// A minimal AAS: two areas, a tree of one node, one special reachability with two pairs. Its
// fields are substituted to make inconsistent variants.
static std::string MinimalAas(const char * reachTo = "1", const char * faceIndex = "1", const char * settings = "")
{
    return std::string("DewmAAS \"1.07\"\n7\nsettings { allowFlyReachabilities = 1 ") + settings +
           " }\n"
           "planes 1 { 0 ( 0 0 1 -0.1 ) }\n"
           "vertices 2 { 0 ( 0 0 0 ) 1 ( 1 0 0 ) }\n"
           "edges 2 { 0 ( 0 0 ) 1 ( 0 1 ) }\n"
           "edgeIndex 1 { 0 ( -1 ) }\n"
           "faces 2 { 0 ( 9 9 9 9 9 99999 ) 1 ( 0 4 1 0 0 1 ) }\n"
           "faceIndex 1 { 0 ( " +
           faceIndex +
           " ) }\n"
           "areas 2 { 0 ( 0 0 0 0 0 0 ) 0 { } 1 ( 1 0 0 1 1 0 ) 1 {\n"
           "  4096 " +
           reachTo +
           " ( 1 2 3 ) ( 4 5 6.5 ) 1 70000\n"
           "  { \"target\" \"door_1\" \"target\" \"door_2\" } } }\n"
           "nodes 2 { 0 ( 0 0 0 ) 1 ( 0 -1 0 ) }\n"
           "portals 0 { }\nportalIndex 0 { }\nclusters 0 { }\n";
}

static bool AasSpecialAndRefusals()
{
    std::vector<std::uint8_t> file;
    std::uint32_t crc = 0;
    std::string error;
    bool passed = Check(CookAas(MinimalAas(), file, crc, error), "the minimal AAS cooks");
    aas::Tables tables;

    if (!Check(passed && AasValidate(file, tables), "the target accepts the minimal AAS"))
    {
        std::fprintf(stderr, "  %s\n", error.c_str());
        return false;
    }

    // Repeated keys stay in order (idDict::Set takes the later value); travel time narrows to 16 bits.
    passed = Check(tables.header->pairCount == 2 && tables.reaches[0].pairCount == 2 &&
                       std::strcmp(tables.strings + tables.pairs[1].key, "target") == 0 &&
                       std::strcmp(tables.strings + tables.pairs[1].value, "door_2") == 0 && tables.pairs[0].key == tables.pairs[1].key,
                   "a special reachability's pairs") &&
             passed;
    passed = Check(tables.reaches[0].travelTime == static_cast<std::uint16_t>(70000) && tables.reaches[0].end[2] == 6.5f,
                   "a reachability's narrowed travel time") &&
             passed;
    passed = Check(tables.planes[0].d == 0.1f && tables.settings->flags == aas::kAllowFlyReachabilities, "the nearest float, negated") &&
             passed;

    // The cook refuses what the target would, and what id's parser reads another way.
    passed = Check(!CookAas(MinimalAas("2"), file, crc, error), "a reachability to a missing area is refused") && passed;
    passed = Check(!CookAas(MinimalAas("1", "0"), file, crc, error), "a face index entry of 0 is refused") && passed;
    passed = Check(!CookAas(MinimalAas("1", "1", "noSuchKey = 1"), file, crc, error), "an unknown settings key is refused") && passed;
    passed = Check(!CookAas(MinimalAas("01"), file, crc, error), "an octal-looking number is refused") && passed;
    passed = Check(!CookAas(MinimalAas().substr(0, 200), file, crc, error), "a truncated file is refused") && passed;

    // Corruptions of a cooked file.
    if (!CookAas(MinimalAas(), file, crc, error))
    {
        return false;
    }

    const auto Reseal = [](std::vector<std::uint8_t> & bytes)
    {
        WriteLe32(bytes.data() + 12, Fnv1a32(std::span<const std::uint8_t>(bytes).subspan(sizeof(aas::Header))));
    };

    std::vector<std::uint8_t> bad = file;
    bad.back() ^= 1U;
    passed = Check(!AasValidate(bad, tables), "a changed byte fails the checksum") && passed;

    bad = file;
    bad.pop_back();
    passed = Check(!AasValidate(bad, tables), "a truncated cooked file is refused") && passed;

    bad = file;
    WriteLe32(bad.data() + 4, 2U);
    passed = Check(!AasValidate(bad, tables), "another version is refused") && passed;

    // The reachability's toAreaNum, at byte 4 of the last record.
    bad = file;
    WriteLe16(bad.data() + bad.size() - sizeof(aas::Reach) + 4, 7U);
    Reseal(bad);
    passed = Check(!AasValidate(bad, tables), "a cooked reachability to a missing area is refused") && passed;

    // An Inf in the reachability's start.
    bad = file;
    WriteLe32(bad.data() + bad.size() - sizeof(aas::Reach) + 8, 0x7F800000U);
    Reseal(bad);
    passed = Check(!AasValidate(bad, tables), "a value that is not finite is refused") && passed;
    return passed;
}


// A row of five areas along x (area i holds x in [100 i, 100 i + 100]) over a solid floor (z <= 0),
// with area 5 detached above them (z > 1000), and a portal between each pair of neighbours.
static ProcFile SectionProc()
{
    ProcFile proc;
    proc.areaCount = 6;
    proc.nodes = {
        ProcNode{ { 0.0f, 0.0f, 1.0f, -1000.0f }, { -6, 1 } },
        ProcNode{ { 0.0f, 0.0f, 1.0f, 0.0f }, { 2, 0 } },
        ProcNode{ { 1.0f, 0.0f, 0.0f, -100.0f }, { 3, -1 } },
        ProcNode{ { 1.0f, 0.0f, 0.0f, -200.0f }, { 4, -2 } },
        ProcNode{ { 1.0f, 0.0f, 0.0f, -300.0f }, { 5, -3 } },
        ProcNode{ { 1.0f, 0.0f, 0.0f, -400.0f }, { -5, -4 } },
    };

    for (int area = 0; area < 4; ++area)
    {
        const float x = static_cast<float>(100 * (area + 1));
        ProcPortal portal;
        portal.areas[0] = area;
        portal.areas[1] = area + 1;
        portal.points = { { x, -50.0f, 0.0f }, { x, 50.0f, 0.0f }, { x, 50.0f, 100.0f }, { x, -50.0f, 100.0f } };
        proc.portals.push_back(portal);
    }

    // The two halves of the door between areas 1 and 2, inline brush models in their own space.
    for (const char * name : { "door_a", "door_b" })
    {
        ProcModel model;
        model.name = name;
        ProcSurface surface;
        const float y = name[5] == 'a' ? -50.0f : 0.0f;

        for (const std::array<float, 3> & corner : { std::array<float, 3>{ 196.0f, y, 0.0f }, std::array<float, 3>{ 204.0f, y + 50.0f, 100.0f } })
        {
            ProcVertex vertex;
            vertex.position = corner;
            surface.vertices.push_back(vertex);
        }

        model.surfaces.push_back(surface);
        proc.models.push_back(model);
    }

    return proc;
}

static std::vector<MapEntity> SectionFixture(const char * extra = "")
{
    const std::string text = std::string("Version 3\n"
                                         "{ \"classname\" \"worldspawn\" }\n"
                                         "{ \"classname\" \"info_player_start\" \"name\" \"start\" \"origin\" \"250 0 10\" }\n"
                                         "{ \"classname\" \"func_door\" \"name\" \"door_a\" \"model\" \"door_a\" \"team\" \"D12\" }\n"
                                         "{ \"classname\" \"func_door\" \"name\" \"door_b\" \"model\" \"door_b\" \"team\" \"d12\" }\n"
                                         "{ \"classname\" \"func_door\" \"name\" \"d34\" \"model\" \"models/door.lwo\" \"origin\" \"400 0 0\" }\n"
                                         "{ \"classname\" \"trigger_once\" \"name\" \"t1\" \"origin\" \"50 0 10\" \"target\" \"light_far\" "
                                         "\"target2\" \"relay\" \"call\" \"open_far\" }\n"
                                         "{ \"classname\" \"light\" \"name\" \"light_far\" \"origin\" \"450 0 10\" }\n"
                                         "{ \"classname\" \"trigger_relay\" \"name\" \"relay\" \"target\" \"light_far\" }\n"
                                         "{ \"classname\" \"func_static\" \"name\" \"prop\" \"model\" \"models/prop.lwo\" \"origin\" \"250 0 10\" }\n"
                                         "{ \"classname\" \"light\" \"name\" \"lamp\" \"origin\" \"150 0 -5\" }\n"
                                         "{ \"classname\" \"func_static\" \"name\" \"ship\" \"origin\" \"50 0 1500\" \"bind\" \"mover\" }\n"
                                         "{ \"classname\" \"func_mover\" \"name\" \"mover\" \"origin\" \"450 0 50\" }\n"
                                         "{ \"classname\" \"light\" \"name\" \"orphan\" \"origin\" \"0 0 -500\" }\n"
                                         "{ \"classname\" \"path_corner\" \"name\" \"pc\" \"origin\" \"150 0 -30\" \"target\" \"light_far\" }\n"
                                         "{ \"classname\" \"item_crate\" \"name\" \"crate\" \"origin\" \"250 0 -30\" }\n"
                                         "{ \"classname\" \"light\" \"name\" \"deep\" \"origin\" \"350 0 -100\" \"light_radius\" \"40 40 150\" }\n"
                                         "{ \"classname\" \"item_objective\" \"name\" \"obj\" \"origin\" \"50 0 10\" \"camshot\" \"cam\" }\n"
                                         "{ \"classname\" \"func_cameraview\" \"name\" \"cam\" \"origin\" \"450 0 10\" \"target\" \"aim\" }\n"
                                         "{ \"classname\" \"target_null\" \"name\" \"aim\" \"origin\" \"450 0 20\" }\n"
                                         "{ \"classname\" \"path_conversation\" \"name\" \"talk\" \"origin\" \"50 0 10\" \"focus\" \"npc\" "
                                         "\"gui_parm1\" \"light_far\" }\n"
                                         "{ \"classname\" \"npc_guy\" \"name\" \"npc\" \"origin\" \"450 0 10\" }\n") +
                             extra;
    std::vector<MapEntity> entities;
    std::string error;

    if (!ParseMapEntities(text, entities, error))
    {
        std::fprintf(stderr, "section fixture: %s\n", error.c_str());
    }

    return entities;
}

static const char kSectionScript[] = "namespace map_test {\n"
                                     "    // $prop is only a comment.\n"
                                     "    void open_far() { $light_far.on(); sys.wait(1); }\n"
                                     "    void both();\n"
                                     "    void both() { if (1) { $t1.disable(); } sys.getEntity(\"LIGHT_FAR\").off(); }\n"
                                     "    void none() { sys.wait(2); }\n"
                                     "}\n";

// The mesh models: the named door's, a prop whose file is missing, and a malformed one.
static bool SectionBounds(const std::string & model, std::array<float, 3> & min, std::array<float, 3> & max, std::string & error)
{
    error.clear();

    if (model == "models/door.lwo")
    {
        min = { -4.0f, -50.0f, 0.0f };
        max = { 4.0f, 50.0f, 100.0f };
        return true;
    }

    if (model == "models/bad.lwo")
    {
        error = "malformed";
    }

    return false;
}

// The classes with a model: the rest of the fixture's are model-less.
static bool SectionClassHasModel(const std::string & className)
{
    return className == "item_objective" || className == "npc_guy" || className == "item_crate";
}

static bool Same(const std::vector<std::size_t> & values, std::initializer_list<std::size_t> expected)
{
    return values == std::vector<std::size_t>(expected);
}

static bool SameAreas(const std::vector<int> & values, std::initializer_list<int> expected)
{
    return values == std::vector<int>(expected);
}

static bool SectionPlanning()
{
    const ProcFile proc = SectionProc();
    const std::vector<MapEntity> entities = SectionFixture();
    SectionPlan plan;
    std::string error;
    bool passed = Check(SameAreas(BoundsInAreas(proc, { 150.0f, -1.0f, 1.0f }, { 250.0f, 1.0f, 2.0f }), { 1, 2 }), "a box reaches the areas it spans");
    passed = Check(BoundsInAreas(proc, { 50.0f, 0.0f, -90.0f }, { 60.0f, 1.0f, -10.0f }).empty(), "a box in solid reaches no area") && passed;
    passed = Check(entities.size() == 21 &&
                       PlanSections(proc, entities, kSectionScript, { "d12", "d34" }, SectionBounds, SectionClassHasModel, plan, error),
                   "the test map plans") && passed;

    if (!passed)
    {
        std::fprintf(stderr, "  %s\n", error.c_str());
        return false;
    }

    // The start's areas first, then each cut's far side in job order.
    passed = Check(plan.sections.size() == 3 && SameAreas(plan.sections[0].areas, { 2, 3 }) && SameAreas(plan.sections[1].areas, { 0, 1 }) &&
                       SameAreas(plan.sections[2].areas, { 4 }), "the sections in the player's order") && passed;
    passed = Check(SameAreas(plan.sections[0].fringe, { 1, 4 }) && SameAreas(plan.sections[1].fringe, { 2 }) &&
                       SameAreas(plan.sections[2].fringe, { 3 }), "each section's fringe is the area past its cut doors") && passed;
    passed = Check(plan.cuts.size() == 2 && plan.cuts[0].portal == 1 && Same(plan.cuts[0].entities, { 2, 3 }) &&
                       plan.cuts[0].sections == std::array<std::size_t, 2>{ 1, 0 } && plan.cuts[1].portal == 3 &&
                       Same(plan.cuts[1].entities, { 4 }), "a door team and a named door find their portals") && passed;
    passed = Check(Same(plan.entities[0].sections, { 0, 1, 2 }) && plan.entities[0].placement == SectionPlacement::World,
                   "worldspawn is in every section") && passed;
    passed = Check(Same(plan.entities[2].sections, { 0, 1 }) && Same(plan.entities[4].sections, { 0, 2 }), "a cut door stands in both sections") &&
             passed;
    passed = Check(plan.entities[5].placement == SectionPlacement::Origin && Same(plan.entities[5].sections, { 1 }), "an origin places an entity") &&
             passed;
    passed = Check(plan.entities[7].placement == SectionPlacement::Links && Same(plan.entities[7].sections, { 1, 2 }),
                   "an entity without an origin takes its links' sections") && passed;
    passed = Check(plan.entities[8].placement == SectionPlacement::Origin, "a missing mesh model falls back to the origin") && passed;
    passed = Check(plan.entities[9].placement == SectionPlacement::Near && Same(plan.entities[9].sections, { 1 }),
                   "an origin in solid is placed by the box around it") && passed;
    passed = Check(Same(plan.entities[10].sections, { 2 }) && Same(plan.areaSections[5], { 2 }),
                   "a detached area joins its bound entity's master's section") && passed;
    passed = Check(plan.entities[12].placement == SectionPlacement::None && plan.entities[12].sections.empty(), "nothing places an orphan") &&
             passed;
    passed = Check(plan.entities[13].placement == SectionPlacement::Links && Same(plan.entities[13].sections, { 2 }),
                   "links come before the wider box, which reaches through the floor into another section") && passed;
    passed = Check(plan.entities[14].placement == SectionPlacement::Near && Same(plan.entities[14].sections, { 0 }),
                   "the wider box places what links leave out") && passed;
    passed = Check(plan.entities[15].placement == SectionPlacement::Light && Same(plan.entities[15].sections, { 0 }),
                   "a light in solid is placed by its volume") && passed;
    passed = Check(Same(plan.entities[17].sections, { 1, 2 }) && Same(plan.entities[17].carried, { 1 }) &&
                       Same(plan.entities[18].sections, { 1, 2 }) && Same(plan.entities[18].carried, { 1 }) && plan.entities[16].carried.empty(),
                   "a model-less entity named across a cut is carried, with what it names") && passed;
    passed = Check(Same(plan.entities[6].sections, { 2 }) && plan.entities[6].carried.empty(), "a GUI parm names no entity") && passed;

    // The entry starts: past each door in the area the player comes from, facing the door.
    const auto At = [](const SectionInfo & info, float x, float yaw)
    {
        return std::fabs(info.start[0] - x) < 1e-3f && std::fabs(info.start[1]) < 1e-3f && std::fabs(info.start[2] - 1.0f) < 1e-3f &&
               std::fabs(info.yaw - yaw) < 1e-3f;
    };

    passed = Check(plan.sections[0].entry == SectionInfo::kNoEntry && plan.sections[1].entry == 0 && At(plan.sections[1], 248.0f, 180.0f) &&
                       plan.sections[2].entry == 1 && At(plan.sections[2], 352.0f, 0.0f),
                   "each later section starts past its entry door, facing it") && passed;

    // t1 (section 1) targets light_far (2) and calls open_far; the relay spawns in 1 and 2.
    bool targetCrossing = false;
    bool relayCrossing = false;

    for (const SectionReference & reference : plan.crossings)
    {
        targetCrossing = targetCrossing || (reference.from == 5 && reference.to == 6 && reference.kind == SectionReferenceKind::Target &&
                                            Same(reference.missing, { 1 }));
        relayCrossing = relayCrossing || (reference.from == 7 && reference.to == 6 && Same(reference.missing, { 1 }));
    }

    bool modelCrossing = false;
    bool guiCrossing = false;

    for (const SectionReference & reference : plan.crossings)
    {
        modelCrossing = modelCrossing || (reference.from == 19 && reference.to == 20 && reference.kind == SectionReferenceKind::Other &&
                                          Same(reference.missing, { 1 }));
        guiCrossing = guiCrossing || (reference.from == 19 && reference.to == 6);
    }

    passed = Check(targetCrossing && relayCrossing, "targets into another section cross the cut") && passed;
    passed = Check(modelCrossing && !guiCrossing, "an entity with a model named across a cut stays a crossing") && passed;

    // Each section's entities: worldspawn, its own in map order, and a later section's start.
    const std::vector<MapEntity> first = SectionEntities(entities, plan, 0);
    const std::vector<MapEntity> second = SectionEntities(entities, plan, 1);
    std::string names;

    for (const MapEntity & entity : second)
    {
        names += entity.String("name") + ",";
    }

    passed = Check(first.size() > 1 && first[1].String("name") == "start" && first.back().String("name") != kSectionStartName,
                   "the first section keeps the map's player start") && passed;
    passed = Check(names == ",door_a,door_b,t1,relay,obj,cam,aim,talk,ps2_section_start," &&
                       second.back().String("classname") == "info_player_start" && second.back().String("origin") == "248 0 1" &&
                       second.back().String("angle") == "180",
                   "a later section's entities end with its entry start") && passed;
    std::vector<std::uint8_t> cooked;
    map::View view;
    const char * reason = "";
    passed = Check(WriteCookedMap(second, 0x12345678U, cooked, error) && TargetValidate(cooked, view, reason) &&
                       view.header->entityCount == second.size() && view.header->geometryCrc == 0x12345678U,
                   "a section's entities cook for the target's validator") && passed;
    passed = Check(plan.functions.size() == 2 && plan.functions[0].name == "map_test::open_far" && Same(plan.functions[0].named, { 6 }) &&
                       Same(plan.functions[0].sections, { 2 }) && Same(plan.functions[0].callers, { 5 }),
                   "a script function, what it names and who calls it") && passed;
    passed = Check(plan.functions.size() == 2 && plan.functions[1].name == "map_test::both" && Same(plan.functions[1].named, { 5, 6 }) &&
                       Same(plan.functions[1].sections, { 1, 2 }), "a function naming two sections, a string included") && passed;

    // Lights nothing names stay unspawned; one with a model or a sound, named by an entity or the
    // script, or bound to a mover or joint (it moves, so the bake leaves it out), spawns.
    const std::vector<MapEntity> lit = SectionFixture("{ \"classname\" \"light\" \"name\" \"lit_model\" \"model\" \"models/lamp.lwo\" }\n"
                                                      "{ \"classname\" \"Light\" \"name\" \"lit_sound\" \"s_shader\" \"hum\" }\n"
                                                      "{ \"classname\" \"light\" \"name\" \"lit_script\" }\n"
                                                      "{ \"classname\" \"light\" \"name\" \"lit_string\" }\n"
                                                      "{ \"classname\" \"light\" \"name\" \"lit_bound\" \"bind\" \"swing_1\" }\n"
                                                      "{ \"classname\" \"light\" \"name\" \"lit_joint\" \"bindToJoint\" \"head\" }\n");
    const std::vector<bool> unspawned = UnspawnedLights(lit, "void f() { $LIT_SCRIPT.On(); sys.getEntity(\"lit_string\"); }");
    passed = Check(unspawned.size() == 27 && !unspawned[6] && unspawned[9] && unspawned[12] && unspawned[15] && !unspawned[0] && !unspawned[1] &&
                       !unspawned[21] && !unspawned[22] && !unspawned[23] && !unspawned[24] && !unspawned[25] && !unspawned[26] &&
                       Same(plan.entities[9].sections, { 1 }) &&
                       plan.unspawned.size() == entities.size() && plan.unspawned[9],
                   "lights nothing names stay unspawned") && passed;

    // Refusals.
    enum class Change
    {
        None,
        Loop,
        FlatDoor
    };

    const auto Refused = [&proc, &entities](std::vector<std::string> cuts, const char * extra, Change change)
    {
        ProcFile changed = proc;

        if (change == Change::Loop)
        {
            ProcPortal portal;
            portal.areas[0] = 0;
            portal.areas[1] = 3;
            portal.points = { { 50.0f, 500.0f, 0.0f }, { 60.0f, 500.0f, 0.0f }, { 60.0f, 500.0f, 10.0f } };
            changed.portals.push_back(portal);
        }

        // The door's portal lying flat: nowhere to stand past it.
        if (change == Change::FlatDoor)
        {
            changed.portals[1].points = { { 150.0f, -50.0f, 50.0f }, { 250.0f, -50.0f, 50.0f }, { 250.0f, 50.0f, 50.0f }, { 150.0f, 50.0f, 50.0f } };
        }

        SectionPlan refused;
        std::string refusal;
        const bool planned = PlanSections(changed, extra[0] == '\0' ? entities : SectionFixture(extra), kSectionScript, cuts, SectionBounds,
                                          SectionClassHasModel, refused, refusal);
        return !planned && !refusal.empty();
    };

    passed = Check(Refused({ "nope" }, "", Change::None), "a door the map lacks is refused") && passed;
    passed = Check(Refused({ "d12", "door_a" }, "", Change::None), "two cuts at one portal are refused") && passed;
    passed = Check(Refused({ "d12", "D12" }, "", Change::None), "a repeated cut is refused") && passed;
    passed = Check(Refused({ "d12" }, "", Change::Loop), "a door a loop of portals bridges is refused") && passed;
    passed = Check(Refused({ "d12" }, "", Change::FlatDoor), "an entry door with nowhere to stand past it is refused") && passed;
    passed = Check(Refused({ "nob" }, "{ \"classname\" \"func_door\" \"name\" \"nob_1\" \"team\" \"nob\" \"origin\" \"200 0 0\" }\n",
                           Change::None),
                   "a door without model bounds is refused") && passed;
    passed = Check(Refused({ "d12" }, "{ \"classname\" \"func_static\" \"name\" \"bad\" \"model\" \"models/bad.lwo\" }\n", Change::None),
                   "a malformed mesh model is refused") && passed;
    return passed;
}

// Declarations of several types, an entityDef without its keyword, a repeated class, an inherit loop
// and a block left open that swallows the rest of the file.
static const char kDefText[] = "/* a comment { */\n"
                               "table snap { { 0, 1 } }\n"
                               "entityDef base_thing { \"model\" \"models/x.lwo\" \"editor_usage\" \"a { brace\" }\n"
                               "entityDef child { \"inherit\" \"base_thing\" \"spawnclass\" \"idThing\" }\n"
                               "entityDef camera { \"spawnclass\" \"idCameraView\" } // a comment\n"
                               "default_typed { \"inherit\" \"camera\" }\n"
                               "entityDef CHILD { \"model\" \"\" }\n"
                               "entityDef loop_a { \"inherit\" \"loop_b\" }\n"
                               "entityDef loop_b { \"inherit\" \"loop_a\" }\n"
                               "export fred {\n"
                               "    options -prefix X_\n"
                               "model m { mesh models/m.md5mesh }\n"
                               "entityDef swallowed { \"model\" \"y\" }\n";

// A triangle face of the collision fixture: vertices 3k..3k+2, edges 3k+1..3k+3 (some run backwards),
// flat at height z over x in [x0, x1].
static void AddCollisionTriangle(CollisionModel & model, std::int32_t material, float x0, float x1, float z)
{
    const std::int32_t first = static_cast<std::int32_t>(model.vertices.size());

    for (const float x : { x0, x1, x0 })
    {
        CollisionVertex vertex;
        vertex.point = { x, x == x0 && model.vertices.size() % 3 == 2 ? 10.0f : 0.0f, z };
        model.vertices.push_back(vertex);
    }

    for (std::int32_t corner = 0; corner < 3; ++corner)
    {
        CollisionEdge edge;
        edge.vertices = { first + corner, first + (corner + 1) % 3 };
        edge.internal = static_cast<std::uint16_t>(corner == 1 ? 1 : 0);
        edge.users = 1;
        model.edges.push_back(edge);
    }

    CollisionPolygon polygon;
    polygon.material = material;
    polygon.bounds = { x0, 0.0f, z, x1, 10.0f, z };
    polygon.contents = 1;
    polygon.plane = { 0.0f, 0.0f, 1.0f, -z };
    const std::int32_t edge = static_cast<std::int32_t>(model.edges.size()) - 3;
    polygon.edges = { edge, -(edge + 1), edge + 2 };
    model.polygons.push_back(std::move(polygon));
}

static CollisionBrush CollisionFixtureBrush(std::int32_t material, float x0, float x1)
{
    CollisionBrush brush;
    brush.material = material;
    brush.bounds = { x0, 0.0f, -10.0f, x1, 10.0f, 0.0f };
    brush.contents = 1;
    brush.planes = { { 0.0f, 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, -1.0f, -10.0f } };
    return brush;
}

// The section fixture's collision: a world model with faces over areas 0 (x 20-30), 1-3 (x 220-280)
// and 4 (x 470-480) and one deep in the floor's solid, brushes under areas 0 and 4, and a tree whose
// first child holds only area 4's; then door_a's inline model and one nothing names.
static CollisionFile CollisionFixture()
{
    CollisionFile file;
    file.crc = 0x8B89B51CU;
    file.fileId = "CM";
    file.fileVersion = "1.00";
    CollisionModel world;
    world.name = "worldMap";
    world.timestamp = 1344544377;
    world.bounds = { 0.0f, 0.0f, -500.0f, 500.0f, 10.0f, 0.0f };
    world.contents = 1;
    world.internalEdges = 4;
    world.materials = { "m0", "m1", "m2", "" };
    world.edges.emplace_back();
    AddCollisionTriangle(world, 0, 20.0f, 30.0f, 0.0f);
    AddCollisionTriangle(world, 1, 220.0f, 280.0f, 0.0f);
    AddCollisionTriangle(world, 2, 470.0f, 480.0f, 0.0f);
    AddCollisionTriangle(world, 3, 20.0f, 30.0f, -500.0f);
    world.brushes = { CollisionFixtureBrush(0, 20.0f, 30.0f), CollisionFixtureBrush(2, 470.0f, 480.0f) };
    world.nodes.resize(7);
    world.nodes[0] = { 0, 250.0f, {}, {}, { 1, 4 } };
    world.nodes[1] = { 0, 475.0f, {}, {}, { 2, 3 } };
    world.nodes[2] = { -1, 0.0f, { 2 }, {}, { -1, -1 } };
    world.nodes[3] = { -1, 0.0f, {}, { 1 }, { -1, -1 } };
    world.nodes[4] = { 0, 100.0f, {}, {}, { 5, 6 } };
    world.nodes[5] = { -1, 0.0f, { 1 }, {}, { -1, -1 } };
    world.nodes[6] = { -1, 0.0f, { 3, 0 }, { 0 }, { -1, -1 } };
    file.models.push_back(world);

    for (const char * name : { "door_a", "prop_inline" })
    {
        CollisionModel model;
        model.name = name;
        model.materials = { "m1" };
        model.edges.emplace_back();
        AddCollisionTriangle(model, 0, 196.0f, 204.0f, 50.0f);
        model.nodes = { { -1, 0.0f, { 0 }, {}, { -1, -1 } } };
        file.models.push_back(model);
    }

    return file;
}

static bool CollisionFiles()
{
    const CollisionFile file = CollisionFixture();
    const std::vector<std::uint8_t> bytes = WriteCollisionFile(file);
    CollisionFile read;
    std::string error;
    bool passed = Check(ParseCollisionFile(bytes, read, error) && read.models.size() == 3 && read.models[0].polygons.size() == 4 &&
                            read.models[0].nodes.size() == 7 && read.models[0].polygonRecordBytes == 60 && WriteCollisionFile(read) == bytes,
                        "a collision file round trips");

    if (!passed)
    {
        std::fprintf(stderr, "  %s\n", error.c_str());
    }

    // Header: count, empty map name, CRC, "CM", "1.00"; the first model's magic follows.
    passed = Check(ReadBe32(bytes.data()) == 3 && ReadBe32(bytes.data() + 8) == 0x8B89B51CU && ReadBe32(bytes.data() + 26) == 0x424F0064U,
                   "a collision file's header follows idFile's order") && passed;

    // The refusal's message when the file is refused, else empty.
    const auto Refused = [&bytes](std::size_t offset, std::uint8_t value, bool truncate)
    {
        std::vector<std::uint8_t> broken = bytes;

        if (truncate)
        {
            broken.resize(broken.size() - 1);
        }
        else
        {
            broken[offset] = value;
        }

        CollisionFile ignored;
        std::string refusal;
        return ParseCollisionFile(broken, ignored, refusal) ? std::string() : refusal;
    };
    const auto Says = [](const std::string & refusal, const char * text)
    {
        return refusal.find(text) != std::string::npos;
    };

    passed = Check(Says(Refused(0, 0, true), "truncated") && Says(Refused(26, 0x41, false), "not a binary collision model"),
                   "a truncated collision file or a bad model magic is refused") && passed;

    // The world model's polygon memory, its first edge of the first face, and its node count.
    const std::size_t counts = 26 + 4 + 8 + 4 + 8 + 24 + 4 + 1;
    // 12 vertices of 24 bytes, the dummy edge and 12 more of 36.
    const std::size_t polygonMemory = counts + 44 + 12 * 24 + 13 * 36;
    passed = Check(Says(Refused(polygonMemory + 3, 61, false), "polygon memory"), "polygon memory that does not divide into its polygons is refused") &&
             passed;
    passed = Check(Says(Refused(counts + 16 + 3, 9, false), "disagree with its tree"), "counts that disagree with the tree are refused") && passed;
    const std::size_t firstEdge = polygonMemory + 12 + (4 + 2) * 3 + 4 + 8 + 24 + 8 + 16;
    passed = Check(Says(Refused(firstEdge + 3, 99, false), "missing edge"), "a face naming a missing edge is refused") && passed;

    // Section 1 of the fixture plays in areas 0 and 1.
    const ProcFile proc = SectionProc();
    const std::vector<MapEntity> entities = SectionFixture();
    SectionPlan plan;
    passed = Check(PlanSections(proc, entities, kSectionScript, { "d12", "d34" }, SectionBounds, SectionClassHasModel, plan, error), "the fixture plans") &&
             passed;
    std::vector<bool> areas(6, false);
    areas[0] = true;
    areas[1] = true;
    CollisionFile cut;
    passed = Check(SectionCollision(read, proc, entities, plan, 1, areas, cut, error), "a section's collision cuts") && passed;

    if (cut.models.size() != 2)
    {
        return Check(false, "a section keeps the world and its entities' inline models");
    }

    const CollisionModel & world = cut.models[0];
    passed = Check(cut.crc == file.crc && cut.models[1].name == "door_a", "a section keeps the CRC and its entities' inline models only") && passed;
    passed = Check(world.polygons.size() == 3 && world.brushes.size() == 1 && world.materials == std::vector<std::string>{ "m0", "m1", "" } &&
                       world.polygons[2].material == 2 && world.polygons[1].material == 1,
                   "faces and brushes reaching a kept area, or no area, stay with their materials") && passed;
    passed = Check(world.edges.size() == 10 && world.vertices.size() == 9 && world.polygons[1].edges == std::vector<std::int32_t>{ 4, -5, 6 } &&
                       world.edges[5].internal == 1 && world.edges[5].vertices == std::array<std::int32_t, 2>{ 4, 5 } &&
                       world.bounds == file.models[0].bounds,
                   "edges and vertices are renumbered with their flags, the bounds kept") && passed;
    passed = Check(world.nodes.size() == 5 && world.nodes[1].planeType == -1 && world.nodes[1].polygons.empty() && world.nodes[0].children[1] == 2 &&
                       world.nodes[4].polygons == std::vector<std::int32_t>{ 2, 0 } && world.nodes[4].brushes == std::vector<std::int32_t>{ 0 },
                   "a subtree keeping nothing becomes a leaf") && passed;
    const std::vector<std::uint8_t> cutBytes = WriteCollisionFile(cut);
    CollisionFile reread;
    passed = Check(ParseCollisionFile(cutBytes, reread, error), "a section's collision reads back") && passed;
    return passed;
}

// The AAS fixture over the section fixture's row: a tree cutting x at 100 and 400 into areas 1, 2 and
// 3, each with a floor face (four edges), a wall face between areas 2 and 3, and reachabilities 1-2,
// 2-1, 2-3 (special, one pair) and 3-2.
static AasFile AasFixture()
{
    namespace aas = ps2::game::aas;
    AasFile file;
    file.crc = 0x8B89B51CU;
    file.settings.boundingBoxCount = 1;
    const float box[6] = { -24.0f, -24.0f, 0.0f, 24.0f, 24.0f, 82.0f };
    std::memcpy(file.settings.boundingBoxes[0], box, sizeof(box));
    file.planes = { { 0.0f, 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, -100.0f }, { 1.0f, 0.0f, 0.0f, -400.0f } };
    file.nodes = { { 0, 0, { 0, 0 } }, { 1, 0, { 2, -1 } }, { 2, 0, { -3, -2 } } };
    file.edges.push_back({ { 0, 0 } });
    file.faces.push_back({});
    file.areas.push_back({});

    // A square floor face of four edges for each area, over x in [x0, x0 + 40].
    for (const float x0 : { 40.0f, 240.0f, 440.0f })
    {
        const std::int32_t firstVertex = static_cast<std::int32_t>(file.vertices.size());
        const std::int32_t firstEdge = static_cast<std::int32_t>(file.edgeIndex.size());

        for (const std::array<float, 2> corner : { std::array<float, 2>{ x0, 0.0f }, { x0 + 40.0f, 0.0f }, { x0 + 40.0f, 40.0f }, { x0, 40.0f } })
        {
            file.vertices.push_back({ corner[0], corner[1], 1.0f });
        }

        for (std::int32_t corner = 0; corner < 4; ++corner)
        {
            file.edgeIndex.push_back(static_cast<std::int32_t>(file.edges.size()));
            file.edges.push_back({ { firstVertex + corner, firstVertex + (corner + 1) % 4 } });
        }

        const std::int16_t area = static_cast<std::int16_t>(file.areas.size());
        file.faces.push_back({ 0, 4, 4, firstEdge, { area, 0 } });
        file.areas.push_back({ 1, static_cast<std::int32_t>(file.faceIndex.size()), 64, 1, 1, static_cast<std::int16_t>(area - 1), 0 });
        file.faceIndex.push_back(static_cast<std::int32_t>(file.faces.size()) - 1);
    }

    // The wall between areas 2 and 3 (no edges, as id's non-floor faces have none).
    file.faces.push_back({ 2, 1, 0, 0, { 2, 3 } });
    file.faceIndex.insert(file.faceIndex.begin() + 2, 4);
    file.areas[2].numFaces = 2;
    file.areas[3].firstFace = 3;
    file.faceIndex.push_back(-4);
    file.areas[3].numFaces = 2;

    const auto Reach = [](std::int16_t to, std::int32_t edge, std::uint32_t pairs)
    {
        aas::Reach reach{};
        reach.travelType = pairs != 0 ? aas::kSpecialTravel : 2;
        reach.toAreaNum = to;
        reach.travelTime = 10;
        reach.edgeNum = edge;
        reach.pairCount = pairs;
        return reach;
    };

    file.reaches = { Reach(2, 2, 0), Reach(1, 5, 0), Reach(3, -6, 1), Reach(2, 9, 0) };
    file.areas[1].reachCount = 1;
    file.areas[2].reachCount = 2;
    file.areas[3].reachCount = 1;
    file.pairs = { { "on_activate", "open" } };
    file.portals.push_back({});
    file.clusters = { {}, { 3, 3, 0, 0 } };
    return file;
}

static bool AasSections()
{
    namespace aas = ps2::game::aas;
    const AasFile file = AasFixture();
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint8_t> again;
    AasFile read;
    std::string error;
    bool passed = Check(WriteD3as(file, bytes, error) && ReadD3as(bytes, read, error) && WriteD3as(read, again, error) && again == bytes &&
                            read.pairs == file.pairs && read.fileExtension == "aas48",
                        "a D3AS file reads back and writes again byte for byte");

    if (!passed)
    {
        std::fprintf(stderr, "  %s\n", error.c_str());
        return false;
    }

    // The section plays in render area 0: AAS areas 1 and 2 reach it with the box, area 3 does not.
    const ProcFile proc = SectionProc();
    std::vector<bool> areas(6, false);
    areas[0] = true;
    AasFile cut;
    std::size_t kept = 0;
    passed = Check(SectionAas(read, proc, areas, cut, kept, error) && WriteD3as(cut, again, error), "a section's AAS cuts and validates") && passed;
    passed = Check(kept == 3 && cut.areas.size() == 4 && cut.areas[3].numFaces == 0 && cut.areas[3].reachCount == 0 && cut.areas[3].flags == 0 &&
                       cut.areas[3].cluster == 1 && cut.areas[3].clusterAreaNum == 2,
                   "an area past the section keeps its index and cluster, and nothing else") && passed;
    passed = Check(cut.reaches.size() == 2 && cut.areas[2].reachCount == 1 && cut.reaches[1].toAreaNum == 1 && cut.pairs.empty(),
                   "reachabilities into the dropped area go, with their pairs") && passed;
    passed = Check(cut.faces.size() == 4 && cut.faceIndex == std::vector<std::int32_t>{ 1, 2, 3 } && cut.faces[3].areas[1] == 3 &&
                       cut.edges.size() == 9 && cut.vertices.size() == 8 && cut.reaches[1].edgeNum == 5 && cut.edgeIndex.size() == 8 &&
                       cut.nodes.size() == file.nodes.size() && cut.planes.size() == file.planes.size() && cut.clusters.size() == 2,
                   "faces, edges and vertices only the dropped area used go; the tree and clusters stay") && passed;
    return passed;
}

static bool EntityDefReading()
{
    EntityDefs defs;
    std::string error;
    bool passed = Check(ParseEntityDefs(kDefText, defs, error), "the def text parses");
    const std::string * const model = FindEntityDefKey(defs, "Child", "model");
    const std::string * const spawnClass = FindEntityDefKey(defs, "child", "spawnclass");
    const std::string * const inherited = FindEntityDefKey(defs, "default_typed", "spawnclass");
    passed = Check(model != nullptr && *model == "models/x.lwo" && spawnClass != nullptr && *spawnClass == "idThing",
                   "a class inherits its parent's keys, and its first definition holds") && passed;
    passed = Check(inherited != nullptr && *inherited == "idCameraView" && FindEntityDefKey(defs, "camera", "model") == nullptr,
                   "a declaration without a type is an entityDef") && passed;
    passed = Check(defs.count("base_thing") == 1 && defs.at("base_thing").keys.at("editor_usage") == "a { brace",
                   "a brace in a string is text") && passed;
    passed = Check(FindEntityDefKey(defs, "loop_a", "model") == nullptr, "an inherit loop ends") && passed;
    passed = Check(defs.count("swallowed") == 0 && defs.count("m") == 0 && defs.count("snap") == 0,
                   "an open block swallows the rest of the file; other types are skipped") && passed;
    EntityDefs bad;
    passed = Check(!ParseEntityDefs("entityDef x { \"model\" \"open", bad, error) && !error.empty(), "an unterminated string is refused") &&
             passed;
    return passed;
}

// A character and its classes: the meshes and skins the walk finds, as the game spawns them. The
// character's model declaration inherits its mesh and skin; def_head names a head model (its own
// skin); an attachment class and a weapon class bring their models; skin keys add their skins; the
// gib model adds the skeleton, and the gib piece's and the weapon's world .lwo are rigid models; a
// brush model and a missing class add nothing.
static bool ModelDefWalk()
{
    static const char kModels[] =
        "model base_npc { mesh models/md5/chars/body.md5mesh skin skins/npc_base.skin anim idle models/a.md5anim { frame 1 sound x } "
        "anim walk models/w1.md5anim | models/W2.md5anim anim pose models/a.md5anim }\n"
        "model npc_black { inherit base_npc channel torso ( *Waist ) }\n"
        "model head_black { mesh models/md5/heads/h6.md5mesh skin skins\\npcs\\head_black.skin }\n"
        "model gun_view { mesh models/md5/weapons/view.md5mesh }\n"
        "entityDef npc_black { \"model\" \"npc_black\" }\n";
    static const char kDefs[] =
        "entityDef npc_black { \"model\" \"npc_black\" \"def_head\" \"head_black\" \"def_attach\" \"flashlight\" "
        "\"def_weapon0\" \"weapon_gun\" \"skin_alt\" \"skins/npc_alt\" \"def_attach2\" \"missing_class\" "
        "\"model_gib\" \"models/md5/chars/skeleton.md5mesh\" \"def_dropGibItem1\" \"gib_head\" }\n"
        "entityDef gib_head { \"model\" \"models/gibs/Head.lwo\" }\n"
        "entityDef flashlight { \"model\" \"models/md5/items/flashlight.md5mesh\" }\n"
        "entityDef weapon_gun { \"model_view\" \"gun_view\" \"model_world\" \"models/gun.lwo\" }\n";
    ModelDefs models;
    EntityDefs defs;
    std::string error;
    bool passed = Check(ParseModelDefs(kModels, models, error) && ParseEntityDefs(kDefs, defs, error), "model and entity defs parse");
    passed = Check(models.size() == 4 && ModelMesh(models, "npc_black") == "models/md5/chars/body.md5mesh" &&
                       ModelSkin(models, "NPC_Black") == "skins/npc_base.skin" && ModelMesh(models, "models/x.lwo").empty(),
                   "a model declaration's mesh and skin come through its parent") && passed;
    const std::vector<std::string> expectAnims = { "models/a.md5anim", "models/w1.md5anim", "models/W2.md5anim", "models/a.md5anim" };
    passed = Check(models.count("base_npc") == 1 && models.at("base_npc").anims == expectAnims && models.at("npc_black").anims.empty(),
                   "a model declaration lists each anim's files, '|' joining several, its frame block skipped") && passed;

    std::vector<std::string> meshes;
    std::vector<std::string> skins;
    std::vector<std::string> rigid;
    AddClassMeshes(defs, models, EntityDefKeys(defs, "npc_black"), meshes, skins, &rigid);
    const std::vector<std::string> expectMeshes = { "models/md5/chars/body.md5mesh", "models/md5/chars/skeleton.md5mesh", "models/md5/heads/h6.md5mesh",
                                                    "models/md5/items/flashlight.md5mesh", "models/md5/weapons/view.md5mesh" };
    std::sort(meshes.begin(), meshes.end());
    std::sort(skins.begin(), skins.end());
    std::sort(rigid.begin(), rigid.end());
    passed = Check(meshes == expectMeshes, "a class's model, gib model, head, attachments and weapons give their meshes") && passed;
    passed = Check(rigid == std::vector<std::string>{ "models/gibs/head.lwo", "models/gun.lwo" }, "the mesh models of the classes it spawns give the rigid models") &&
             passed;
    passed = Check(skins == std::vector<std::string>{ "skins/npc_alt", "skins/npc_base.skin", "skins\\npcs\\head_black.skin" },
                   "their models' skins and the skin keys give the skins") && passed;
    return passed;
}

// Particle and fx declarations: a particle system's stage materials (each stage's, quoted or bare, its
// other words skipped), an fx's models and particles; another declaration type, a declaration defined
// twice (the first kept) and an entityDef in the same text add nothing.
static bool ParticleDeclValues()
{
    static const char kParticles[] =
        "particle Steam { { count 10 material textures/particles/SmokePuff time 1.5 } { material \"textures/particles/drop2\" size { 1 to 2 } } }\n"
        "particle steam { { material textures/other } }\n"
        "table material_like { { 0, 1 } }\n"
        "entityDef emitter { \"model\" \"steam.prt\" }\n";
    static const char kFx[] = "fx fx/Sparks { { delay 0 light \"lights/x\", 1, 1, 1, 96 } { model \"sparks.prt\" } { particle \"Fire.prt\" } }\n";
    std::map<std::string, std::vector<std::string> > particles;
    std::map<std::string, std::vector<std::string> > effects;
    std::string error;
    bool passed = Check(ParseDeclValues(kParticles, "particle", { "material" }, particles, error) &&
                            ParseDeclValues(kFx, "fx", { "model", "particle" }, effects, error),
                        "particle and fx declarations parse");
    passed = Check(particles.size() == 1 && particles["steam"] == std::vector<std::string>{ "textures/particles/smokepuff", "textures/particles/drop2" },
                   "a particle system's stage materials, its first definition kept") && passed;
    passed = Check(effects.size() == 1 && effects["fx/sparks"] == std::vector<std::string>{ "sparks.prt", "fire.prt" }, "an fx's models and particles") &&
             passed;
    return passed;
}

// A map's entity quads: written sorted by lowercased entity, read back in place, an entity's run found
// by name; a bad kind, a tampered byte and a negative spread are refused.
static bool EntityQuadFiles()
{
    namespace quads = ps2::renderer::quads;
    std::vector<quads::QuadSource> sources(3);
    sources[0].entity = "Func_Static_9";
    sources[0].material = "textures/sfx/flare";
    sources[0].kind = quads::kFlare;
    sources[0].spread = 16.0f;
    sources[0].corners = { { { 0, 0, 0 }, { 0, 8, 0 }, { 0, 8, 8 }, { 0, 0, 8 } } };
    sources[1].entity = "door_1";
    sources[1].material = "models/doorlock";
    sources[2] = sources[0];
    sources[2].spread = 4.0f;
    std::vector<std::uint8_t> file;
    std::string error;
    quads::View view;
    const char * refused = nullptr;
    bool passed = Check(quads::Write(sources, file, error) && quads::Validate(file.data(), file.size(), view, refused) && view.header->quadCount == 3,
                        "an entity quad file round-trips");
    std::uint32_t first = 0;
    const std::uint32_t count = passed ? quads::FindEntity(view, "func_static_9", first) : 0U;
    passed = Check(count == 2 && first == 1 && view.quads[1].spread == 16.0f && view.quads[2].spread == 4.0f && view.quads[1].kind == quads::kFlare &&
                       quads::FindEntity(view, "door_1", first) == 1 && first == 0 && quads::FindEntity(view, "missing", first) == 0,
                   "an entity's quads are found in their order by its lowercased name") && passed;

    std::vector<std::uint8_t> tampered = file;
    tampered.back() ^= 1U;
    passed = Check(!quads::Validate(tampered.data(), tampered.size(), view, refused), "a tampered quad file is refused") && passed;
    sources[1].kind = 7;
    passed = Check(!quads::Write(sources, file, error), "a quad of no known kind is refused") && passed;
    sources[1].kind = quads::kPlain;
    sources[1].spread = -1.0f;
    passed = Check(!quads::Write(sources, file, error), "a negative spread is refused") && passed;
    return passed;
}

// A map's skin table: written sorted, read back in place, found by name; a wildcard remap; a name
// given twice, a tampered byte, names out of order and a string past the block are refused.
static bool SkinTables()
{
    namespace skins = ps2::game::skins;
    std::vector<skins::SkinSource> sources = { { "skins/z_last", { { "", "textures/common/nodraw" } } },
                                               { "skins/a_first", { { "models/a", "models/a_b" }, { "models/c", "models/c_b" } } } };
    std::vector<std::uint8_t> file;
    std::string error;
    skins::View view;
    const char * refused = nullptr;
    bool passed = Check(skins::Write(sources, file, error) && skins::Validate(file.data(), file.size(), view, refused) && view.header->skinCount == 2 &&
                            view.header->remapCount == 3,
                        "a skin table writes and validates");
    const skins::SkinRecord * first = skins::Find(view, "skins/a_first");
    const skins::SkinRecord * last = skins::Find(view, "skins/z_last");
    passed = Check(first != nullptr && first->remapCount == 2 && std::string(view.strings + view.remaps[first->firstRemap + 1].to) == "models/c_b" &&
                       last != nullptr && view.remaps[last->firstRemap].from == skins::kWildcard && skins::Find(view, "skins/m") == nullptr,
                   "skins are found by name with their remaps, a wildcard's from left empty") && passed;

    std::vector<skins::SkinSource> twice = sources;
    twice.push_back(sources[0]);
    passed = Check(!skins::Write(twice, file, error), "a skin named twice is refused") && passed;

    passed = skins::Write(sources, file, error) && passed;
    std::vector<std::uint8_t> tampered = file;
    tampered.back() ^= 1U;
    passed = Check(!skins::Validate(tampered.data(), tampered.size(), view, refused), "a tampered byte fails the checksum") && passed;

    // The second skin's name offset pointing past the strings, the checksum made good again.
    std::vector<std::uint8_t> past = file;
    WriteLe32(past.data() + skins::kHeaderBytes + 12, 0xFFFFU);
    WriteLe32(past.data() + 20, Fnv1a32(std::span<const std::uint8_t>(past).subspan(skins::kHeaderBytes)));
    passed = Check(!skins::Validate(past.data(), past.size(), view, refused), "a name outside the strings is refused") && passed;

    // The two skins' records swapped: names out of order.
    std::vector<std::uint8_t> unordered = file;
    std::swap_ranges(unordered.begin() + skins::kHeaderBytes, unordered.begin() + skins::kHeaderBytes + 4, unordered.begin() + skins::kHeaderBytes + 12);
    WriteLe32(unordered.data() + 20, Fnv1a32(std::span<const std::uint8_t>(unordered).subspan(skins::kHeaderBytes)));
    passed = Check(!skins::Validate(unordered.data(), unordered.size(), view, refused), "names out of order are refused") && passed;
    return passed;
}

} // namespace

int main()
{
    bool passed = RoundTrip();
    passed = Refusals() && passed;
    passed = CrcReaders() && passed;
    passed = AasRoundTrip() && passed;
    passed = AasSpecialAndRefusals() && passed;
    passed = SectionPlanning() && passed;
    passed = EntityDefReading() && passed;
    passed = ModelDefWalk() && passed;
    passed = ParticleDeclValues() && passed;
    passed = EntityQuadFiles() && passed;
    passed = SkinTables() && passed;
    passed = CollisionFiles() && passed;
    passed = AasSections() && passed;

    if (!passed)
    {
        return 1;
    }

    std::puts("Map, AAS and section plan tests passed.");
    return 0;
}

// ================================================================================================
// File: map_data.cpp
// Brief: ps2_mapdata MAP loads a map's game data step by step as idGameLocal::LoadMap and
// idCommonLocal::ExecuteMapChange do (the map's resource container, its cooked entities, the
// collision models from the retail .bcm, every cooked AAS type), and
// prints the allocation ledgers after each step, the step's peak included; then it frees all of it
// in MapShutdown's order. ps2_verifyAAS MAP loads each AAS type both from its cooked file and
// through id's text parse, and compares every table. ps2_mapspawn MAP [FRAMES] runs the map change
// ExecuteMapChange makes (the cooked render world into Common's, then InitFromNewMap, which spawns
// every entity and the player), runs game frames with empty usercmds and shuts the map down, with
// the ledgers after each step; with verifyanims it compares the md5 animations' frames, read on first
// use, with id's whole read, with guis it lists the window GUIs and checks that paging one out
// and in leaves it unchanged, with collision it reports the collision models, with
// verifycollision it checks collapsing their trees against id's, with collisionhash it hashes
// every collision model's answers to fixed tests, to compare two builds, and with cliphash the clip
// world's answers around the folded entities, to compare a spawn with and without folding; section N
// spawns one section of a sectioned map (its cooked <map>.sectionN.d3me, .bcm, .aas48.d3as and .d3wd),
// sectionhash hashes the world model's answers to tests inside it and aashash its AAS's routes. Debug
// builds only: they
// measure and check, and the game's own load replaces them.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/map_data.h"

#if PS2_D3BFG_DEBUG

#include "ps2/game/folded_statics.h"
#include "ps2/game/gui_residency.h"
#include "ps2/map_section.h"
#include "ps2/renderer/world.h"
#include "ps2/system/heap.h"
#include "ps2/system/lifecycle.h"
#include "ps2/system/log.h"
#include <idlib/precompiled.h>

// Kept after precompiled.h, which declares the AAS file's base class and the game's types.
#include <aas/AASFile_local.h>
#include <cm/CollisionModel_local.h>
#include <d3xp/Game_local.h>
#include <ui/Window.h>
#include <ui/UserInterfaceLocal.h>

#include <cstring>

namespace
{

// The collision file's header: a big-endian model count, the map's name as a little-endian length
// and its characters, then the big-endian CRC (idCollisionModelManagerLocal::LoadCollisionModelFile).
static constexpr int kCollisionHeaderBytes = 256;

// At most this many AAS types (aas_types' "type" keys); the retail declaration names a handful.
static constexpr int kMaxAasTypes = 16;

// Ends a step: the ledgers under PREFIX-STEP with the step's own peaks, which the next step resets,
// and MARKER_STEP with its milliseconds.
PS2_COLD_FUNC void Checkpoint(const char * step, int startMs, const char * prefix = "mapdata", const char * marker = "MAPDATA")
{
    const int elapsed = Sys_Milliseconds() - startMs;
    char label[64] = {};
    idStr::snPrintf(label, static_cast<int>(sizeof(label)), "%s-%s", prefix, step);

    ps2::system::lifecycle::PrintMemory(label);
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] %s_STEP %s ms=%d\n", marker, step, elapsed);
    ps2::system::heap::ResetPeaks();
}

// The CRC the map's .bcm was built against, read from its header alone (opening a container entry
// would read the whole 5 MB file); false when the file is missing or its header is malformed.
PS2_COLD_FUNC bool ReadCollisionCrc(const char * mapFileName, unsigned int & crc)
{
    idStrStatic<MAX_OSPATH> path = mapFileName;
    path.Insert("generated/", 0);
    path.SetFileExtension("bcm");

    byte header[kCollisionHeaderBytes] = {};
    if (fileSystem->GetFileLength(path) < kCollisionHeaderBytes ||
        !fileSystem->ReadFileRange(path, 0, header, kCollisionHeaderBytes)) [[unlikely]]
    {
        return false;
    }

    const int nameLength = header[4] | (header[5] << 8) | (header[6] << 16) | (header[7] << 24);
    if (nameLength < 0 || nameLength > kCollisionHeaderBytes - 12) [[unlikely]]
    {
        return false;
    }

    const byte * const big = header + 8 + nameLength;
    crc = (static_cast<unsigned int>(big[0]) << 24) | (static_cast<unsigned int>(big[1]) << 16) |
          (static_cast<unsigned int>(big[2]) << 8) | static_cast<unsigned int>(big[3]);
    return true;
}

// ps2_mapdata MAP: MAP as the map command takes it (game/mars_city1).
PS2_COLD_FUNC void MapData(const idCmdArgs & args)
{
    if (args.Argc() != 2) [[unlikely]]
    {
        common->Printf("usage: ps2_mapdata MAP (as the map command names it, such as game/mars_city1)\n");
        return;
    }

    if (game->IsInGame()) [[unlikely]]
    {
        common->Printf("ps2_mapdata: the game holds a map; it measures only from NOMAP\n");
        return;
    }

    idStrStatic<MAX_OSPATH> mapFileName = "maps/";
    mapFileName += args.Argv(1);
    mapFileName.SetFileExtension("map");

    idStrStatic<MAX_OSPATH> mapName = args.Argv(1);
    mapName.StripPath();

    ps2::system::heap::ResetPeaks();
    ps2::system::lifecycle::PrintMemory("mapdata-begin");

    // The map's resource container, mounted as ExecuteMapChange's BeginLevelLoad does.
    int start = Sys_Milliseconds();
    fileSystem->BeginLevelLoad(args.Argv(1), nullptr, 0);
    fileSystem->EndLevelLoad();
    Checkpoint("container", start);

    // The map's entities and geometry CRC, from its cooked D3ME (idMapFile::Parse on the PS2).
    start = Sys_Milliseconds();
    idMapFile * const mapFile = new (TAG_GAME) idMapFile;
    if (!mapFile->Parse(mapFileName)) [[unlikely]]
    {
        delete mapFile;
        fileSystem->UnloadMapResources(mapName);
        common->Printf("ps2_mapdata: could not load %s\n", mapFileName.c_str());
        return;
    }

    const unsigned int geometryCrc = mapFile->GetGeometryCRC();
    Checkpoint("entities", start);

    // The collision models, only from the cooked file: a CRC that differs would rebuild them from the
    // brushes and write a .cm and a .bcm into the package.
    unsigned int collisionCrc = 0;
    const bool haveCollision = ReadCollisionCrc(mapFile->GetName(), collisionCrc);
    const bool collision = haveCollision && collisionCrc == geometryCrc;
    if (collision)
    {
        // The map's own models; a model file's loads when a clip model names it (nothing preloads).
        start = Sys_Milliseconds();
        collisionModelManager->LoadMap(mapFile);
        Checkpoint("collision", start);
    }

    // Every AAS type the game allocates (idGameLocal::Init), loaded against the geometry CRC.
    start = Sys_Milliseconds();
    idAASFile * aas[kMaxAasTypes] = {};
    int aasTypes = 0;
    int aasLoaded = 0;
    const idDecl * const typesDecl = declManager->FindType(DECL_ENTITYDEF, "aas_types", false);
    const idDict * const types = typesDecl != nullptr ? &static_cast<const idDeclEntityDef *>(typesDecl)->dict : nullptr;
    for (const idKeyValue * kv = types != nullptr ? types->MatchPrefix("type") : nullptr;
         kv != nullptr && aasTypes < kMaxAasTypes; kv = types->MatchPrefix("type", kv))
    {
        idStrStatic<MAX_OSPATH> aasName = mapFile->GetName();
        aasName.SetFileExtension(kv->GetValue());
        aas[aasTypes] = AASFileManager->LoadAAS(aasName, geometryCrc);
        ps2::Log(ps2::LogLevel::Info, "[D3BFG] MAPDATA_AAS %s loaded=%d\n", aasName.c_str(), aas[aasTypes] != nullptr ? 1 : 0);
        aasLoaded += aas[aasTypes] != nullptr ? 1 : 0;
        ++aasTypes;
    }

    Checkpoint("aas", start);

    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] MAPDATA map=%s entities=%d geometry_crc=0x%08x collision_crc=0x%08x collision=%d aas_types=%d "
             "aas_loaded=%d\n",
             args.Argv(1), mapFile->GetNumEntities(), geometryCrc, collisionCrc, collision ? 1 : 0, aasTypes, aasLoaded);

    // Freed in MapShutdown's order: the AAS, the collision models, the map, then its container.
    start = Sys_Milliseconds();
    for (int i = 0; i < aasTypes; ++i)
    {
        if (aas[i] != nullptr)
        {
            AASFileManager->FreeAAS(aas[i]);
        }
    }

    const int aasFreed = Sys_Milliseconds();
    collisionModelManager->FreeMap();
    const int collisionFreed = Sys_Milliseconds();
    delete mapFile;
    const int mapFreed = Sys_Milliseconds();
    fileSystem->UnloadMapResources(mapName);
    const int unloaded = Sys_Milliseconds();
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] MAPDATA_FREE aas_ms=%d collision_ms=%d map_ms=%d unload_ms=%d\n", aasFreed - start,
             collisionFreed - aasFreed, mapFreed - collisionFreed, unloaded - mapFreed);
    Checkpoint("end", start);
}

// ------------------------------------------------------------------------------------------------
// ps2_verifyAAS
// ------------------------------------------------------------------------------------------------

// Two loads of one AAS file compared field by field: integers exactly; floats within a relative
// 1e-4, since the cook reads numbers to the nearest float and the EE's lexer is off in the last bits.
struct AasComparison
{
    int intMismatches = 0;
    int floatMismatches = 0;
    int floatDifferences = 0;
    float maxDelta = 0.0f;
    const char * first = "none";

    void Int(long long cooked, long long text, const char * what)
    {
        if (cooked != text)
        {
            first = intMismatches + floatMismatches == 0 ? what : first;
            ++intMismatches;
        }
    }

    void Float(float cooked, float text, const char * what)
    {
        if (std::memcmp(&cooked, &text, sizeof(float)) == 0)
        {
            return;
        }

        ++floatDifferences;
        const float delta = idMath::Fabs(cooked - text);
        const float scale = idMath::Fabs(text) > 1.0f ? idMath::Fabs(text) : 1.0f;
        maxDelta = delta > maxDelta ? delta : maxDelta;

        if (delta > 1e-4f * scale)
        {
            first = intMismatches + floatMismatches == 0 ? what : first;
            ++floatMismatches;
        }
    }

    void Vec(const idVec3 & cooked, const idVec3 & text, const char * what)
    {
        for (int i = 0; i < 3; ++i)
        {
            Float(cooked[i], text[i], what);
        }
    }

    void Bounds(const idBounds & cooked, const idBounds & text, const char * what)
    {
        Vec(cooked[0], text[0], what);
        Vec(cooked[1], text[1], what);
    }
};

PS2_COLD_FUNC void CompareReach(AasComparison & compare, const idReachability * cooked, const idReachability * text)
{
    compare.Int(cooked->travelType, text->travelType, "reach.travelType");
    compare.Int(cooked->toAreaNum, text->toAreaNum, "reach.toAreaNum");
    compare.Int(cooked->fromAreaNum, text->fromAreaNum, "reach.fromAreaNum");
    compare.Vec(cooked->start, text->start, "reach.start");
    compare.Vec(cooked->end, text->end, "reach.end");
    compare.Int(cooked->edgeNum, text->edgeNum, "reach.edgeNum");
    compare.Int(cooked->travelTime, text->travelTime, "reach.travelTime");
    compare.Int(cooked->number, text->number, "reach.number");
    compare.Int(cooked->disableCount, text->disableCount, "reach.disableCount");

    if (cooked->travelType == TFL_SPECIAL && text->travelType == TFL_SPECIAL)
    {
        const idDict & cookedDict = static_cast<const idReachability_Special *>(cooked)->dict;
        const idDict & textDict = static_cast<const idReachability_Special *>(text)->dict;
        compare.Int(cookedDict.GetNumKeyVals(), textDict.GetNumKeyVals(), "reach.dict");

        for (int i = 0; i < cookedDict.GetNumKeyVals() && i < textDict.GetNumKeyVals(); ++i)
        {
            const idKeyValue * const a = cookedDict.GetKeyVal(i);
            const idKeyValue * const b = textDict.GetKeyVal(i);
            compare.Int(a->GetKey().Cmp(b->GetKey()), 0, "reach.dict.key");
            compare.Int(a->GetValue().Cmp(b->GetValue()), 0, "reach.dict.value");
        }
    }
}

PS2_COLD_FUNC void CompareSettings(AasComparison & compare, const idAASSettings & cooked, const idAASSettings & text)
{
    compare.Int(cooked.numBoundingBoxes, text.numBoundingBoxes, "settings.numBoundingBoxes");
    for (int i = 0; i < cooked.numBoundingBoxes && i < text.numBoundingBoxes && i < MAX_AAS_BOUNDING_BOXES; ++i)
    {
        compare.Bounds(cooked.boundingBoxes[i], text.boundingBoxes[i], "settings.boundingBoxes");
    }

    compare.Int(cooked.usePatches, text.usePatches, "settings.usePatches");
    compare.Int(cooked.writeBrushMap, text.writeBrushMap, "settings.writeBrushMap");
    compare.Int(cooked.playerFlood, text.playerFlood, "settings.playerFlood");
    compare.Int(cooked.noOptimize, text.noOptimize, "settings.noOptimize");
    compare.Int(cooked.allowSwimReachabilities, text.allowSwimReachabilities, "settings.allowSwimReachabilities");
    compare.Int(cooked.allowFlyReachabilities, text.allowFlyReachabilities, "settings.allowFlyReachabilities");
    compare.Int(cooked.fileExtension.Cmp(text.fileExtension), 0, "settings.fileExtension");
    compare.Vec(cooked.gravity, text.gravity, "settings.gravity");
    compare.Vec(cooked.gravityDir, text.gravityDir, "settings.gravityDir");
    compare.Vec(cooked.invGravityDir, text.invGravityDir, "settings.invGravityDir");
    compare.Float(cooked.gravityValue, text.gravityValue, "settings.gravityValue");
    compare.Float(cooked.maxStepHeight, text.maxStepHeight, "settings.maxStepHeight");
    compare.Float(cooked.maxBarrierHeight, text.maxBarrierHeight, "settings.maxBarrierHeight");
    compare.Float(cooked.maxWaterJumpHeight, text.maxWaterJumpHeight, "settings.maxWaterJumpHeight");
    compare.Float(cooked.maxFallHeight, text.maxFallHeight, "settings.maxFallHeight");
    compare.Float(cooked.minFloorCos, text.minFloorCos, "settings.minFloorCos");
    compare.Int(cooked.tt_barrierJump, text.tt_barrierJump, "settings.tt_barrierJump");
    compare.Int(cooked.tt_startCrouching, text.tt_startCrouching, "settings.tt_startCrouching");
    compare.Int(cooked.tt_waterJump, text.tt_waterJump, "settings.tt_waterJump");
    compare.Int(cooked.tt_startWalkOffLedge, text.tt_startWalkOffLedge, "settings.tt_startWalkOffLedge");
}

// Every table through idAASFile's getters; the portals' maxAreaTravelTime is the routing's (the
// text parse leaves it unset), so it is not compared. Returns the reachabilities compared.
PS2_COLD_FUNC int CompareAas(AasComparison & compare, idAASFile & cooked, idAASFile & text)
{
    CompareSettings(compare, cooked.GetSettings(), text.GetSettings());

    compare.Int(cooked.GetNumPlanes(), text.GetNumPlanes(), "planes");
    for (int i = 0; i < cooked.GetNumPlanes() && i < text.GetNumPlanes(); ++i)
    {
        compare.Vec(cooked.GetPlane(i).Normal(), text.GetPlane(i).Normal(), "plane.normal");
        compare.Float(cooked.GetPlane(i).Dist(), text.GetPlane(i).Dist(), "plane.dist");
    }

    compare.Int(cooked.GetNumVertices(), text.GetNumVertices(), "vertices");
    for (int i = 0; i < cooked.GetNumVertices() && i < text.GetNumVertices(); ++i)
    {
        compare.Vec(cooked.GetVertex(i), text.GetVertex(i), "vertex");
    }

    compare.Int(cooked.GetNumEdges(), text.GetNumEdges(), "edges");
    for (int i = 0; i < cooked.GetNumEdges() && i < text.GetNumEdges(); ++i)
    {
        compare.Int(cooked.GetEdge(i).vertexNum[0], text.GetEdge(i).vertexNum[0], "edge.vertexNum");
        compare.Int(cooked.GetEdge(i).vertexNum[1], text.GetEdge(i).vertexNum[1], "edge.vertexNum");
    }

    compare.Int(cooked.GetNumEdgeIndexes(), text.GetNumEdgeIndexes(), "edgeIndex");
    for (int i = 0; i < cooked.GetNumEdgeIndexes() && i < text.GetNumEdgeIndexes(); ++i)
    {
        compare.Int(cooked.GetEdgeIndex(i), text.GetEdgeIndex(i), "edgeIndex");
    }

    compare.Int(cooked.GetNumFaces(), text.GetNumFaces(), "faces");
    for (int i = 0; i < cooked.GetNumFaces() && i < text.GetNumFaces(); ++i)
    {
        const aasFace_t & a = cooked.GetFace(i);
        const aasFace_t & b = text.GetFace(i);
        compare.Int(a.planeNum, b.planeNum, "face.planeNum");
        compare.Int(a.flags, b.flags, "face.flags");
        compare.Int(a.numEdges, b.numEdges, "face.numEdges");
        compare.Int(a.firstEdge, b.firstEdge, "face.firstEdge");
        compare.Int(a.areas[0], b.areas[0], "face.areas");
        compare.Int(a.areas[1], b.areas[1], "face.areas");
    }

    compare.Int(cooked.GetNumFaceIndexes(), text.GetNumFaceIndexes(), "faceIndex");
    for (int i = 0; i < cooked.GetNumFaceIndexes() && i < text.GetNumFaceIndexes(); ++i)
    {
        compare.Int(cooked.GetFaceIndex(i), text.GetFaceIndex(i), "faceIndex");
    }

    int reaches = 0;
    compare.Int(cooked.GetNumAreas(), text.GetNumAreas(), "areas");
    for (int i = 0; i < cooked.GetNumAreas() && i < text.GetNumAreas(); ++i)
    {
        const aasArea_t & a = cooked.GetArea(i);
        const aasArea_t & b = text.GetArea(i);
        compare.Int(a.numFaces, b.numFaces, "area.numFaces");
        compare.Int(a.firstFace, b.firstFace, "area.firstFace");
        compare.Bounds(a.bounds, b.bounds, "area.bounds");
        compare.Vec(a.center, b.center, "area.center");
        compare.Int(a.flags, b.flags, "area.flags");
        compare.Int(a.contents, b.contents, "area.contents");
        compare.Int(a.cluster, b.cluster, "area.cluster");
        compare.Int(a.clusterAreaNum, b.clusterAreaNum, "area.clusterAreaNum");
        compare.Int(a.travelFlags, b.travelFlags, "area.travelFlags");

        const idReachability * x = a.reach;
        const idReachability * y = b.reach;
        for (; x != nullptr && y != nullptr; x = x->next, y = y->next, ++reaches)
        {
            CompareReach(compare, x, y);
        }

        compare.Int(x != nullptr, y != nullptr, "area.reach");

        // The reversed lists, by the areas they join.
        x = a.rev_reach;
        y = b.rev_reach;
        for (; x != nullptr && y != nullptr; x = x->rev_next, y = y->rev_next)
        {
            compare.Int(x->fromAreaNum, y->fromAreaNum, "area.rev_reach");
            compare.Int(x->toAreaNum, y->toAreaNum, "area.rev_reach");
        }

        compare.Int(x != nullptr, y != nullptr, "area.rev_reach");
    }

    compare.Int(cooked.GetNumNodes(), text.GetNumNodes(), "nodes");
    for (int i = 0; i < cooked.GetNumNodes() && i < text.GetNumNodes(); ++i)
    {
        compare.Int(cooked.GetNode(i).planeNum, text.GetNode(i).planeNum, "node.planeNum");
        compare.Int(cooked.GetNode(i).children[0], text.GetNode(i).children[0], "node.children");
        compare.Int(cooked.GetNode(i).children[1], text.GetNode(i).children[1], "node.children");
    }

    compare.Int(cooked.GetNumPortals(), text.GetNumPortals(), "portals");
    for (int i = 0; i < cooked.GetNumPortals() && i < text.GetNumPortals(); ++i)
    {
        const aasPortal_t & a = cooked.GetPortal(i);
        const aasPortal_t & b = text.GetPortal(i);
        compare.Int(a.areaNum, b.areaNum, "portal.areaNum");
        compare.Int(a.clusters[0], b.clusters[0], "portal.clusters");
        compare.Int(a.clusters[1], b.clusters[1], "portal.clusters");
        compare.Int(a.clusterAreaNum[0], b.clusterAreaNum[0], "portal.clusterAreaNum");
        compare.Int(a.clusterAreaNum[1], b.clusterAreaNum[1], "portal.clusterAreaNum");
    }

    compare.Int(cooked.GetNumPortalIndexes(), text.GetNumPortalIndexes(), "portalIndex");
    for (int i = 0; i < cooked.GetNumPortalIndexes() && i < text.GetNumPortalIndexes(); ++i)
    {
        compare.Int(cooked.GetPortalIndex(i), text.GetPortalIndex(i), "portalIndex");
    }

    compare.Int(cooked.GetNumClusters(), text.GetNumClusters(), "clusters");
    for (int i = 0; i < cooked.GetNumClusters() && i < text.GetNumClusters(); ++i)
    {
        const aasCluster_t & a = cooked.GetCluster(i);
        const aasCluster_t & b = text.GetCluster(i);
        compare.Int(a.numAreas, b.numAreas, "cluster.numAreas");
        compare.Int(a.numReachableAreas, b.numReachableAreas, "cluster.numReachableAreas");
        compare.Int(a.numPortals, b.numPortals, "cluster.numPortals");
        compare.Int(a.firstPortal, b.firstPortal, "cluster.firstPortal");
    }

    return reaches;
}

// ps2_verifyAAS MAP: every AAS type with a cooked file, loaded both ways and compared.
PS2_COLD_FUNC void VerifyAas(const idCmdArgs & args)
{
    if (args.Argc() != 2) [[unlikely]]
    {
        common->Printf("usage: ps2_verifyAAS MAP (as the map command names it, such as game/mars_city1)\n");
        return;
    }

    if (game->IsInGame()) [[unlikely]]
    {
        common->Printf("ps2_verifyAAS: the game holds a map; it compares only from NOMAP\n");
        return;
    }

    idStrStatic<MAX_OSPATH> mapName = args.Argv(1);
    mapName.StripPath();
    fileSystem->BeginLevelLoad(args.Argv(1), nullptr, 0);
    fileSystem->EndLevelLoad();

    int files = 0;
    int failures = 0;
    const idDecl * const typesDecl = declManager->FindType(DECL_ENTITYDEF, "aas_types", false);
    const idDict * const types = typesDecl != nullptr ? &static_cast<const idDeclEntityDef *>(typesDecl)->dict : nullptr;
    for (const idKeyValue * kv = types != nullptr ? types->MatchPrefix("type") : nullptr; kv != nullptr; kv = types->MatchPrefix("type", kv))
    {
        idStrStatic<MAX_OSPATH> aasName = "maps/";
        aasName += args.Argv(1);
        aasName.SetFileExtension(kv->GetValue());

        idStrStatic<MAX_OSPATH> cookedName = aasName;
        cookedName += ".d3as";
        if (fileSystem->GetFileLength(cookedName) < 0)
        {
            continue;
        }

        ++files;
        idAASFileLocal * const cooked = new (TAG_AAS) idAASFileLocal;
        idAASFileLocal * const text = new (TAG_AAS) idAASFileLocal;
        int start = Sys_Milliseconds();
        const bool cookedLoaded = cooked->Load(aasName.c_str(), 0);
        const int cookedMs = Sys_Milliseconds() - start;
        start = Sys_Milliseconds();
        const bool textLoaded = text->LoadText(aasName.c_str(), 0);
        const int textMs = Sys_Milliseconds() - start;

        AasComparison compare;
        int reaches = 0;
        if (cookedLoaded && textLoaded)
        {
            reaches = CompareAas(compare, *cooked, *text);
        }

        const bool passed = cookedLoaded && textLoaded && compare.intMismatches == 0 && compare.floatMismatches == 0;
        failures += passed ? 0 : 1;
        ps2::Log(ps2::LogLevel::Info,
                 "[D3BFG] AAS_VERIFY file=%s loaded=%d/%d areas=%d reaches=%d planes=%d cooked_ms=%d text_ms=%d int_mismatches=%d "
                 "float_mismatches=%d float_differences=%d max_delta=%.6f first=%s\n",
                 aasName.c_str(), cookedLoaded ? 1 : 0, textLoaded ? 1 : 0, cooked->GetNumAreas(), reaches, cooked->GetNumPlanes(), cookedMs,
                 textMs, compare.intMismatches, compare.floatMismatches, compare.floatDifferences, static_cast<double>(compare.maxDelta),
                 compare.first);

        delete text;
        delete cooked;
    }

    fileSystem->UnloadMapResources(mapName);
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] AAS_VERIFY map=%s files=%d failures=%d\n", args.Argv(1), files, failures);
}

// ------------------------------------------------------------------------------------------------
// ps2_mapspawn
// ------------------------------------------------------------------------------------------------

static constexpr int kDefaultSpawnFrames = 60;

// A mapspawn checkpoint, with the md5 animation frames loaded (ps2_animCache) at that point.
PS2_COLD_FUNC void SpawnCheckpoint(const char * step, int startMs)
{
    int resident = 0;
    int bytes = 0;
    int loads = 0;
    int unloads = 0;
    idMD5Anim::FrameCacheStats(resident, bytes, loads, unloads);
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] ANIMS mapspawn-%s resident=%d bytes=%d loads=%d unloads=%d\n", step, resident,
             bytes, loads, unloads);

    Checkpoint(step, startMs, "mapspawn", "MAPSPAWN");
}

// Every loaded md5 animation's header and frames, as read on demand, against id's whole read of the
// same .bMD5anim; while the map's container is mounted, which holds most of them.
PS2_COLD_FUNC void VerifyAnims()
{
    int anims = 0;
    int differences = 0;
    int failures = 0;
    animationLib.VerifyFrames(anims, differences, failures);
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] ANIM_VERIFY anims=%d differences=%d failures=%d\n", anims, differences,
             failures);
}

// A GUI's WriteToSaveGame, which holds its state dict and every window's state.
PS2_COLD_FUNC void SaveImage(idUserInterfaceLocal & gui, idFile_Memory & image)
{
    gui.WriteToSaveGame(&image);
}

PS2_COLD_FUNC bool SameImage(const idFile_Memory & a, const idFile_Memory & b)
{
    return a.Length() == b.Length() && memcmp(a.GetDataPtr(), b.GetDataPtr(), static_cast<size_t>(a.Length())) == 0;
}

// The window GUIs uiManager holds, after the frames: the residency's counts, each GUI's estimate
// (idUserInterfaceLocal::Size) and saved state, and each source's heap cost, measured by loading
// one more copy. Then every GUI pages out and in both ways (rebuilt from the .bgui and its dict when
// no window script ran, and from its windows' saved state), and each must save the same image as
// before.
PS2_COLD_FUNC void ReportGuis()
{
    const ps2::game::guis::ResidencyStats residency = ps2::game::guis::GetResidencyStats();
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] GUI_RESIDENCY resident=%d paged_out=%d image_bytes=%d page_ins=%d page_outs=%d\n",
             residency.resident, residency.pagedOut, residency.imageBytes, residency.pageIns, residency.pageOuts);

    const idList<idUserInterfaceLocal *> & guis = static_cast<idUserInterfaceManagerLocal *>(uiManager)->GetGuis();
    const int count = guis.Num();
    idList<idStr> sources;
    idList<int> instances;
    size_t sizeTotal = 0;
    size_t saveTotal = 0;
    int interactive = 0;
    int changed = 0;
    for (int i = 0; i < count; ++i)
    {
        idUserInterfaceLocal * const gui = guis[i];
        const bool pagedOut = gui->IsPagedOut();
        idFile_Memory save;
        SaveImage(*gui, save);
        const size_t size = gui->Size();
        sizeTotal += size;
        saveTotal += static_cast<size_t>(save.Length());
        interactive += gui->IsInteractive() ? 1 : 0;
        changed += gui->WindowsChanged() ? 1 : 0;
        ps2::Log(ps2::LogLevel::Info,
                 "[D3BFG] GUI %s paged_out=%d changed=%d interactive=%d uniqued=%d refs=%d size=%d save=%d state=%d\n",
                 gui->GetSourceFile(), pagedOut ? 1 : 0, gui->WindowsChanged() ? 1 : 0, gui->IsInteractive() ? 1 : 0,
                 gui->IsUniqued() ? 1 : 0, gui->GetRefs(), static_cast<int>(size), save.Length(),
                 gui->State().GetNumKeyVals());

        const int index = sources.FindIndex(idStr(gui->GetSourceFile()));
        if (index < 0)
        {
            sources.Append(gui->GetSourceFile());
            instances.Append(1);
        }
        else
        {
            ++instances[index];
        }
    }

    // The GUIs' tag's ledger where the heap keeps one (tracking builds), else the heap's totals: nothing
    // else allocates while a GUI loads here.
    const auto guiStats = []()
    {
#if PS2_D3BFG_ASSERTS
        return ps2::system::heap::GetStats(TAG_OLD_UI);
#else
        return ps2::system::heap::GetTotalStats();
#endif // PS2_D3BFG_ASSERTS
    };

    size_t heapTotal = 0;
    int loadUs = 0;
    for (int i = 0; i < sources.Num(); ++i)
    {
        const ps2::system::heap::Stats before = guiStats();
        const int startUs = static_cast<int>(Sys_Microseconds());
        idUserInterface * const gui = uiManager->Alloc();
        gui->InitFromFile(sources[i]);
        const int us = static_cast<int>(Sys_Microseconds()) - startUs;
        const ps2::system::heap::Stats after = guiStats();
        uiManager->DeAlloc(gui);
        loadUs += us;
        const size_t bytes = after.requestedBytes - before.requestedBytes;
        heapTotal += bytes * static_cast<size_t>(instances[i]);
        ps2::Log(ps2::LogLevel::Info, "[D3BFG] GUI_SOURCE %s instances=%d bytes=%d allocations=%d load_us=%d\n",
                 sources[i].c_str(), instances[i], static_cast<int>(bytes),
                 static_cast<int>(after.allocationCount - before.allocationCount), us);
    }

    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] GUIS instances=%d sources=%d interactive=%d changed=%d size=%d save=%d heap=%d load_us=%d\n", count,
             sources.Num(), interactive, changed, static_cast<int>(sizeTotal), static_cast<int>(saveTotal),
             static_cast<int>(heapTotal), loadUs);

    int rebuilt = 0;
    int restored = 0;
    int differences = 0;
    for (int i = 0; i < count; ++i)
    {
        idUserInterfaceLocal * const gui = guis[i];
        idFile_Memory before;
        SaveImage(*gui, before);
        if (!gui->WindowsChanged())
        {
            gui->PageOut();
            gui->PageIn();
            idFile_Memory after;
            SaveImage(*gui, after);
            ++rebuilt;
            if (!SameImage(before, after)) [[unlikely]]
            {
                ++differences;
                ps2::Log(ps2::LogLevel::Warning, "[D3BFG] GUI_PAGING %s rebuilt differs (%d bytes, %d before)\n",
                         gui->GetSourceFile(), after.Length(), before.Length());
            }
        }

        gui->PageOut(true);
        gui->PageIn();
        idFile_Memory after;
        SaveImage(*gui, after);
        ++restored;
        if (!SameImage(before, after)) [[unlikely]]
        {
            ++differences;
            ps2::Log(ps2::LogLevel::Warning, "[D3BFG] GUI_PAGING %s restored differs (%d bytes, %d before)\n",
                     gui->GetSourceFile(), after.Length(), before.Length());
        }
    }

    ps2::Log(ps2::LogLevel::Info, "[D3BFG] GUI_PAGING rebuilt=%d restored=%d differences=%d\n", rebuilt, restored,
             differences);
}

// The kind a collision model is: the map's world, one of its inline (brush entity) models, named
// after the entity in the .bcm, or a model file's (.bcmodel), named by its path.
PS2_COLD_FUNC const char * CollisionKind(const cm_model_t & model)
{
    if (idStr::Icmp(model.name, "worldMap") == 0)
    {
        return "world";
    }

    if (model.name.Find('/') < 0)
    {
        return "inline";
    }

    return "file";
}

// What each kind of collision model holds, in id's structures. COLLISION_MODEL lines give every
// model with the spawned entities' clip models that collide with it (users); COLLISION_KIND sums a
// kind; COLLISION sums them all.
PS2_COLD_FUNC void ReportCollision()
{
    struct Totals
    {
        int models;
        int unused;
        int vertices;
        int edges;
        int internalEdges;
        int polygons;
        int polygonEdges;
        int polygonMemory;
        int brushes;
        int brushPlanes;
        int brushMemory;
        int nodes;
        int polygonRefs;
        int brushRefs;
        int used;
    };

    const idCollisionModelManagerLocal & manager = *static_cast<idCollisionModelManagerLocal *>(collisionModelManager);
    const int count = manager.LoadedModelCount();

    // Clip models of the spawned entities, by the collision model they collide with.
    idList<int> users;
    users.SetNum(count);
    for (int i = 0; i < count; ++i)
    {
        users[i] = 0;
    }

    for (idEntity * entity = gameLocal.spawnedEntities.Next(); entity != nullptr; entity = entity->spawnNode.Next())
    {
        const idPhysics * const physics = entity->GetPhysics();
        if (physics == nullptr)
        {
            continue;
        }

        for (int c = 0; c < physics->GetNumClipModels(); ++c)
        {
            const idClipModel * const clip = physics->GetClipModel(c);
            const cmHandle_t handle = clip != nullptr ? clip->Handle() : -1;
            if (handle >= 0 && handle < count)
            {
                ++users[handle];
            }
        }
    }

    static const char * const kKinds[] = {"world", "inline", "file"};
    Totals totals[ps2::ArrayLength(kKinds)] = {};
    for (int i = 0; i < count; ++i)
    {
        const cm_model_t * const model = manager.LoadedModel(i);
        if (model == nullptr)
        {
            continue;
        }

        // Edge indexes the polygons hold, and planes the brushes hold, from their blocks' sizes.
        const int polygonEdges = (model->polygonMemory - model->numPolygons * static_cast<int>(sizeof(cm_polygon_t) - sizeof(int))) /
                                 static_cast<int>(sizeof(int));
        const int brushPlanes = (model->brushMemory - model->numBrushes * static_cast<int>(sizeof(cm_brush_t) - sizeof(idPlane))) /
                                static_cast<int>(sizeof(idPlane));
        const char * const kind = CollisionKind(*model);
        ps2::Log(ps2::LogLevel::Info,
                 "[D3BFG] COLLISION_MODEL index=%d kind=%s users=%d vertices=%d edges=%d internal_edges=%d polygons=%d "
                 "polygon_edges=%d polygon_bytes=%d brushes=%d brush_planes=%d brush_bytes=%d nodes=%d polygon_refs=%d "
                 "brush_refs=%d used=%d name=%s\n",
                 i, kind, users[i], model->numVertices, model->numEdges, model->numInternalEdges, model->numPolygons,
                 polygonEdges, model->polygonMemory, model->numBrushes, brushPlanes, model->brushMemory, model->numNodes,
                 model->numPolygonRefs, model->numBrushRefs, model->usedMemory, model->name.c_str());

        for (int k = 0; k < static_cast<int>(ps2::ArrayLength(kKinds)); ++k)
        {
            if (idStr::Cmp(kind, kKinds[k]) != 0)
            {
                continue;
            }

            Totals & t = totals[k];
            ++t.models;
            t.unused += users[i] == 0 ? 1 : 0;
            t.vertices += model->numVertices;
            t.edges += model->numEdges;
            t.internalEdges += model->numInternalEdges;
            t.polygons += model->numPolygons;
            t.polygonEdges += polygonEdges;
            t.polygonMemory += model->polygonMemory;
            t.brushes += model->numBrushes;
            t.brushPlanes += brushPlanes;
            t.brushMemory += model->brushMemory;
            t.nodes += model->numNodes;
            t.polygonRefs += model->numPolygonRefs;
            t.brushRefs += model->numBrushRefs;
            t.used += model->usedMemory;
        }
    }

    for (int k = 0; k < static_cast<int>(ps2::ArrayLength(kKinds)); ++k)
    {
        const Totals & t = totals[k];
        ps2::Log(ps2::LogLevel::Info,
                 "[D3BFG] COLLISION_KIND kind=%s models=%d unused=%d vertices=%d edges=%d internal_edges=%d polygons=%d "
                 "polygon_edges=%d polygon_bytes=%d brushes=%d brush_planes=%d brush_bytes=%d nodes=%d polygon_refs=%d "
                 "brush_refs=%d used=%d\n",
                 kKinds[k], t.models, t.unused, t.vertices, t.edges, t.internalEdges, t.polygons, t.polygonEdges,
                 t.polygonMemory, t.brushes, t.brushPlanes, t.brushMemory, t.nodes, t.polygonRefs, t.brushRefs, t.used);
    }

    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] COLLISION models=%d proc_nodes=%d sizes vertex=%d edge=%d polygon=%d brush=%d node=%d polygon_ref=%d "
             "brush_ref=%d model=%d\n",
             count, manager.ProcNodeCount(), static_cast<int>(sizeof(cm_vertex_t)), static_cast<int>(sizeof(cm_edge_t)),
             static_cast<int>(sizeof(cm_polygon_t)), static_cast<int>(sizeof(cm_brush_t)), static_cast<int>(sizeof(cm_node_t)),
             static_cast<int>(sizeof(cm_polygonRef_t)), static_cast<int>(sizeof(cm_brushRef_t)),
             static_cast<int>(sizeof(cm_model_t)));
}

// Translations, rotations and contents tests against each model file's collision model, run on
// id's tree, then again after collapsing it (CollapseTree) to leaves of 32. id's results depend on
// the order polygons are tested in, so they are counted, not refused: a shared edge is tested once a
// trace, by the first polygon that reaches it; a contents test returns the first contents it is
// stuck in; a rotation walks the tree along one chord and prunes with the rotation's fraction. A
// contact that differs where the fractions agree is an exact tie resolved by another polygon. The
// map must load with ps2_cmLeafItems 0 so the trees are id's.
struct CollisionChecks
{
    idList<trace_t> traces;
    idList<int> contents;
};

PS2_COLD_FUNC float RandomUnit(unsigned int & state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
}

PS2_COLD_FUNC idVec3 RandomPoint(unsigned int & state, const idBounds & bounds)
{
    return idVec3(bounds[0].x + RandomUnit(state) * (bounds[1].x - bounds[0].x),
                  bounds[0].y + RandomUnit(state) * (bounds[1].y - bounds[0].y),
                  bounds[0].z + RandomUnit(state) * (bounds[1].z - bounds[0].z));
}

// The same tests every call for one model and seed: point and box translations, box rotations about
// the vertical axis, box contents.
PS2_COLD_FUNC void RunCollisionChecks(int handle, const idBounds & bounds, int translations, CollisionChecks & out)
{
    const idTraceModel box(idBounds(idVec3(-16.0f, -16.0f, 0.0f), idVec3(16.0f, 16.0f, 74.0f)));
    const float reach = Min(512.0f, (bounds[1] - bounds[0]).Length());
    unsigned int state = 0x9E3779B9u ^ static_cast<unsigned int>(handle * 7919 + 1);
    out.traces.SetNum(0);
    out.contents.SetNum(0);

    for (int i = 0; i < translations; ++i)
    {
        const idVec3 start = RandomPoint(state, bounds);
        idVec3 dir(RandomUnit(state) - 0.5f, RandomUnit(state) - 0.5f, RandomUnit(state) - 0.5f);
        dir.Normalize();
        const idVec3 end = start + dir * (reach * RandomUnit(state));
        trace_t trace{};
        collisionModelManager->Translation(&trace, start, end, (i & 1) != 0 ? &box : nullptr, mat3_identity, -1, handle,
                                           vec3_origin, mat3_identity);
        out.traces.Append(trace);
    }

    for (int i = 0; i < translations / 8; ++i)
    {
        const idVec3 start = RandomPoint(state, bounds);
        const idRotation rotation(start, idVec3(0.0f, 0.0f, 1.0f), 180.0f * RandomUnit(state));
        trace_t trace{};
        collisionModelManager->Rotation(&trace, start, rotation, &box, mat3_identity, -1, handle, vec3_origin, mat3_identity);
        out.traces.Append(trace);
    }

    for (int i = 0; i < translations / 4; ++i)
    {
        out.contents.Append(collisionModelManager->Contents(RandomPoint(state, bounds), &box, mat3_identity, -1, handle,
                                                            vec3_origin, mat3_identity));
    }
}

PS2_COLD_FUNC bool SameFloats(const float * a, const float * b, int count)
{
    return memcmp(a, b, static_cast<size_t>(count) * sizeof(float)) == 0;
}

PS2_COLD_FUNC void VerifyCollision()
{
    idCollisionModelManagerLocal & manager = *static_cast<idCollisionModelManagerLocal *>(collisionModelManager);
    CollisionChecks before;
    CollisionChecks after;
    int models = 0;
    int traces = 0;
    int differences = 0;
    int contactDifferences = 0;
    long long beforeUs = 0;
    long long afterUs = 0;
    float largestMove = 0.0f;
    int hitChanges = 0;
    int translationDifferences = 0;
    int rotationDifferences = 0;
    int rotationHitChanges = 0;
    int contentsDifferences = 0;
    int contentsHitChanges = 0;
    int translationTests = 0;
    int rotationTests = 0;
    int contentsTests = 0;

    for (int handle = 0; handle < manager.LoadedModelCount(); ++handle)
    {
        const cm_model_t * const model = manager.LoadedModel(handle);
        // The world keeps id's tree (see LoadBinaryModel); only model files collapse.
        if (model == nullptr || model->numNodes == 0 || model->name.Find('/') < 0)
        {
            continue;
        }

        idBounds bounds = model->bounds;
        bounds.ExpandSelf(32.0f);
        const int translations = 400;
        const int nodesBefore = model->numNodes;
        const int refsBefore = model->numPolygonRefs + model->numBrushRefs;

        uint64 start = Sys_Microseconds();
        RunCollisionChecks(handle, bounds, translations, before);
        const long long modelBeforeUs = static_cast<long long>(Sys_Microseconds() - start);

        manager.CollapseLoadedModel(handle, 32);

        start = Sys_Microseconds();
        RunCollisionChecks(handle, bounds, translations, after);
        const long long modelAfterUs = static_cast<long long>(Sys_Microseconds() - start);
        beforeUs += modelBeforeUs;
        afterUs += modelAfterUs;

        translationTests += translations;
        rotationTests += before.traces.Num() - translations;
        contentsTests += before.contents.Num();

        int modelDifferences = 0;
        int modelContacts = 0;
        for (int i = 0; i < before.traces.Num(); ++i)
        {
            const trace_t & a = before.traces[i];
            const trace_t & b = after.traces[i];
            const bool rotation = i >= translations;
            if (!SameFloats(&a.fraction, &b.fraction, 1) || !SameFloats(a.endpos.ToFloatPtr(), b.endpos.ToFloatPtr(), 3) ||
                !SameFloats(a.endAxis.ToFloatPtr(), b.endAxis.ToFloatPtr(), 9))
            {
                const float moved = (a.endpos - b.endpos).Length();
                if (rotation)
                {
                    ++rotationDifferences;
                    rotationHitChanges += (a.fraction < 1.0f) != (b.fraction < 1.0f) ? 1 : 0;
                }
                else
                {
                    ++translationDifferences;
                    largestMove = Max(largestMove, moved);
                    hitChanges += (a.fraction < 1.0f) != (b.fraction < 1.0f) ? 1 : 0;
                }

                if (modelDifferences < 3)
                {
                    ps2::Log(ps2::LogLevel::Info,
                             "[D3BFG] COLLISION_DIFFERENCE index=%d test=%d fraction=%.9g->%.9g moved=%.6g normal=%.4f,%.4f,%.4f->%.4f,%.4f,%.4f\n",
                             handle, i, static_cast<double>(a.fraction), static_cast<double>(b.fraction), static_cast<double>(moved),
                             static_cast<double>(a.c.normal.x), static_cast<double>(a.c.normal.y), static_cast<double>(a.c.normal.z),
                             static_cast<double>(b.c.normal.x), static_cast<double>(b.c.normal.y), static_cast<double>(b.c.normal.z));
                }

                ++modelDifferences;
            }
            else if (a.fraction < 1.0f && !rotation &&
                     (!SameFloats(a.c.normal.ToFloatPtr(), b.c.normal.ToFloatPtr(), 3) || !SameFloats(&a.c.dist, &b.c.dist, 1) ||
                      !SameFloats(a.c.point.ToFloatPtr(), b.c.point.ToFloatPtr(), 3) || a.c.type != b.c.type ||
                      a.c.contents != b.c.contents || a.c.material != b.c.material || a.c.modelFeature != b.c.modelFeature ||
                      a.c.trmFeature != b.c.trmFeature))
            {
                ++modelContacts;
            }
        }

        for (int i = 0; i < before.contents.Num(); ++i)
        {
            contentsDifferences += before.contents[i] != after.contents[i] ? 1 : 0;
            contentsHitChanges += (before.contents[i] == 0) != (after.contents[i] == 0) ? 1 : 0;
            modelDifferences += before.contents[i] != after.contents[i] ? 1 : 0;
        }

        ps2::Log(ps2::LogLevel::Info,
                 "[D3BFG] COLLISION_VERIFY index=%d nodes=%d->%d refs=%d->%d tests=%d differences=%d contact_differences=%d "
                 "us=%lld->%lld name=%s\n",
                 handle, nodesBefore, model->numNodes, refsBefore, model->numPolygonRefs + model->numBrushRefs,
                 before.traces.Num() + before.contents.Num(), modelDifferences, modelContacts, modelBeforeUs, modelAfterUs,
                 model->name.c_str());
        ++models;
        traces += before.traces.Num() + before.contents.Num();
        differences += modelDifferences;
        contactDifferences += modelContacts;
    }

    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] COLLISION_VERIFY_TOTAL models=%d tests=%d differences=%d translations=%d/%d hit_changes=%d largest_move=%.6g "
             "contact_differences=%d rotations=%d/%d rotation_hit_changes=%d contents=%d/%d contents_hit_changes=%d "
             "before_us=%lld after_us=%lld\n",
             models, traces, differences, translationDifferences, translationTests, hitChanges, static_cast<double>(largestMove),
             contactDifferences, rotationDifferences, rotationTests, rotationHitChanges, contentsDifferences, contentsTests,
             contentsHitChanges, beforeUs, afterUs);
}

// A hash of every collision model's answers to the same tests (translations, rotations, contents and
// contacts), to compare two builds' collision code: the same models must give the same hash. A
// material counts by name and a polygon feature by its offset in its model's polygon block, which
// are the same in both builds where pointers are not.
struct CollisionHash
{
    unsigned int value = 2166136261u;

    void Bytes(const void * data, size_t count)
    {
        const unsigned char * const bytes = static_cast<const unsigned char *>(data);
        for (size_t i = 0; i < count; ++i)
        {
            value = (value ^ bytes[i]) * 16777619u;
        }
    }

    void Int(int number)
    {
        Bytes(&number, sizeof(number));
    }

    void Floats(const float * floats, int count)
    {
        Bytes(floats, static_cast<size_t>(count) * sizeof(float));
    }
};

PS2_COLD_FUNC int PolygonFeature(const cm_model_t & model, int feature)
{
    if (model.polygonBlock == nullptr)
    {
        return feature;
    }

    const uintptr_t base = reinterpret_cast<uintptr_t>(model.polygonBlock + 1);
    const uintptr_t address = static_cast<uintptr_t>(static_cast<unsigned int>(feature));
    if (address >= base && address < base + static_cast<uintptr_t>(model.polygonMemory))
    {
        return static_cast<int>(address - base);
    }

    return feature;
}

PS2_COLD_FUNC void HashContact(CollisionHash & hash, const cm_model_t & model, const contactInfo_t & c)
{
    hash.Int(static_cast<int>(c.type));
    hash.Floats(c.point.ToFloatPtr(), 3);
    hash.Floats(c.normal.ToFloatPtr(), 3);
    hash.Floats(&c.dist, 1);
    hash.Int(c.contents);
    const char * const material = c.material != nullptr ? c.material->GetName() : "";
    hash.Bytes(material, strlen(material));
    hash.Int(PolygonFeature(model, c.modelFeature));
    hash.Int(c.trmFeature);
}

PS2_COLD_FUNC void HashCollision()
{
    const idCollisionModelManagerLocal & manager = *static_cast<idCollisionModelManagerLocal *>(collisionModelManager);
    const idTraceModel box(idBounds(idVec3(-16.0f, -16.0f, 0.0f), idVec3(16.0f, 16.0f, 74.0f)));
    CollisionChecks checks;
    CollisionHash total;
    int tests = 0;
    const uint64 start = Sys_Microseconds();

    for (int handle = 0; handle < manager.LoadedModelCount(); ++handle)
    {
        const cm_model_t * const model = manager.LoadedModel(handle);
        if (model == nullptr)
        {
            continue;
        }

        idBounds bounds = model->bounds;
        bounds.ExpandSelf(32.0f);
        const int translations = idStr::Icmp(model->name, "worldMap") == 0 ? 4000 : 400;
        RunCollisionChecks(handle, bounds, translations, checks);

        CollisionHash hash;
        for (int i = 0; i < checks.traces.Num(); ++i)
        {
            const trace_t & trace = checks.traces[i];
            hash.Floats(&trace.fraction, 1);
            hash.Floats(trace.endpos.ToFloatPtr(), 3);
            hash.Floats(trace.endAxis.ToFloatPtr(), 9);
            if (trace.fraction < 1.0f)
            {
                HashContact(hash, *model, trace.c);
            }
        }

        for (int i = 0; i < checks.contents.Num(); ++i)
        {
            hash.Int(checks.contents[i]);
        }

        // Contacts of a box resting on whatever lies under random points.
        unsigned int state = 0x85EBCA6Bu ^ static_cast<unsigned int>(handle * 7919 + 1);
        contactInfo_t contacts[8];
        const int queries = translations / 8;
        for (int i = 0; i < queries; ++i)
        {
            const idVec3 point = RandomPoint(state, bounds);
            const int count = collisionModelManager->Contacts(contacts, static_cast<int>(ps2::ArrayLength(contacts)), point,
                                                              idVec6(0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f), 4.0f, &box,
                                                              mat3_identity, -1, handle, vec3_origin, mat3_identity);
            hash.Int(count);
            for (int c = 0; c < count; ++c)
            {
                HashContact(hash, *model, contacts[c]);
            }
        }

        const int modelTests = checks.traces.Num() + checks.contents.Num() + queries;
        ps2::Log(ps2::LogLevel::Info, "[D3BFG] COLLISION_HASH index=%d tests=%d hash=%08x name=%s\n", handle, modelTests,
                 hash.value, model->name.c_str());
        total.Int(static_cast<int>(hash.value));
        tests += modelTests;
    }

    ps2::Log(ps2::LogLevel::Info, "[D3BFG] COLLISION_HASH_TOTAL models=%d tests=%d hash=%08x us=%lld\n",
             manager.LoadedModelCount(), tests, total.value, static_cast<long long>(Sys_Microseconds() - start));
}

// A contact without its polygon: a section's world model numbers its polygons anew.
PS2_COLD_FUNC void HashSectionContact(CollisionHash & hash, const contactInfo_t & c)
{
    hash.Int(static_cast<int>(c.type));
    hash.Floats(c.point.ToFloatPtr(), 3);
    hash.Floats(c.normal.ToFloatPtr(), 3);
    hash.Floats(&c.dist, 1);
    hash.Int(c.contents);
    const char * const material = c.material != nullptr ? c.material->GetName() : "";
    hash.Bytes(material, strlen(material));
    hash.Int(c.trmFeature);
}

PS2_COLD_FUNC void HashSectionTrace(CollisionHash & hash, const trace_t & trace)
{
    hash.Floats(&trace.fraction, 1);
    hash.Floats(trace.endpos.ToFloatPtr(), 3);
    hash.Floats(trace.endAxis.ToFloatPtr(), 9);
    if (trace.fraction < 1.0f)
    {
        HashSectionContact(hash, trace.c);
    }
}

// The areas the loaded section plays in (its render world's areas that keep surfaces) and their bounds,
// which the section hashes draw their tests in.
struct SectionRegions
{
    idList<bool> kept;
    idList<idBounds> regions;

    PS2_COLD_FUNC bool Load(const idRenderWorld & world)
    {
        for (int area = 0; area < world.NumAreas(); ++area)
        {
            const idRenderModel * const model = renderModelManager->CheckModel(va("_area%d", area));
            kept.Append(model != nullptr && model->NumSurfaces() > 0);
            if (kept[area])
            {
                regions.Append(model->Bounds());
            }
        }

        return regions.Num() > 0;
    }

    // A point in one kept area's bounds, the area drawn first: every area gets its share.
    PS2_COLD_FUNC idVec3 Sample(unsigned int & state) const
    {
        const int area = Min(static_cast<int>(RandomUnit(state) * static_cast<float>(regions.Num())), regions.Num() - 1);
        return RandomPoint(state, regions[area]);
    }

    // A point in a kept area's open space.
    PS2_COLD_FUNC bool Open(const idRenderWorld & world, const idVec3 & point) const
    {
        const int area = world.PointInArea(point);
        return area >= 0 && kept[area];
    }

    // Bounds within 1 unit of only kept areas, from and to points in their open space (a box starting
    // inside a wall passes through its back faces, which play never does).
    PS2_COLD_FUNC bool Inside(const idRenderWorld & world, const idBounds & bounds, const idVec3 & from, const idVec3 & to) const
    {
        int areas[64];
        const int count = world.BoundsInAreas(bounds.Expand(1.0f), areas, static_cast<int>(ps2::ArrayLength(areas)));
        bool inside = count > 0 && count < static_cast<int>(ps2::ArrayLength(areas)) && Open(world, from) && Open(world, to);
        for (int i = 0; i < count && inside; ++i)
        {
            inside = kept[areas[i]];
        }

        return inside;
    }
};

// The world model's answers to random point and box translations, box rotations, contents and
// contacts from and to points in the open space of the areas the loaded section plays in (its render
// world's areas that keep surfaces) whose bounds touch only those, each drawn in one such area's
// bounds. A section's collision answers as the whole
// map's (ps2_sectionCollision 0) to every such test when its cut kept all they can touch.
PS2_COLD_FUNC void HashSectionCollision()
{
    const idCollisionModelManagerLocal & manager = *static_cast<idCollisionModelManagerLocal *>(collisionModelManager);
    const idRenderWorld & world = *common->RW();
    int handle = -1;

    for (int index = 0; index < manager.LoadedModelCount() && handle < 0; ++index)
    {
        const cm_model_t * const model = manager.LoadedModel(index);
        handle = model != nullptr && idStr::Icmp(model->name, "worldMap") == 0 ? index : -1;
    }

    SectionRegions section;

    if (handle < 0 || !section.Load(world)) [[unlikely]]
    {
        common->Printf("ps2_mapspawn: sectionhash needs a world model and a render world with surfaces\n");
        return;
    }

    const auto Inside = [&world, &section](const idBounds & bounds, const idVec3 & from, const idVec3 & to)
    {
        return section.Inside(world, bounds, from, to);
    };

    const idBounds boxBounds(idVec3(-16.0f, -16.0f, 0.0f), idVec3(16.0f, 16.0f, 74.0f));
    const idBounds turnBounds(idVec3(-23.0f, -23.0f, 0.0f), idVec3(23.0f, 23.0f, 74.0f));
    const idTraceModel box(boxBounds);
    CollisionHash hashes[4];
    int accepted[4] = {};
    static constexpr int kCandidates[4] = { 40000, 5000, 10000, 5000 };
    unsigned int state = 0x2545F491u;
    const uint64 start = Sys_Microseconds();

    const auto Sample = [&section, &state]()
    {
        return section.Sample(state);
    };

    // Translations, every other one with the box, up to 256 units.
    for (int i = 0; i < kCandidates[0]; ++i)
    {
        const idVec3 from = Sample();
        idVec3 dir(RandomUnit(state) - 0.5f, RandomUnit(state) - 0.5f, RandomUnit(state) - 0.5f);
        dir.Normalize();
        const idVec3 to = from + dir * (256.0f * RandomUnit(state));
        const bool withBox = (i & 1) != 0;
        idBounds swept = withBox ? boxBounds.Translate(from) : idBounds(from);
        swept.AddBounds(withBox ? boxBounds.Translate(to) : idBounds(to));
        if (!Inside(swept, from, to))
        {
            continue;
        }

        trace_t trace{};
        collisionModelManager->Translation(&trace, from, to, withBox ? &box : nullptr, mat3_identity, -1, handle, vec3_origin, mat3_identity);
        HashSectionTrace(hashes[0], trace);
        ++accepted[0];
    }

    for (int i = 0; i < kCandidates[1]; ++i)
    {
        const idVec3 at = Sample();
        const idRotation rotation(at, idVec3(0.0f, 0.0f, 1.0f), 180.0f * RandomUnit(state));
        if (!Inside(turnBounds.Translate(at), at, at))
        {
            continue;
        }

        trace_t trace{};
        collisionModelManager->Rotation(&trace, at, rotation, &box, mat3_identity, -1, handle, vec3_origin, mat3_identity);
        HashSectionTrace(hashes[1], trace);
        ++accepted[1];
    }

    for (int i = 0; i < kCandidates[2]; ++i)
    {
        const idVec3 at = Sample();
        if (!Inside(boxBounds.Translate(at), at, at))
        {
            continue;
        }

        hashes[2].Int(collisionModelManager->Contents(at, &box, mat3_identity, -1, handle, vec3_origin, mat3_identity));
        ++accepted[2];
    }

    // A box resting on what lies under it, 4 units down.
    for (int i = 0; i < kCandidates[3]; ++i)
    {
        const idVec3 at = Sample();
        idBounds reach = boxBounds.Translate(at);
        reach.AddPoint(at - idVec3(0.0f, 0.0f, 4.0f));
        if (!Inside(reach, at, at))
        {
            continue;
        }

        contactInfo_t contacts[8];
        const int count = collisionModelManager->Contacts(contacts, static_cast<int>(ps2::ArrayLength(contacts)), at,
                                                          idVec6(0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f), 4.0f, &box, mat3_identity, -1, handle,
                                                          vec3_origin, mat3_identity);
        hashes[3].Int(count);
        for (int c = 0; c < count; ++c)
        {
            HashSectionContact(hashes[3], contacts[c]);
        }

        ++accepted[3];
    }

    CollisionHash total;
    for (const CollisionHash & hash : hashes)
    {
        total.Int(static_cast<int>(hash.value));
    }

    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] SECTION_HASH section=%d translations=%d/%08x rotations=%d/%08x contents=%d/%08x contacts=%d/%08x hash=%08x us=%lld\n",
             ps2::SelectedMapSection(), accepted[0], hashes[0].value, accepted[1], hashes[1].value, accepted[2], hashes[2].value, accepted[3],
             hashes[3].value, total.value, static_cast<long long>(Sys_Microseconds() - start));
}

// The aas48 AAS's routes between points in the open space of the areas the loaded section plays in,
// each dropped to the floor with the AAS's box (the world model's answer, the same with either AAS):
// each point's area (routable ones only), then for the AI's travel flags and for more (ledges,
// jumps, ladders, elevators) whether a route and a walk path exist ('routes'), and the route's travel
// time and first reachability and the walk path's next move ('costs'). A section's AAS finds the same
// routes as the whole map's (ps2_sectionAAS 0) when its cut keeps every area they cross; any AAS area
// holding a point of a kept area is kept, so both see the same tests. Costs may differ through a cut
// door's cluster portal, whose crossing time comes from the reachabilities it keeps.
PS2_COLD_FUNC void HashSectionAas()
{
    const idRenderWorld & world = *common->RW();
    idAAS * const aas = gameLocal.GetAAS("aas48");
    SectionRegions section;

    if (aas == nullptr || !section.Load(world)) [[unlikely]]
    {
        common->Printf("ps2_mapspawn: aashash needs the map's aas48 and a render world with surfaces\n");
        return;
    }

    static constexpr int kPairs = 16000;
    static constexpr int kTravelFlags[2] = { TFL_WALK | TFL_AIR,
                                             TFL_WALK | TFL_AIR | TFL_WALKOFFLEDGE | TFL_BARRIERJUMP | TFL_JUMP | TFL_LADDER | TFL_ELEVATOR };
    unsigned int state = 0x6A09E667u;
    CollisionHash found;
    CollisionHash costs;
    int pairs = 0;
    int routes = 0;
    const uint64 start = Sys_Microseconds();

    // The world model, which drops the points to the floor.
    const idCollisionModelManagerLocal & manager = *static_cast<idCollisionModelManagerLocal *>(collisionModelManager);
    int handle = -1;
    for (int index = 0; index < manager.LoadedModelCount() && handle < 0; ++index)
    {
        const cm_model_t * const model = manager.LoadedModel(index);
        handle = model != nullptr && idStr::Icmp(model->name, "worldMap") == 0 ? index : -1;
    }

    const idTraceModel box(aas->GetSettings()->boundingBoxes[0]);

    // A point of a kept area's open space dropped to the floor below it, and the routable area there
    // (0 for none).
    const auto Area = [&world, &section, aas, handle, &box](idVec3 & point)
    {
        if (handle < 0 || !section.Open(world, point))
        {
            return 0;
        }

        trace_t trace{};
        collisionModelManager->Translation(&trace, point, point - idVec3(0.0f, 0.0f, 1024.0f), &box, mat3_identity, -1, handle, vec3_origin, mat3_identity);
        if (trace.fraction <= 0.0f || trace.fraction >= 1.0f || !section.Open(world, trace.endpos))
        {
            return 0;
        }

        point = trace.endpos;
        const int area = aas->PointAreaNum(point);
        return area > 0 && (static_cast<unsigned int>(aas->AreaFlags(area)) & static_cast<unsigned int>(AREA_REACHABLE_WALK)) != 0 ? area : 0;
    };

    for (int i = 0; i < kPairs; ++i)
    {
        idVec3 from = section.Sample(state);
        idVec3 to = section.Sample(state);
        const int fromArea = Area(from);
        const int toArea = Area(to);
        if (fromArea == 0 || toArea == 0)
        {
            continue;
        }

        found.Int(fromArea);
        found.Int(toArea);
        ++pairs;

        for (const int flags : kTravelFlags)
        {
            int travelTime = 0;
            idReachability * reach = nullptr;
            const bool route = aas->RouteToGoalArea(fromArea, from, toArea, flags, travelTime, &reach);
            found.Int(route ? 1 : 0);
            costs.Int(travelTime);
            if (route && reach != nullptr)
            {
                costs.Int(reach->toAreaNum);
                costs.Int(reach->travelType);
                costs.Floats(reach->start.ToFloatPtr(), 3);
                costs.Floats(reach->end.ToFloatPtr(), 3);
            }

            aasPath_t path{};
            const bool walk = aas->WalkPathToGoal(path, fromArea, from, toArea, to, flags);
            found.Int(walk ? 1 : 0);
            if (walk)
            {
                costs.Int(path.type);
                costs.Int(path.moveAreaNum);
                costs.Floats(path.moveGoal.ToFloatPtr(), 3);
            }

            routes += route ? 1 : 0;
        }
    }

    ps2::Log(ps2::LogLevel::Info, "[D3BFG] SECTION_AAS_HASH section=%d pairs=%d routes=%d/%08x costs=%08x us=%lld\n", ps2::SelectedMapSection(),
             pairs, routes, found.value, costs.value, static_cast<long long>(Sys_Microseconds() - start));
}

// The answers of the game's clip world (the world model and every linked clip model) to the same
// tests around each folded entity of the cooked world: point and box translations, box rotations,
// contents and contacts. A hit's entity counts by name, and a folded entity's (spawned with
// ps2_foldStatics 0) as the world's, so a map spawned with and without folding gives the same hash
// when the folded clip models answer as the entities did. Features are left out: they are pointers.
struct FoldedNames
{
    ps2::renderer::world::MergedEntityList list;
    idHashIndex hash;
    // The tests' hits on entities other than the world, and the first such entity.
    int otherHits = 0;
    const char * firstOther = nullptr;

    PS2_COLD_FUNC bool Contains(const char * name) const
    {
        for (int index = hash.First(idStr::Hash(name)); index != -1; index = hash.Next(index))
        {
            if (idStr::Cmp(list.names + list.records[index].nameOffset, name) == 0)
            {
                return true;
            }
        }

        return false;
    }
};

PS2_COLD_FUNC const char * HitEntity(const FoldedNames & folded, int entityNum)
{
    if (entityNum == ENTITYNUM_WORLD)
    {
        return "world";
    }

    const idEntity * const entity = entityNum >= 0 && entityNum < MAX_GENTITIES ? gameLocal.entities[entityNum] : nullptr;

    if (entity == nullptr)
    {
        return "none";
    }

    // An entity spawned without a name (a dropped item) is named after its entity number, which
    // folding changes: such ones count by class.
    const char * const mapName = entity->spawnArgs.GetString("name");

    if (mapName[0] == '\0')
    {
        return entity->spawnArgs.GetString("classname");
    }

    return folded.Contains(mapName) ? "world" : mapName;
}

PS2_COLD_FUNC void HashClipContact(CollisionHash & hash, FoldedNames & folded, const contactInfo_t & c)
{
    hash.Int(static_cast<int>(c.type));
    hash.Floats(c.point.ToFloatPtr(), 3);
    hash.Floats(c.normal.ToFloatPtr(), 3);
    hash.Floats(&c.dist, 1);
    hash.Int(c.contents);
    const char * const material = c.material != nullptr ? c.material->GetName() : "";
    hash.Bytes(material, strlen(material));
    const char * const entity = HitEntity(folded, c.entityNum);
    hash.Bytes(entity, strlen(entity));
    hash.Int(c.id);

    if (idStr::Cmp(entity, "world") != 0)
    {
        folded.firstOther = folded.otherHits == 0 ? entity : folded.firstOther;
        ++folded.otherHits;
    }
}

PS2_COLD_FUNC void HashClipTrace(CollisionHash & hash, FoldedNames & folded, const trace_t & trace)
{
    hash.Floats(&trace.fraction, 1);
    hash.Floats(trace.endpos.ToFloatPtr(), 3);
    hash.Floats(trace.endAxis.ToFloatPtr(), 9);

    if (trace.fraction < 1.0f)
    {
        HashClipContact(hash, folded, trace.c);
    }
}

PS2_COLD_FUNC void HashClip(const char * step)
{
    FoldedNames folded;
    folded.list = ps2::renderer::world::MergedEntities(*common->RW());
    folded.hash.Clear(1024, Max(1, static_cast<int>(folded.list.count)));

    for (u32 index = 0; index < folded.list.count; ++index)
    {
        const ps2::renderer::world::EntityRecord & record = folded.list.records[index];

        if ((record.flags & ps2::renderer::world::kEntityFolded) != 0)
        {
            folded.hash.Add(idStr::Hash(folded.list.names + record.nameOffset), static_cast<int>(index));
        }
    }

    const idBounds boxBounds(idVec3(-16.0f, -16.0f, 0.0f), idVec3(16.0f, 16.0f, 74.0f));
    idClipModel * const box = new (TAG_PHYSICS_CLIP) idClipModel(idTraceModel(boxBounds));
    static constexpr int kTranslations = 64;
    CollisionHash total;
    int entities = 0;
    int tests = 0;
    const uint64 start = Sys_Microseconds();

    for (u32 index = 0; index < folded.list.count; ++index)
    {
        const ps2::renderer::world::EntityRecord & record = folded.list.records[index];

        if ((record.flags & ps2::renderer::world::kEntityFolded) == 0)
        {
            continue;
        }

        // Around the entity's collision model as the cook placed it, or its origin.
        const idVec3 origin(record.origin[0], record.origin[1], record.origin[2]);
        const idMat3 axis(idVec3(record.axis[0][0], record.axis[0][1], record.axis[0][2]),
                          idVec3(record.axis[1][0], record.axis[1][1], record.axis[1][2]),
                          idVec3(record.axis[2][0], record.axis[2][1], record.axis[2][2]));
        idBounds bounds(origin);
        const cmHandle_t model = collisionModelManager->LoadModel(folded.list.names + record.modelOffset);
        idBounds local;

        if (model != 0 && collisionModelManager->GetModelBounds(model, local))
        {
            bounds.FromTransformedBounds(local, origin, axis);
        }

        bounds.ExpandSelf(32.0f);
        const float reach = Min(512.0f, (bounds[1] - bounds[0]).Length());
        unsigned int state = 0x9E3779B9u ^ (index * 7919u + 1u);
        CollisionHash hash;
        int entityTests = 0;
        folded.otherHits = 0;
        folded.firstOther = nullptr;

        for (int i = 0; i < kTranslations; ++i)
        {
            const idVec3 from = RandomPoint(state, bounds);
            idVec3 dir(RandomUnit(state) - 0.5f, RandomUnit(state) - 0.5f, RandomUnit(state) - 0.5f);
            dir.Normalize();
            const idVec3 to = from + dir * (reach * RandomUnit(state));
            trace_t trace{};

            if ((i & 1) != 0)
            {
                gameLocal.clip.TraceBounds(trace, from, to, boxBounds, -1, nullptr);
            }
            else
            {
                gameLocal.clip.TracePoint(trace, from, to, -1, nullptr);
            }

            HashClipTrace(hash, folded, trace);
            ++entityTests;
        }

        for (int i = 0; i < kTranslations / 8; ++i)
        {
            const idVec3 from = RandomPoint(state, bounds);
            const idRotation rotation(from, idVec3(0.0f, 0.0f, 1.0f), 180.0f * RandomUnit(state));
            trace_t trace{};
            gameLocal.clip.Rotation(trace, from, rotation, box, mat3_identity, -1, nullptr);
            HashClipTrace(hash, folded, trace);
            ++entityTests;
        }

        for (int i = 0; i < kTranslations / 4; ++i)
        {
            hash.Int(gameLocal.clip.Contents(RandomPoint(state, bounds), box, mat3_identity, -1, nullptr));
            ++entityTests;
        }

        contactInfo_t contacts[8];

        for (int i = 0; i < kTranslations / 8; ++i)
        {
            const int count = gameLocal.clip.Contacts(contacts, static_cast<int>(ps2::ArrayLength(contacts)), RandomPoint(state, bounds),
                                                      idVec6(0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f), 4.0f, box, mat3_identity, -1, nullptr);
            hash.Int(count);

            for (int c = 0; c < count; ++c)
            {
                HashClipContact(hash, folded, contacts[c]);
            }

            ++entityTests;
        }

        ps2::Log(ps2::LogLevel::Info, "[D3BFG] CLIP_HASH step=%s index=%u tests=%d hash=%08x name=%s other_hits=%d first_other=%s\n", step,
                 index, entityTests, hash.value, folded.list.names + record.nameOffset, folded.otherHits,
                 folded.firstOther != nullptr ? folded.firstOther : "-");
        total.Int(static_cast<int>(hash.value));
        tests += entityTests;
        ++entities;
    }

    delete box;
    const ps2::game::statics::FoldStats stats = ps2::game::statics::GetFoldStats();
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] CLIP_HASH_TOTAL step=%s entities=%d tests=%d hash=%08x folded=%d clip_models=%d us=%lld\n", step,
             entities, tests, total.value, stats.folded, stats.clipModels, static_cast<long long>(Sys_Microseconds() - start));
}

// ps2_mapspawn MAP [FRAMES [noworld] [verifyanims] [guis] [collision] [verifycollision] [collisionhash] [cliphash] [section N] [sectionhash] [aashash]]: ExecuteMapChange's load (without the renderer's
// and sound system's level-load calls, which M3.3 gives the PS2), FRAMES game frames, then
// MapShutdown. noworld spawns into Common's empty render world, to measure the game side alone;
// verifyanims checks the md5 animations' frames after the game frames, guis reports the window GUIs,
// collision the collision models, verifycollision checks collapsing their trees (load with
// ps2_cmLeafItems 0), collisionhash hashes every model's answers to fixed tests, cliphash the clip
// world's around each folded entity (compare with ps2_foldStatics 0); section N spawns the entities,
// render world, collision and AAS of a sectioned map's section N instead of the whole map's,
// sectionhash hashes the world model's answers to tests inside it (compare with ps2_sectionCollision 0)
// and aashash the AAS's routes inside it (compare with ps2_sectionAAS 0).
PS2_COLD_FUNC void MapSpawn(const idCmdArgs & args)
{
    bool noWorld = false;
    bool verifyAnims = false;
    bool guis = false;
    bool collision = false;
    bool verifyCollision = false;
    bool hashCollision = false;
    bool hashClip = false;
    bool hashSection = false;
    bool hashAas = false;
    int section = ps2::kWholeMap;
    bool usage = args.Argc() < 2;
    for (int i = 3; i < args.Argc(); ++i)
    {
        if (idStr::Icmp(args.Argv(i), "noworld") == 0)
        {
            noWorld = true;
        }
        else if (idStr::Icmp(args.Argv(i), "verifyanims") == 0)
        {
            verifyAnims = true;
        }
        else if (idStr::Icmp(args.Argv(i), "guis") == 0)
        {
            guis = true;
        }
        else if (idStr::Icmp(args.Argv(i), "collision") == 0)
        {
            collision = true;
        }
        else if (idStr::Icmp(args.Argv(i), "verifycollision") == 0)
        {
            verifyCollision = true;
        }
        else if (idStr::Icmp(args.Argv(i), "collisionhash") == 0)
        {
            hashCollision = true;
        }
        else if (idStr::Icmp(args.Argv(i), "cliphash") == 0)
        {
            hashClip = true;
        }
        else if (idStr::Icmp(args.Argv(i), "sectionhash") == 0)
        {
            hashSection = true;
        }
        else if (idStr::Icmp(args.Argv(i), "aashash") == 0)
        {
            hashAas = true;
        }
        else if (idStr::Icmp(args.Argv(i), "section") == 0 && i + 1 < args.Argc() && idStr::IsNumeric(args.Argv(i + 1)))
        {
            section = atoi(args.Argv(++i));
            usage = usage || section < 0;
        }
        else
        {
            usage = true;
        }
    }

    if (usage) [[unlikely]]
    {
        common->Printf("usage: ps2_mapspawn MAP [FRAMES [noworld] [verifyanims] [guis] [collision] [verifycollision] [collisionhash] [cliphash] [section N] [sectionhash] [aashash]] (as the map command names it, such as "
                       "game/mars_city1)\n");
        return;
    }

    if (game->IsInGame()) [[unlikely]]
    {
        common->Printf("ps2_mapspawn: the game holds a map; it spawns only from NOMAP\n");
        return;
    }

    const int frames = args.Argc() >= 3 ? atoi(args.Argv(2)) : kDefaultSpawnFrames;
    idStrStatic<MAX_OSPATH> fullMapName = "maps/";
    fullMapName += args.Argv(1);
    idStrStatic<MAX_OSPATH> mapName = args.Argv(1);
    mapName.StripPath();

    // A section's entities, collision and render world (unless noworld) are loose files beside the
    // map's (make sections-retail).
    if (section != ps2::kWholeMap)
    {
        static constexpr const char * kSectionFiles[] = { ".d3me", ".bcm", ".d3wd" };

        for (int file = 0; file < (noWorld ? 2 : 3); ++file)
        {
            idStrStatic<MAX_OSPATH> sectionName = fullMapName;
            sectionName += ".section";
            sectionName += section;
            sectionName += kSectionFiles[file];

            if (fileSystem->ReadFile(sectionName.c_str(), nullptr) < 0) [[unlikely]]
            {
                common->Printf("ps2_mapspawn: no section file %s\n", sectionName.c_str());
                return;
            }
        }
    }

    ps2::system::heap::ResetPeaks();
    ps2::system::lifecycle::PrintMemory("mapspawn-begin");

    int start = Sys_Milliseconds();
    fileSystem->BeginLevelLoad(args.Argv(1), nullptr, 0);
    fileSystem->EndLevelLoad();
    SpawnCheckpoint("container", start);

    // The map's window GUIs, tokenized (generated/guis/<map>.bgui), as renderSystem->Preload has
    // uiManager load them before the render world.
    start = Sys_Milliseconds();
    uiManager->Preload(args.Argv(1));
    SpawnCheckpoint("preload", start);

    // The render world first, as ExecuteMapChange loads it; the section stays selected until the map
    // is gone.
    start = Sys_Milliseconds();
    ps2::SelectMapSection(section);

    if (!common->RW()->InitFromMap(noWorld ? nullptr : fullMapName.c_str())) [[unlikely]]
    {
        ps2::SelectMapSection(ps2::kWholeMap);
        fileSystem->UnloadMapResources(mapName);
        common->Printf("ps2_mapspawn: could not load the render world of %s\n", fullMapName.c_str());
        return;
    }

    SpawnCheckpoint("world", start);

    // LoadMap (the cooked entities, collision, AAS, PVS), the map's script, every entity, the player.
    start = Sys_Milliseconds();
    game->InitFromNewMap(fullMapName.c_str(), common->RW(), common->SW(), GAME_SP, 0);
    const int entities = gameLocal.num_entities;
    const idPlayer * const player = gameLocal.GetLocalPlayer();
    SpawnCheckpoint("spawn", start);

    // Before the frames too: what the entities do in them can differ between spawns whose entity
    // numbers differ.
    if (hashClip)
    {
        HashClip("spawn");
    }

    // Game frames with an empty usercmd, as ExecuteMapChange's settling frames run.
    start = Sys_Milliseconds();
    idUserCmdMgr * const commands = new (TAG_GAME) idUserCmdMgr;
    int ran = 0;
    for (; ran < frames; ++ran)
    {
        commands->PutUserCmdForPlayer(0, usercmd_t());
        gameReturn_t result{};
        result.sessionCommand[0] = '\0';
        game->RunFrame(*commands, result);

        if (result.sessionCommand[0] != '\0') [[unlikely]]
        {
            common->Printf("ps2_mapspawn: frame %d asked for '%s'\n", ran, result.sessionCommand);
            break;
        }
    }

    delete commands;
    const int frameMs = Sys_Milliseconds() - start;
    SpawnCheckpoint("frames", start);

    if (verifyAnims)
    {
        VerifyAnims();
    }

    if (guis)
    {
        ReportGuis();
    }

    if (collision)
    {
        ReportCollision();
    }

    if (verifyCollision)
    {
        VerifyCollision();
    }

    if (hashCollision)
    {
        HashCollision();
    }

    if (hashClip)
    {
        HashClip("frames");
    }

    if (hashSection)
    {
        HashSectionCollision();
    }

    if (hashAas)
    {
        HashSectionAas();
    }

    const ps2::game::statics::FoldStats folded = ps2::game::statics::GetFoldStats();
    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] MAPSPAWN map=%s section=%d entities=%d spawned=%d folded=%d folded_clip_models=%d player=%d "
             "player_origin=%.1f,%.1f,%.1f frames=%d frame_ms=%d\n",
             args.Argv(1), section, entities, gameLocal.spawnedEntities.Num(), folded.folded, folded.clipModels, player != nullptr ? 1 : 0,
             static_cast<double>(player != nullptr ? player->GetPhysics()->GetOrigin().x : 0.0f),
             static_cast<double>(player != nullptr ? player->GetPhysics()->GetOrigin().y : 0.0f),
             static_cast<double>(player != nullptr ? player->GetPhysics()->GetOrigin().z : 0.0f), ran,
             ran > 0 ? frameMs / ran : 0);

    start = Sys_Milliseconds();
    game->MapShutdown();
    SpawnCheckpoint("shutdown", start);

    start = Sys_Milliseconds();
    common->RW()->InitFromMap(nullptr);
    ps2::SelectMapSection(ps2::kWholeMap);
    fileSystem->UnloadMapResources(mapName);
    SpawnCheckpoint("end", start);
}

} // namespace

namespace ps2::game
{

PS2_COLD_FUNC void InitMapData()
{
    cmdSystem->AddCommand("ps2_mapdata", MapData, CMD_FL_SYSTEM,
                          CMD_DESC("load a map's game data step by step with memory checkpoints, then free it"));
    cmdSystem->AddCommand("ps2_mapspawn", MapSpawn, CMD_FL_SYSTEM,
                          CMD_DESC("load a map's render world, spawn it, run game frames and shut it down, with memory checkpoints"));
    cmdSystem->AddCommand("ps2_verifyAAS", VerifyAas, CMD_FL_SYSTEM,
                          CMD_DESC("load a map's cooked AAS files and their text, and compare every table"));
}

} // namespace ps2::game

#endif // PS2_D3BFG_DEBUG

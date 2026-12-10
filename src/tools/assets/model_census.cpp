// ================================================================================================
// File: model_census.cpp
// Brief: The R4 census of the retail md5 meshes and animations (see model_census.h).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/model_census.h"

#include "assets/json.h"
#include "assets/md5.h"
#include "assets/resources.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <numbers>
#include <set>
#include <vector>

namespace assets
{
namespace
{

namespace fs = std::filesystem;

static constexpr std::array<std::size_t, 5> kVertexCaps = { 32, 40, 48, 56, 64 };
static constexpr std::array<std::size_t, 3> kPaletteCaps = { 16, 24, 32 };
// The quantization schemes the census prices: bits per component and how rotations are stored.
struct Scheme
{
    int bits;
    Md5Rotations rotations;
    const char * label;
};

static constexpr std::array<Scheme, 5> kSchemes = { {
    { 16, Md5Rotations::Xyz, "xyz 16" },
    { 16, Md5Rotations::SmallestThree, "s3 16" },
    { 12, Md5Rotations::SmallestThree, "s3 12" },
    { 10, Md5Rotations::SmallestThree, "s3 10" },
    { 8, Md5Rotations::SmallestThree, "s3 8" },
} };

// A dropped frame passes when its joints stay this close (units, degrees) to the original.
static constexpr float kHalfRatePosition = 0.1f;
static constexpr float kHalfRateRotation = 0.25f;
static constexpr std::size_t kInputHalfQwords = 295; // a VU1 input half below the batch state (vu.h)
static constexpr std::size_t kJointQwords = 3;       // an idJointMat's three rows
static constexpr std::size_t kBatchHeaderQwords = 2;

// The scene's models and the animations each one plays (E1).
struct SceneModel
{
    const char * label;
    const char * mesh;
    const char * anims; // a directory whose direct .bmd5anim files are its animations, or null
};

static constexpr std::array<SceneModel, 4> kScene = { {
    { "view pistol", "generated/rendermodels/models/md5/weapons/pistol_view/viewpistol.bmd5mesh", "generated/anim/models/md5/weapons/pistol_view/" },
    { "marine", "generated/rendermodels/models/md5/chars/marine.bmd5mesh", "generated/anim/models/md5/chars/" },
    { "sarge's head", "generated/rendermodels/models/md5/heads/sarge/sarge.bmd5mesh", nullptr },
    { "hellknight", "generated/rendermodels/models/md5/monsters/hellknight/hellknight.bmd5mesh", "generated/anim/models/md5/monsters/hellknight/" },
} };

struct Simulation
{
    std::size_t vertexCap = 0;
    std::size_t paletteCap = 0;
    bool grow = true;
    Md5Batching batching;
};

struct MeshRecord
{
    std::string name;
    std::string container;
    std::size_t joints = 0;
    std::size_t surfaces = 0;
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    std::array<std::size_t, 4> classes = {};
    std::size_t largestMeshJoints = 0;
    float reach = 0.0f;  // largest maxJointVertDist
    float extent = 0.0f; // largest axis of the bind pose's bounds
    std::array<float, 2> uvMin = { 0.0f, 0.0f };
    std::array<float, 2> uvMax = { 0.0f, 0.0f };
    std::size_t mirrorBytes = 0; // id's idDrawVert copy and indexes
    std::vector<Simulation> simulations;
};

struct AnimRecord
{
    std::string name;
    std::string container;
    int frames = 0;
    int frameRate = 0;
    std::size_t joints = 0;
    std::size_t components = 0;
    std::size_t translationChannels = 0;
    std::size_t rotatingJoints = 0;
    std::array<Md5AnimError, kSchemes.size()> quantized = {};
    Md5AnimError halved;
};

// The bytes of an anim's frames, bounds and channel ranges over 'frames' frames: as float (no
// scheme), or under 'scheme' with s16 bounds and a float minimum and range per translation channel.
std::size_t AnimBytes(const AnimRecord & anim, const Scheme * scheme, int frames)
{
    const std::size_t count = static_cast<std::size_t>(frames);

    if (scheme == nullptr)
    {
        return anim.components * count * 4 + count * 24;
    }

    const std::size_t bits = static_cast<std::size_t>(scheme->bits);
    const std::size_t rotationBits = scheme->rotations == Md5Rotations::Xyz ? (anim.components - anim.translationChannels) * bits
                                                                             : anim.rotatingJoints * (3 * bits + 2);
    const std::size_t frameBits = anim.translationChannels * bits + rotationBits;
    return (frameBits * count + 7) / 8 + anim.translationChannels * 8 + count * 12;
}

int HalvedFrames(int frames)
{
    return frames / 2 + 1;
}

std::string Number(double value, int decimals = 3)
{
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    return text;
}

std::string Number(float value, int decimals = 3)
{
    return Number(static_cast<double>(value), decimals);
}

std::string Megabytes(std::size_t bytes)
{
    return Number(static_cast<double>(bytes) / (1024.0 * 1024.0), 2) + " MiB";
}

bool EndsWith(const std::string & text, const char * suffix)
{
    const std::size_t length = std::char_traits<char>::length(suffix);
    return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
}

bool Multiplayer(const std::string & stem)
{
    return stem.starts_with("d3dm") || stem.starts_with("d3ctf") || stem.starts_with("d3xpdm");
}

MeshRecord MeasureMesh(const std::string & name, const std::string & container, const Md5Model & model)
{
    MeshRecord record;
    record.name = name;
    record.container = container;
    record.joints = model.jointNames.size();
    record.surfaces = model.meshes.size();
    std::array<float, 3> low = { 1e30f, 1e30f, 1e30f };
    std::array<float, 3> high = { -1e30f, -1e30f, -1e30f };
    record.uvMin = { 1e30f, 1e30f };
    record.uvMax = { -1e30f, -1e30f };

    for (const Md5Mesh & mesh : model.meshes)
    {
        record.vertices += mesh.vertices.size();
        record.triangles += mesh.indices.size() / 3;
        record.largestMeshJoints = std::max(record.largestMeshJoints, mesh.meshJoints.size());
        record.reach = std::max(record.reach, mesh.maxJointVertDist);
        record.mirrorBytes += mesh.vertices.size() * 32 + mesh.indices.size() * 2;
        const std::array<std::size_t, 4> classes = Md5WeightClasses(mesh);

        for (std::size_t index = 0; index < 4; ++index)
        {
            record.classes[index] += classes[index];
        }

        for (const Md5Vertex & vertex : mesh.vertices)
        {
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                low[axis] = std::min(low[axis], vertex.position[axis]);
                high[axis] = std::max(high[axis], vertex.position[axis]);
            }

            for (std::size_t axis = 0; axis < 2; ++axis)
            {
                record.uvMin[axis] = std::min(record.uvMin[axis], vertex.uv[axis]);
                record.uvMax[axis] = std::max(record.uvMax[axis], vertex.uv[axis]);
            }
        }
    }

    for (std::size_t axis = 0; axis < 3 && record.vertices != 0; ++axis)
    {
        record.extent = std::max(record.extent, high[axis] - low[axis]);
    }

    if (record.vertices == 0)
    {
        record.uvMin = { 0.0f, 0.0f };
        record.uvMax = { 0.0f, 0.0f };
    }

    for (const std::size_t vertexCap : kVertexCaps)
    {
        for (const std::size_t paletteCap : kPaletteCaps)
        {
            for (const bool grow : { true, false })
            {
                Simulation simulation;
                simulation.vertexCap = vertexCap;
                simulation.paletteCap = paletteCap;
                simulation.grow = grow;

                for (const Md5Mesh & mesh : model.meshes)
                {
                    const Md5Batching batching = SimulateMd5Batches(mesh, vertexCap, paletteCap, grow);
                    simulation.batching.fits = simulation.batching.fits && batching.fits;
                    simulation.batching.batches += batching.batches;
                    simulation.batching.vertices += batching.vertices;
                    simulation.batching.largestPalette = std::max(simulation.batching.largestPalette, batching.largestPalette);
                    simulation.batching.largestTriangles = std::max(simulation.batching.largestTriangles, batching.largestTriangles);
                    simulation.batching.paletteJoints += batching.paletteJoints;
                }

                record.simulations.push_back(simulation);
            }
        }
    }

    return record;
}

AnimRecord MeasureAnim(const std::string & name, const std::string & container, const Md5Anim & anim)
{
    AnimRecord record;
    record.name = name;
    record.container = container;
    record.frames = anim.frames;
    record.frameRate = anim.frameRate;
    record.joints = anim.joints.size();
    record.components = static_cast<std::size_t>(anim.animatedComponents);

    for (const Md5AnimJoint & joint : anim.joints)
    {
        record.translationChannels += static_cast<std::size_t>(std::popcount(static_cast<unsigned>(joint.animBits & 7)));
        record.rotatingJoints += (joint.animBits & 0x38) != 0 ? 1U : 0U;
    }

    for (std::size_t index = 0; index < kSchemes.size(); ++index)
    {
        record.quantized[index] = QuantizeMd5Anim(anim, kSchemes[index].bits, kSchemes[index].rotations);
    }

    record.halved = HalveMd5AnimRate(anim);
    return record;
}

// The qwords a full batch would take in a VU1 input half: palette, header, a u16 index per corner
// and the vertices at 'vertexQwords' each.
std::size_t BatchQwords(std::size_t vertexCap, std::size_t paletteCap, std::size_t triangles, std::size_t vertexQwords)
{
    return paletteCap * kJointQwords + kBatchHeaderQwords + (triangles * 3 + 7) / 8 + vertexCap * vertexQwords;
}

float Percentile(std::vector<float> values, double share)
{
    if (values.empty())
    {
        return 0.0f;
    }

    std::sort(values.begin(), values.end());
    const std::size_t index = std::min(values.size() - 1, static_cast<std::size_t>(share * static_cast<double>(values.size() - 1) + 0.5));
    return values[index];
}

std::string ErrorJson(const Md5AnimError & error)
{
    return "{ \"position\": " + Number(error.position, 5) + ", \"rotation_degrees\": " + Number(error.rotationDegrees, 5) + " }";
}

// The largest error a skinned vertex takes from a joint error: the joint's own displacement plus its
// rotation swung over the farthest vertex the joint weights.
float VertexError(const Md5AnimError & error, float reach)
{
    return error.position + error.rotationDegrees * std::numbers::pi_v<float> / 180.0f * reach;
}

} // namespace

bool RunModelCensus(const fs::path & data, const fs::path & output, std::string & error)
{
    // The containers in the engine's order: _common, _ordered, then each campaign map's.
    std::vector<fs::path> containers = { data / "_common.resources", data / "_ordered.resources" };
    std::vector<fs::path> maps;
    std::error_code code;

    for (const fs::directory_entry & entry : fs::directory_iterator(data / "maps", code))
    {
        const fs::path path = entry.path();

        if (path.extension() == ".resources" && !Multiplayer(path.stem().string()))
        {
            maps.push_back(path);
        }
    }

    if (code)
    {
        error = "cannot list " + (data / "maps").string() + ": " + code.message();
        return false;
    }

    std::sort(maps.begin(), maps.end());
    containers.insert(containers.end(), maps.begin(), maps.end());
    std::map<std::string, MeshRecord> meshes;
    std::map<std::string, AnimRecord> anims;
    std::map<std::string, std::pair<std::set<std::string>, std::set<std::string> > > perContainer;
    std::vector<std::uint8_t> bytes;

    for (std::size_t index = 0; index < containers.size(); ++index)
    {
        ResourceContainer container;
        const std::string label = containers[index].stem().string();

        if (!container.Open(containers[index], index, error))
        {
            error = containers[index].string() + ": " + error;
            return false;
        }

        for (const ResourceEntry & entry : container.Entries())
        {
            const bool mesh = EndsWith(entry.name, ".bmd5mesh");
            const bool anim = EndsWith(entry.name, ".bmd5anim");

            if (!mesh && !anim)
            {
                continue;
            }

            (mesh ? perContainer[label].first : perContainer[label].second).insert(entry.name);

            if ((mesh && meshes.contains(entry.name)) || (anim && anims.contains(entry.name)))
            {
                continue;
            }

            if (!container.Read(entry, bytes, error))
            {
                error = label + ": " + entry.name + ": " + error;
                return false;
            }

            if (mesh)
            {
                Md5Model model;

                if (!ParseMd5Mesh(bytes, model, error))
                {
                    error = label + ": " + entry.name + ": " + error;
                    return false;
                }

                meshes.emplace(entry.name, MeasureMesh(entry.name, label, model));
            }
            else
            {
                Md5Anim parsed;

                if (!ParseMd5Anim(bytes, parsed, error))
                {
                    error = label + ": " + entry.name + ": " + error;
                    return false;
                }

                anims.emplace(entry.name, MeasureAnim(entry.name, label, parsed));
            }
        }
    }

    // --------------------------------------------------------------------------------------------
    // Totals
    // --------------------------------------------------------------------------------------------

    std::string text;
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    std::size_t mirror = 0;
    std::size_t mostJoints = 0;
    std::size_t mostMeshJoints = 0;
    float largestExtent = 0.0f;
    float largestUv = 0.0f;
    std::array<std::size_t, 4> classes = {};

    for (const auto & [name, mesh] : meshes)
    {
        vertices += mesh.vertices;
        triangles += mesh.triangles;
        mirror += mesh.mirrorBytes;
        mostJoints = std::max(mostJoints, mesh.joints);
        mostMeshJoints = std::max(mostMeshJoints, mesh.largestMeshJoints);
        largestExtent = std::max(largestExtent, mesh.extent);
        largestUv = std::max({ largestUv, std::fabs(mesh.uvMin[0]), std::fabs(mesh.uvMin[1]), std::fabs(mesh.uvMax[0]), std::fabs(mesh.uvMax[1]) });

        for (std::size_t index = 0; index < 4; ++index)
        {
            classes[index] += mesh.classes[index];
        }
    }

    text += "md5 census: " + std::to_string(meshes.size()) + " meshes, " + std::to_string(anims.size()) + " animations in " +
            std::to_string(containers.size()) + " containers (_common, _ordered and " + std::to_string(maps.size()) + " campaign maps)\n\n";
    text += "Meshes: " + std::to_string(vertices) + " vertices, " + std::to_string(triangles) + " triangles; id's idDrawVert copies " +
            Megabytes(mirror) + "\n";
    text += "  joints: up to " + std::to_string(mostJoints) + " a model, " + std::to_string(mostMeshJoints) + " a surface\n";
    text += "  weights per vertex: one " + Number(100.0 * static_cast<double>(classes[0]) / static_cast<double>(vertices), 1) + " %, two " +
            Number(100.0 * static_cast<double>(classes[1]) / static_cast<double>(vertices), 1) + " %, three " +
            Number(100.0 * static_cast<double>(classes[2]) / static_cast<double>(vertices), 1) + " %, four " +
            Number(100.0 * static_cast<double>(classes[3]) / static_cast<double>(vertices), 1) + " %\n";
    text += "  bind pose: largest extent " + Number(largestExtent, 1) + " units, an s16 step over it " +
            Number(largestExtent / 65535.0f, 4) + "; UVs within +-" + Number(largestUv, 2) + "\n\n";

    text += "Batches (grown in joint-set order; vertices summed over batches against the meshes' own):\n";
    text += "  cap  palette  batches  duplication  joints/batch  largest tris  qwords at 2/3 a vertex (input half 295)\n";

    for (std::size_t simulation = 0; simulation < meshes.begin()->second.simulations.size(); ++simulation)
    {
        std::size_t batches = 0;
        std::size_t batched = 0;
        std::size_t largestTriangles = 0;
        std::size_t paletteJoints = 0;
        bool fits = true;
        const Simulation & first = meshes.begin()->second.simulations[simulation];

        if (!first.grow)
        {
            continue;
        }

        for (const auto & [name, mesh] : meshes)
        {
            const Simulation & entry = mesh.simulations[simulation];
            batches += entry.batching.batches;
            batched += entry.batching.vertices;
            largestTriangles = std::max(largestTriangles, entry.batching.largestTriangles);
            paletteJoints += entry.batching.paletteJoints;
            fits = fits && entry.batching.fits;
        }

        const std::size_t two = BatchQwords(first.vertexCap, first.paletteCap, largestTriangles, 2);
        const std::size_t three = BatchQwords(first.vertexCap, first.paletteCap, largestTriangles, 3);
        char line[200];
        std::snprintf(line, sizeof(line), "  %3zu  %7zu  %7zu  %11s  %12s  %12zu  %4zu%s / %4zu%s%s\n", first.vertexCap, first.paletteCap, batches,
                      (Number(static_cast<double>(batched) / static_cast<double>(vertices), 3) + "x").c_str(),
                      Number(static_cast<double>(paletteJoints) / static_cast<double>(std::max<std::size_t>(batches, 1)), 1).c_str(), largestTriangles, two,
                      two <= kInputHalfQwords ? "" : "!", three, three <= kInputHalfQwords ? "" : "!", fits ? "" : "  (a triangle over the palette)");
        text += line;
    }

    {
        std::size_t sequential = 0;
        std::size_t grown = 0;

        for (const auto & [name, mesh] : meshes)
        {
            for (const Simulation & entry : mesh.simulations)
            {
                if (entry.vertexCap == 40 && entry.paletteCap == 24)
                {
                    (entry.grow ? grown : sequential) += entry.batching.vertices;
                }
            }
        }

        text += "  at 40/24 in file order instead: " + Number(static_cast<double>(sequential) / static_cast<double>(vertices), 3) + "x against " +
                Number(static_cast<double>(grown) / static_cast<double>(vertices), 3) + "x grown\n\n";
    }

    std::size_t floatBytes = 0;
    std::array<std::size_t, kSchemes.size()> quantizedBytes = {};
    std::array<std::size_t, kSchemes.size()> selectiveBytes = {};
    std::array<std::vector<float>, kSchemes.size()> positions;
    std::array<std::vector<float>, kSchemes.size()> rotations;
    std::vector<float> halvedPositions;
    std::vector<float> halvedRotations;
    std::size_t frames = 0;
    std::size_t halvable = 0;

    for (const auto & [name, anim] : anims)
    {
        // Half rate only where every dropped frame stays within the pass tolerance.
        const bool halve = anim.halved.position <= kHalfRatePosition && anim.halved.rotationDegrees <= kHalfRateRotation;
        const int kept = halve ? HalvedFrames(anim.frames) : anim.frames;
        frames += static_cast<std::size_t>(anim.frames);
        floatBytes += AnimBytes(anim, nullptr, anim.frames);
        halvable += halve ? 1U : 0U;

        for (std::size_t index = 0; index < kSchemes.size(); ++index)
        {
            quantizedBytes[index] += AnimBytes(anim, &kSchemes[index], anim.frames);
            selectiveBytes[index] += AnimBytes(anim, &kSchemes[index], kept);
            positions[index].push_back(anim.quantized[index].position);
            rotations[index].push_back(anim.quantized[index].rotationDegrees);
        }

        halvedPositions.push_back(anim.halved.position);
        halvedRotations.push_back(anim.halved.rotationDegrees);
    }

    text += "Animations: " + std::to_string(frames) + " frames; frames and bounds as float " + Megabytes(floatBytes) + "\n";
    text += "  joint errors in model space, max / p99 / median over the animations (each its worst frame and joint)\n";
    text += "  scheme        bytes   +half rate   position (units)              rotation (degrees)\n";

    for (std::size_t index = 0; index < kSchemes.size(); ++index)
    {
        char line[240];
        std::snprintf(line, sizeof(line), "  %-8s %10s   %10s   %9s / %-7s / %-7s   %7s / %-6s / %-6s\n", kSchemes[index].label,
                      Megabytes(quantizedBytes[index]).c_str(), Megabytes(selectiveBytes[index]).c_str(),
                      Number(Percentile(positions[index], 1.0), 3).c_str(), Number(Percentile(positions[index], 0.99), 4).c_str(),
                      Number(Percentile(positions[index], 0.5), 4).c_str(), Number(Percentile(rotations[index], 1.0), 3).c_str(),
                      Number(Percentile(rotations[index], 0.99), 3).c_str(), Number(Percentile(rotations[index], 0.5), 3).c_str());
        text += line;
    }

    {
        char line[240];
        std::snprintf(line, sizeof(line), "  half rate (float, every anim)          %9s / %-7s / %-7s   %7s / %-6s / %-6s\n",
                      Number(Percentile(halvedPositions, 1.0), 3).c_str(), Number(Percentile(halvedPositions, 0.99), 4).c_str(),
                      Number(Percentile(halvedPositions, 0.5), 4).c_str(), Number(Percentile(halvedRotations, 1.0), 3).c_str(),
                      Number(Percentile(halvedRotations, 0.99), 3).c_str(), Number(Percentile(halvedRotations, 0.5), 3).c_str());
        text += line;
    }

    text += "  +half rate: only the " + std::to_string(halvable) + " animations whose dropped frames stay within " + Number(kHalfRatePosition, 2) +
            " units and " + Number(kHalfRateRotation, 2) + " degrees drop them\n";

    {
        std::vector<const AnimRecord *> worst;

        for (const auto & [name, anim] : anims)
        {
            worst.push_back(&anim);
        }

        std::sort(worst.begin(), worst.end(), [](const AnimRecord * a, const AnimRecord * b)
        {
            return a->quantized[1].position > b->quantized[1].position;
        });

        text += "  worst under s3 16:";

        for (std::size_t index = 0; index < 3 && index < worst.size(); ++index)
        {
            text += std::string(index == 0 ? " " : ", ") + worst[index]->name.substr(std::string("generated/anim/").size()) + " " +
                    Number(worst[index]->quantized[1].position, 3) + " units";
        }

        text += "\n";
    }

    text += "\n";

    // --------------------------------------------------------------------------------------------
    // The scene
    // --------------------------------------------------------------------------------------------

    text += "The scene (E1):\n";

    for (const SceneModel & scene : kScene)
    {
        const auto found = meshes.find(scene.mesh);

        if (found == meshes.end())
        {
            error = "the scene's mesh is missing: " + std::string(scene.mesh);
            return false;
        }

        const MeshRecord & mesh = found->second;
        std::size_t batches = 0;
        std::string duplication;

        for (const Simulation & entry : mesh.simulations)
        {
            if (entry.grow && entry.vertexCap == 40 && entry.paletteCap == 24)
            {
                batches = entry.batching.batches;
                duplication = Number(static_cast<double>(entry.batching.vertices) / static_cast<double>(std::max<std::size_t>(mesh.vertices, 1)), 2);
            }
        }

        text += "  " + std::string(scene.label) + " (" + mesh.container + "): " + std::to_string(mesh.vertices) + " vertices, " +
                std::to_string(mesh.triangles) + " triangles, " + std::to_string(mesh.surfaces) + " surfaces, " + std::to_string(mesh.joints) +
                " joints (" + std::to_string(mesh.largestMeshJoints) + " a surface), reach " + Number(mesh.reach, 1) + ", " +
                std::to_string(batches) + " batches at 40/24 (" + duplication + "x)\n";

        if (scene.anims == nullptr)
        {
            continue;
        }

        const std::string directory(scene.anims);
        std::size_t count = 0;
        std::size_t sceneFloat = 0;
        std::array<Md5AnimError, kSchemes.size()> worst = {};
        Md5AnimError worstHalved;

        for (const auto & [name, anim] : anims)
        {
            if (!name.starts_with(directory) || name.find('/', directory.size()) != std::string::npos)
            {
                continue;
            }

            ++count;
            sceneFloat += AnimBytes(anim, nullptr, anim.frames);

            for (std::size_t index = 0; index < kSchemes.size(); ++index)
            {
                worst[index].position = std::max(worst[index].position, anim.quantized[index].position);
                worst[index].rotationDegrees = std::max(worst[index].rotationDegrees, anim.quantized[index].rotationDegrees);
            }

            worstHalved.position = std::max(worstHalved.position, anim.halved.position);
            worstHalved.rotationDegrees = std::max(worstHalved.rotationDegrees, anim.halved.rotationDegrees);
        }

        text += "    " + std::to_string(count) + " animations in " + directory.substr(std::string("generated/anim/").size()) + ", " +
                Megabytes(sceneFloat) + " as float; worst vertex error bound:";

        for (std::size_t index = 0; index < kSchemes.size(); ++index)
        {
            text += std::string(index == 0 ? " " : ", ") + kSchemes[index].label + " " + Number(VertexError(worst[index], mesh.reach), 4);
        }

        text += ", half rate " + Number(VertexError(worstHalved, mesh.reach), 3) + "\n";
    }

    text += "\n";

    // --------------------------------------------------------------------------------------------
    // Per container
    // --------------------------------------------------------------------------------------------

    text += "Per container (its own files; _common's and _ordered's are shared by every map):\n";
    text += "  container                meshes  vertices   idDrawVert    anims    float      s3 16\n";

    for (const fs::path & path : containers)
    {
        const std::string label = path.stem().string();
        const auto found = perContainer.find(label);

        if (found == perContainer.end())
        {
            continue;
        }

        std::size_t containerVertices = 0;
        std::size_t containerMirror = 0;
        std::size_t containerFloat = 0;
        std::size_t containerQuantized = 0;

        for (const std::string & name : found->second.first)
        {
            containerVertices += meshes.at(name).vertices;
            containerMirror += meshes.at(name).mirrorBytes;
        }

        for (const std::string & name : found->second.second)
        {
            containerFloat += AnimBytes(anims.at(name), nullptr, anims.at(name).frames);
            containerQuantized += AnimBytes(anims.at(name), &kSchemes[1], anims.at(name).frames);
        }

        char line[200];
        std::snprintf(line, sizeof(line), "  %-22s %7zu %9zu %12s %8zu %10s %10s\n", label.c_str(), found->second.first.size(), containerVertices,
                      Megabytes(containerMirror).c_str(), found->second.second.size(), Megabytes(containerFloat).c_str(),
                      Megabytes(containerQuantized).c_str());
        text += line;
    }

    // --------------------------------------------------------------------------------------------
    // The JSON record
    // --------------------------------------------------------------------------------------------

    std::string json = "{\n  \"version\": 1,\n  \"meshes\": [";
    bool firstEntry = true;

    for (const auto & [name, mesh] : meshes)
    {
        json += std::string(firstEntry ? "" : ",") + "\n    { \"name\": " + JsonString(name) + ", \"container\": " + JsonString(mesh.container) +
                ", \"joints\": " + std::to_string(mesh.joints) + ", \"surfaces\": " + std::to_string(mesh.surfaces) +
                ", \"vertices\": " + std::to_string(mesh.vertices) + ", \"triangles\": " + std::to_string(mesh.triangles) +
                ", \"weight_classes\": [" + std::to_string(mesh.classes[0]) + ", " + std::to_string(mesh.classes[1]) + ", " +
                std::to_string(mesh.classes[2]) + ", " + std::to_string(mesh.classes[3]) + "], \"surface_joints\": " +
                std::to_string(mesh.largestMeshJoints) + ", \"reach\": " + Number(mesh.reach, 3) + ", \"extent\": " + Number(mesh.extent, 3) +
                ", \"uv\": [" + Number(mesh.uvMin[0], 4) + ", " + Number(mesh.uvMin[1], 4) + ", " + Number(mesh.uvMax[0], 4) + ", " +
                Number(mesh.uvMax[1], 4) + "], \"mirror_bytes\": " + std::to_string(mesh.mirrorBytes) + ", \"batching\": [";

        for (std::size_t index = 0; index < mesh.simulations.size(); ++index)
        {
            const Simulation & entry = mesh.simulations[index];
            json += std::string(index == 0 ? "" : ", ") + "[" + std::to_string(entry.vertexCap) + ", " + std::to_string(entry.paletteCap) + ", " +
                    (entry.grow ? "\"grow\"" : "\"file\"") + ", " + std::to_string(entry.batching.batches) + ", " +
                    std::to_string(entry.batching.vertices) + ", " + std::to_string(entry.batching.largestTriangles) + "]";
        }

        json += "] }";
        firstEntry = false;
    }

    json += "\n  ],\n  \"animations\": [";
    firstEntry = true;

    for (const auto & [name, anim] : anims)
    {
        json += std::string(firstEntry ? "" : ",") + "\n    { \"name\": " + JsonString(name) + ", \"container\": " + JsonString(anim.container) +
                ", \"frames\": " + std::to_string(anim.frames) + ", \"frame_rate\": " + std::to_string(anim.frameRate) +
                ", \"joints\": " + std::to_string(anim.joints) + ", \"components\": " + std::to_string(anim.components) +
                ", \"float_bytes\": " + std::to_string(AnimBytes(anim, nullptr, anim.frames));

        for (std::size_t index = 0; index < kSchemes.size(); ++index)
        {
            json += ", " + JsonString(kSchemes[index].label) + ": " + ErrorJson(anim.quantized[index]);
        }

        json += ", \"half_rate\": " + ErrorJson(anim.halved) + " }";
        firstEntry = false;
    }

    json += "\n  ]\n}\n";

    fs::create_directories(output, code);

    if (code)
    {
        error = "cannot create " + output.string() + ": " + code.message();
        return false;
    }

    for (const auto & [file, content] : { std::pair<std::string, const std::string *>("models.census.json", &json),
                                          std::pair<std::string, const std::string *>("models.census.txt", &text) })
    {
        std::ofstream stream(output / file, std::ios::binary | std::ios::trunc);
        stream.write(content->data(), static_cast<std::streamsize>(content->size()));

        if (!stream)
        {
            error = "cannot write " + (output / file).string();
            return false;
        }
    }

    std::cout << text;
    return true;
}

} // namespace assets

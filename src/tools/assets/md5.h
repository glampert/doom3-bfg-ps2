// ================================================================================================
// File: md5.h
// Brief: Read the retail binary md5 meshes and animations (generated/rendermodels/*.bmd5mesh,
// generated/anim/*.bmd5anim) and pose them with id's own joint arithmetic, for the R4 census and
// the skinned-mesh cook: what a mesh costs in VU1 batches and what quantization costs a pose.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace assets
{

// ------------------------------------------------------------------------------------------------
// Files
// ------------------------------------------------------------------------------------------------

// id's idJointQuat: a rotation (x, y, z, w) and a translation, relative to the parent joint.
struct Md5JointQuat
{
    std::array<float, 4> q = { 0.0f, 0.0f, 0.0f, 1.0f };
    std::array<float, 3> t = {};
};

// id's idJointMat: three rows of a 3x4 matrix, the translation in each row's last float.
using Md5JointMat = std::array<float, 12>;

// One skinned vertex: id's idDrawVert. 'joints' are model joint indices and 'weights' bytes summing to
// 255, heaviest first. The normal and tangent are id's bytes decoded (VERTEX_BYTE_TO_FLOAT, not
// renormalised) and the bitangent's sign (GetBiTangentSign): the bump cook's tangent frames.
struct Md5Vertex
{
    std::array<float, 3> position = {};
    std::array<float, 2> uv = {};
    std::array<std::uint8_t, 4> joints = {};
    std::array<std::uint8_t, 4> weights = {};
    std::array<float, 3> normal = {};
    std::array<float, 3> tangent = {};
    float bitangentSign = 1.0f;
};

struct Md5Mesh
{
    std::string material;
    std::vector<Md5Vertex> vertices;   // deformInfo's output vertices, in the bind pose
    std::vector<std::uint16_t> indices;
    std::vector<std::uint8_t> meshJoints; // the joints any vertex of the mesh weights
    float maxJointVertDist = 0.0f;        // farthest vertex from a joint it weights, in the bind pose
    bool eyeball = false;                 // its UVs are id's eyeball deform's (BakeEyeballDeform)
};

struct Md5Model
{
    std::vector<std::string> jointNames;
    std::vector<int> parents;                     // -1 for a root, otherwise below the joint's index
    std::vector<Md5JointQuat> defaultPose;        // parent-relative
    std::vector<Md5JointMat> invertedDefaultPose; // model space, inverted; rounded up to an even count
    std::vector<Md5Mesh> meshes;
};

// idRenderModelMD5::LoadBinaryModel's file, to its exact end: the static model record (no surfaces
// of its own) then the md5 part. Silhouette and shadow data are checked for size and skipped.
bool ParseMd5Mesh(std::span<const std::uint8_t> data, Md5Model & output, std::string & error);

// One joint of an animation: which of its six components (tx, ty, tz, qx, qy, qz; bits 0-5) the
// frames store, from 'firstComponent' on in that order.
struct Md5AnimJoint
{
    std::string name;
    int parent = -1;
    int animBits = 0;
    int firstComponent = 0;
};

struct Md5Anim
{
    int frames = 0;
    int frameRate = 0;
    int animLength = 0; // milliseconds
    int animatedComponents = 0;
    std::vector<std::array<float, 6> > bounds; // per frame: min then max
    std::vector<Md5AnimJoint> joints;
    std::vector<Md5JointQuat> baseFrame;
    std::vector<float> components;             // frames x animatedComponents
    std::array<float, 3> totalDelta = {};
};

// idMD5Anim::LoadBinary's file, to its exact end, every component and parent checked.
bool ParseMd5Anim(std::span<const std::uint8_t> data, Md5Anim & output, std::string & error);

// ------------------------------------------------------------------------------------------------
// Poses
// ------------------------------------------------------------------------------------------------

// One frame's parent-relative joints from 'components' (frames x animatedComponents, the anim's
// own or a quantized copy), as idMD5Anim::DecodeSingleFrame builds them (w from idQuat::CalcW).
void Md5DecodeFrame(const Md5Anim & anim, std::span<const float> components, int frame, std::vector<Md5JointQuat> & output);

// Model-space joint matrices from parent-relative joints: id's ConvertJointQuatsToJointMats then
// TransformJoints, operation for operation.
void Md5ModelSpace(std::span<const int> parents, std::span<const Md5JointQuat> local, std::vector<Md5JointMat> & output);

// ------------------------------------------------------------------------------------------------
// Census
// ------------------------------------------------------------------------------------------------

// The vertices each weight class holds: index 0 one weight, ... index 3 four.
std::array<std::size_t, 4> Md5WeightClasses(const Md5Mesh & mesh);

// Triangles grouped into batches of at most 'vertexCap' distinct vertices and 'paletteCap' distinct
// joints. Grown batches start from the next ungrouped triangle in joint-set order and add the
// fitting triangle sharing the most vertices with the batch; sequential ones take triangles in file
// order until one does not fit. A triangle needing more joints than the palette is refused.
struct Md5Batching
{
    std::size_t batches = 0;
    std::size_t vertices = 0;      // summed over batches (a vertex shared by two batches counts twice)
    std::size_t largestPalette = 0;
    std::size_t largestTriangles = 0;
    std::size_t paletteJoints = 0; // summed over batches: the joints each batch's palette sends
    bool fits = true;              // false when a triangle alone exceeds a cap
};

Md5Batching SimulateMd5Batches(const Md5Mesh & mesh, std::size_t vertexCap, std::size_t paletteCap, bool grow);

// The batches themselves: each its triangles (indices of the mesh's), its vertices in first-use order
// and its joints ascending, at most 'caps' of each.
struct Md5BatchCaps
{
    std::size_t vertices;
    std::size_t joints;
    std::size_t triangles;
};

struct Md5BatchPlan
{
    std::vector<std::uint32_t> triangles;
    std::vector<std::uint16_t> vertices;
    std::vector<std::uint8_t> joints;
};

// False when a triangle alone needs more joints than the caps allow (or a cap is too small).
bool BuildMd5Batches(const Md5Mesh & mesh, const Md5BatchCaps & caps, bool grow, std::vector<Md5BatchPlan> & output);

// id's R_EyeballDeform at the bind pose, for a mesh whose material has 'deform eyeBall': its
// triangles fall into islands sharing vertices, an eye (more than one triangle) and two single
// triangles; the nearer marks the eye's origin, whose normal and the way to the farther (the focus)
// project the eye's UVs, 0.5 + the vertex's offset from the origin along each. The single triangles
// are dropped and 'eyeball' set. False, the mesh unchanged, when the islands are not three (id draws
// nothing then).
bool BakeEyeballDeform(Md5Mesh & mesh, std::string & error);

// How a quantized animation stores its rotations: id's animated x, y and z with w rebuilt (Xyz), or
// each rotating joint's whole quaternion as the index of its largest component and the other three
// (SmallestThree), whose error does not grow as w nears zero.
enum class Md5Rotations
{
    Xyz,
    SmallestThree,
};

// What quantizing an animation costs. Rotation components become 'bits' signed bits (over [-1, 1]
// for Xyz, [-1/sqrt(2), 1/sqrt(2)] for SmallestThree); each translation channel 'bits' unsigned bits
// over its own range across the frames. Errors are the largest over every frame and joint, in model
// space: a joint's position (units) and its rotation (degrees).
struct Md5AnimError
{
    float position = 0.0f;
    float rotationDegrees = 0.0f;
};

Md5AnimError QuantizeMd5Anim(const Md5Anim & anim, int bits, Md5Rotations rotations);

// The largest difference between two model-space poses of the same joints: a joint's position and its
// rotation.
Md5AnimError Md5PoseError(std::span<const Md5JointMat> a, std::span<const Md5JointMat> b);

// What dropping every odd frame costs, each dropped frame rebuilt halfway between its neighbours
// as idMD5Anim::GetInterpolatedFrame blends two frames (translations lerped, rotations slerped).
Md5AnimError HalveMd5AnimRate(const Md5Anim & anim);

} // namespace assets

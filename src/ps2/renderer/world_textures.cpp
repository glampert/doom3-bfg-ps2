// ================================================================================================
// File: world_textures.cpp
// Brief: A cooked world's textures (the map's D3TX): residency in one VRAM arena with LRU eviction
// and in-chain uploads, and each batch's state, the VIF blocks the display list unpacks into the
// batch's input half for the world program to kick: the material's texture registers and drawing
// tags, and the lightmap page's TEX0 for the other context, or for a material pass the pass's
// texture with blending tags and its colour, evaluated once a frame where time drives it; and the
// sky box, drawn under the pass from the cooked cube faces. A pass may plan its textures first:
// they go in before it draws, the arena repacked when they will not fit around the ones resident.
// The package stays on the drive but for its tables: each texture's file is read into its own EE
// copy by the background loader when an area the pass draws, or one next to the view's, needs it.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/world_textures.h"
#include "ps2/renderer/world_packets.h"
#include "ps2/fnv.h"
#include "ps2/renderer/dma.h"
#include "ps2/renderer/pipeline_wait.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/texture.h"
#include "ps2/renderer/texture_format.h"
#include "ps2/renderer/vif.h"
#include "ps2/renderer/vram.h"
#include "ps2/renderer/vu.h"
#include "ps2/system/aio.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"

#include <algorithm>
#include <bit>
#include <fcntl.h>
#include <unistd.h>
#include <gif_tags.h>
#include <draw_primitives.h>
#include <gs_gp.h>
#include <kernel.h>

#include <idlib/precompiled.h> // TAG_RENDER

namespace ps2::renderer::world
{
namespace
{

// Each state block in its own cache lines (10 qwords rounded up to 64 bytes, a page's 3 to 4), so
// writing one back never touches another that a chain in flight reads.
static constexpr u32 kStateStrideQwords = 12;
static constexpr u32 kPageStrideQwords = 4;
// The passes area batches never draw: a texture matrix (their UVs are in their packets) or a deform
// the EE builds for a model's quads.
static constexpr u8 kModelOnlyPass = tex::kPackPassMatrix | tex::kPackPassSprite | tex::kPackPassTube;

// TEX0.TFX DECAL: the lightmap pass takes the texel's alpha alone, the frame its colour.
static constexpr u64 kTex0Decal = 1ULL << 35;

// A UI texture not bound for this many renderer frames gives its VRAM back (tex::ReleaseIdle), and the
// arena grows over it: about a second, so a HUD drawn every frame never leaves.
static constexpr u32 kUiIdleFrames = 30;

static constexpr u32 kGsBlockBytes = 256;

// EE memory the streamed copies keep for areas the view may come back to; the copies a pass wants are
// kept whatever this says. The plan's 1.5 MiB for an area ring's textures plus 0.5 MiB of lightmap
// pages (RENDERING_ARCHITECTURE.md 16.1); mars_city1's worst view and its neighbours want 1.98 MB.
static constexpr u32 kCopyBudgetBytes = 2U * 1024U * 1024U;

// Streaming reads (RENDERING_ARCHITECTURE.md 10.5). A pass's missing textures go to the loader in
// file order, neighbouring files gathered into one request (Run): every read call costs the drive's
// latency, which on a console outweighs a small texture's bytes (an 8 KB read took 33 ms from USB,
// 12 ms from the HDD). A run spans at most kRunSpanBytes of the file and kRunTextures textures, and
// reads through gaps of up to kRunGapBytes (textures already in, or not wanted) rather than seek.
// kMaxRuns requests and kMaxPendingReads textures are queued at once, of the loader's 32 slots.
static constexpr u32 kMaxRuns = 16;
static constexpr u32 kRunTextures = 32;
static constexpr u32 kRunSpanBytes = 128U * 1024U;
static constexpr u32 kRunGapBytes = 16U * 1024U;
static constexpr u32 kMaxPendingReads = 64;
static constexpr u8 kNoRun = 0xFF;

#if PS2_D3BFG_DEBUG
// Frame-by-frame captures (a showcase video): every pass waits for its drawn areas' textures, as after a
// jump, so no captured frame draws a fallback while its copy streams.
static idCVar s_streamWait("ps2_streamWait", "0", CVAR_SYSTEM | CVAR_BOOL, "debug: every textured pass waits for its drawn textures");
#endif // PS2_D3BFG_DEBUG

// COP0 Count runs at the EE clock: cycles per millisecond.
static constexpr u32 kCyclesPerMs = 294912;

// Moved state blocks per context and pass (MaterialState): a re-placed texture's materials, pages
// and passes each take one. Past them a batch draws as if its texture found no room.
static constexpr u32 kMovedBlocks = 128;

// A planned batch's texture use the pass has none of (PlanBatch).
static constexpr u32 kNoUse = 0xFFFFFFFFU;
static constexpr u16 kNoBlockSlot = 0xFFFFU;

// The GUI passes a pass plans at most (world.h's kMaxGuiDraws: one a run's pass at most), and the
// distinct textures they read.
static constexpr u32 kMaxGuiPlans = 384;
static constexpr u32 kMaxGuiTextures = 128;

// How much a pass wants a texture's copy.
enum class Want : u8
{
    None,
    Neighbour, // an area next to the view's: read ahead
    Drawn      // an area the pass draws
};

struct Slot
{
    u32 base;         // block address of the image while resident
    u32 lastFrame;    // the last world pass that drew it
    u32 plannedFrame; // the last world pass that planned it (PlanBatch): never evicted during it
    u32 generation; // changes with every upload, so stale states are rewritten
    bool resident;
    bool passOnly;  // only material passes draw it: evicted before any diffuse texture or page
    bool sky;       // a sky box face: evicted first, even after this frame drew it (below)
    // Streaming. The copy is the texture's file, 64-byte aligned; images[] holds its Image once it
    // landed (registers and blocks kept after the copy leaves, the stream pointer cleared).
    u8 * copy;
    u8 run;                     // the Run reading it in, kNoRun when no read is pending
    u32 gathered;               // the gathering (Textures::gatherStamp) that last listed it
    u32 wantedFrame;            // the last pass that wanted the copy: never evicted during it
    u32 uploadChain;            // the chain whose upload last REF'd the copy (dma::OpenChain)
    Want want;                  // this pass's (wantedFrame)
    bool loaded;                // 'copy' holds the validated file
    bool broken;                // its read or file was refused: never read again
};

// What one context's state block holds (a material's, a page's or a pass's), and the pass that last
// REF'd it. A block REF'd earlier in this pass is never rewritten: the chain reads it when the DMA
// runs, so its earlier batches would draw from the new address. A texture moved within the pass (a
// mid-pass eviction, then a reload elsewhere) takes a moved block from the context's pool instead,
// which the rest of the pass's batches of that state share.
struct MaterialState
{
    u32 generation[2];
    u32 focal[2];
    u32 referencedFrame[2];
    u32 movedFrame[2];
    u32 movedGeneration[2];
    qword_t * moved[2];
};

// A material pass at run time: its colour words this frame (0x80 = 1.0) and whether it draws, and
// what each context's colour block holds.
struct PassState
{
    u32 color[4];
    PassPhase phase;
    bool enabled;
    bool written[2];
    u32 writtenColor[2][4];
};

struct Range
{
    u32 start;
    u32 count;
};

// A read in flight: textures of neighbouring files, in file order, one piece of the request each.
// Its first 'landed' have landed already: a texture lands once the chunks that hold it have.
struct Run
{
    system::aio::Ticket ticket;
    u32 count; // 0: free
    u32 landed;
    u16 textures[kRunTextures];
    system::aio::Piece pieces[kRunTextures];
};

// The pass colour block's flag word (word 3 of its second qword): negative, where a lightmap page
// block has 1 (lit) or 0. The programs give every vertex the block's first qword as its colour.
static constexpr u32 kConstantColorFlag = 0xFFFFFFFFU;

static u64 TestState(u32 alphaRef)
{
    // Depth GEQUAL with writes (gs::BeginDepthPass); alpha-tested stages pass at alpha >= the
    // material's reference (0x80 = 1.0) and keep frame and depth where they fail, as id's
    // fragment discard does.
    return alphaRef != 0 ? GS_SET_TEST(1, 5, alphaRef, 0, 0, 0, 1, 2) : GS_SET_TEST(0, 0, 0, 0, 0, 0, 1, 2);
}

// log2 to about 1/200: the exponent plus a quadratic over the mantissa. TEX1.K holds 1/16 steps.
static float ApproxLog2(float value)
{
    const u32 bits = std::bit_cast<u32>(value);
    const float exponent = static_cast<float>(static_cast<int>((bits >> 23) & 0xFFU) - 127);
    const float mantissa = std::bit_cast<float>((bits & 0x007FFFFFU) | 0x3F800000U) - 1.0f;
    return exponent + mantissa * (1.3465f - 0.3465f * mantissa);
}

static void WriteState(qword_t * block, gs::DrawContext context, bool textured, u64 tex0, u64 tex1, u64 miptbp1, u64 miptbp2,
                       u64 clamp, u64 test, bool blended = false)
{
    const u64 c = context == gs::DrawContext::Ctx1 ? 1U : 0U;

    block[0].sw[0] = static_cast<s32>(dma::kVifNop);
    block[0].sw[1] = static_cast<s32>(dma::kVifNop);
    block[0].sw[2] = static_cast<s32>(dma::VifStcycl(1U, 1U));
    block[0].sw[3] = static_cast<s32>(dma::VifUnpack(dma::UnpackFormat::V4_32, vu::kBatchStateQwords, vu::kBatchStateOffset, true, false));

    block[1].dw[0] = GIF_SET_TAG(6, 1, 0, 0, GIF_FLG_PACKED, 1);
    block[1].dw[1] = GIF_REG_AD;
    block[2].dw[0] = tex0;
    block[2].dw[1] = GS_REG_TEX0_1 + c;
    block[3].dw[0] = tex1;
    block[3].dw[1] = GS_REG_TEX1_1 + c;
    block[4].dw[0] = miptbp1;
    block[4].dw[1] = GS_REG_MIPTBP1_1 + c;
    block[5].dw[0] = miptbp2;
    block[5].dw[1] = GS_REG_MIPTBP2_1 + c;
    block[6].dw[0] = clamp;
    block[6].dw[1] = GS_REG_CLAMP_1 + c;
    block[7].dw[0] = test;
    block[7].dw[1] = GS_REG_TEST_1 + c;
    block[8] = gs::DrawingTag(gs::Primitive::TriangleStrip, gs::VertexFormat::StColorPosition, context, textured, blended);
    block[9] = gs::DrawingTag(gs::Primitive::Triangle, gs::VertexFormat::StColorPosition, context, textured, blended);

    SyncDCache(block, block + kStateStrideQwords);
}

// The page's A+D packet, with word 3 of its register qword the program's flag.
static void WritePage(qword_t * block, gs::DrawContext context, u64 tex0, u32 pass)
{
    const u64 other = gs::OtherContext(context) == gs::DrawContext::Ctx1 ? 1U : 0U;

    block[0].sw[0] = static_cast<s32>(dma::kVifNop);
    block[0].sw[1] = static_cast<s32>(dma::kVifNop);
    block[0].sw[2] = static_cast<s32>(dma::VifStcycl(1U, 1U));
    block[0].sw[3] = static_cast<s32>(dma::VifUnpack(dma::UnpackFormat::V4_32, vu::kBatchLightmapQwords, vu::kBatchLightmapOffset, true, false));
    block[1].dw[0] = GIF_SET_TAG(1, 1, 0, 0, GIF_FLG_PACKED, 1);
    block[1].dw[1] = GIF_REG_AD;
    block[2].dw[0] = tex0;
    block[2].dw[1] = (GS_REG_TEX0_1 + other) | (static_cast<u64>(pass) << 32);

    SyncDCache(block, block + kPageStrideQwords);
}

// A pass's colour block, in the page block's place: the colour every vertex takes, and the flag.
static void WriteColor(qword_t * block, const u32 (&color)[4])
{
    WriteColorBlock(block, color);
    SyncDCache(block, block + kPageStrideQwords);
}

} // namespace

void WriteColorBlock(qword_t * block, const u32 (&color)[4])
{
    block[0].sw[0] = static_cast<s32>(dma::kVifNop);
    block[0].sw[1] = static_cast<s32>(dma::kVifNop);
    block[0].sw[2] = static_cast<s32>(dma::VifStcycl(1U, 1U));
    block[0].sw[3] = static_cast<s32>(dma::VifUnpack(dma::UnpackFormat::V4_32, vu::kBatchLightmapQwords, vu::kBatchLightmapOffset, true, false));
    block[1].sw[0] = color[0];
    block[1].sw[1] = color[1];
    block[1].sw[2] = color[2];
    block[1].sw[3] = color[3];
    block[2].sw[0] = 0;
    block[2].sw[1] = 0;
    block[2].sw[2] = 0;
    block[2].sw[3] = kConstantColorFlag;
}

namespace
{

#if PS2_D3BFG_DEBUG
// The LOD A/B (ps2_world lod): 0 each material's LOD, 1 every area and model texture at its base
// level, 2 at its smallest (the check that the GS honours TEX1).
static int s_lodMode = 0;
#endif // PS2_D3BFG_DEBUG

// The LOD for a texture of 'image' at the material's UV density: LOD = log2(w) + K, the texels a
// pixel spans at depth w, the material's UV density times the texture's size over the pixels a
// unit spans at depth 1.
static u64 Tex1(const tex::Image & image, float uvDensityLog2, float focalLog2)
{
#if PS2_D3BFG_DEBUG
    if (s_lodMode != 0)
    {
        return (image.tex1 & ~(0xFFFULL << 32)) | 1U | (s_lodMode == 2 ? 96ULL << 32 : 0U);
    }
#endif // PS2_D3BFG_DEBUG

    const float widthLog2 = static_cast<float>((image.tex0 >> 26) & 0xFU);
    const float heightLog2 = static_cast<float>((image.tex0 >> 30) & 0xFU);
    const float k = uvDensityLog2 + 0.5f * (widthLog2 + heightLog2) - focalLog2;
    int fixed = static_cast<int>(k * 16.0f + (k >= 0.0f ? 0.5f : -0.5f));
    fixed = fixed < -2048 ? -2048 : fixed > 2047 ? 2047 : fixed;
    return image.tex1 | (static_cast<u64>(static_cast<u32>(fixed) & 0xFFFU) << 32);
}

// The untextured state per context: written once, never changed after; and the page state of a
// batch without a lightmap pass (the program never kicks it).
alignas(64) static qword_t s_untextured[2][kStateStrideQwords];
static bool s_untexturedWritten[2] = {};

// A sky batch's state per context, written once: depth GEQUAL with writes, and an alpha test every
// pixel fails keeping depth alone (ATST NEVER, AFAIL ZB_ONLY).
alignas(64) static qword_t s_skyDepth[2][kStateStrideQwords];
static bool s_skyDepthWritten[2] = {};
alignas(64) static qword_t s_unlit[kPageStrideQwords];
// The projected light's page block per drawing context (ProjectorState).
alignas(64) static qword_t s_projectorBlocks[2U * kPageStrideQwords];
// TEX0.TFX's field: MODULATE is 0, so the light's image times the vertex alpha (the falloff).
static constexpr u64 kTex0TfxMask = 3ULL << 35;
static bool s_unlitWritten = false;

// The pass in progress, for worlds without textures too.
static gs::DrawContext s_context = gs::DrawContext::Ctx0;
static bool s_textured = true;
static bool s_lightmapped = true;

static const void * Unlit()
{
    if (!s_unlitWritten)
    {
        WritePage(s_unlit, gs::DrawContext::Ctx0, 0, 0U);
        s_unlitWritten = true;
    }

    return s_unlit;
}

static const void * Untextured(gs::DrawContext context)
{
    const int index = context == gs::DrawContext::Ctx1 ? 1 : 0;

    if (!s_untexturedWritten[index])
    {
        WriteState(s_untextured[index], context, false, 0, 0, 0, 0, 0, TestState(0));
        s_untexturedWritten[index] = true;
    }

    return s_untextured[index];
}

// ------------------------------------------------------------------------------------------------
// The sky box
// ------------------------------------------------------------------------------------------------

// A face corner while it is clipped: its clip x, y and w, and the face's S and T.
struct SkyVertex
{
    float x;
    float y;
    float w;
    float s;
    float t;
};

// A face's four corners, each of the five planes adding one (two more than a convex polygon needs,
// against a cut that rounding leaves with four crossings).
static constexpr u32 kSkyMaxVertices = 11;
static constexpr u32 kSkyPlanes = 5;

// The guard band the faces are cut to, vu::kGuardBandScale's reach of the 12.4 window, and the
// least w a corner keeps (a direction's w is its depth, the box's corners about 1 to 1.7 away).
static constexpr float kSkyGuardBand = 0.8f;
static constexpr float kSkyMinW = 1.0f / 1024.0f;

// GL's cube faces in the D3TX's order (+X, -X, +Y, -Y, +Z, -Z), from its cube map selection table:
// texel (s, t) of a face looks along normal + (2s - 1) sAxis + (2t - 1) tAxis.
struct SkyFaceAxes
{
    float normal[3];
    float sAxis[3];
    float tAxis[3];
};

static constexpr SkyFaceAxes kSkyFaces[tex::kPackSkyFaces] = {
    { {  1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f, -1.0f }, { 0.0f, -1.0f,  0.0f } },
    { { -1.0f,  0.0f,  0.0f }, {  0.0f, 0.0f,  1.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f,  1.0f } },
    { {  0.0f, -1.0f,  0.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f,  0.0f, -1.0f } },
    { {  0.0f,  0.0f,  1.0f }, {  1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
    { {  0.0f,  0.0f, -1.0f }, { -1.0f, 0.0f,  0.0f }, { 0.0f, -1.0f,  0.0f } },
};

// How far inside plane 'plane' a corner lies (negative outside): the guard band's four sides, then w.
static float SkyDistance(const SkyVertex & vertex, u32 plane)
{
    switch (plane)
    {
        case 0:
            return kSkyGuardBand * vertex.w - vertex.x;

        case 1:
            return kSkyGuardBand * vertex.w + vertex.x;

        case 2:
            return kSkyGuardBand * vertex.w - vertex.y;

        case 3:
            return kSkyGuardBand * vertex.w + vertex.y;

        default:
            return vertex.w - kSkyMinW;
    }
}

// Face 'face' through 'viewProjection' without its translation (a direction's clip coordinates),
// cut to the guard band and before the eye's plane: the corners of a convex polygon, or fewer than
// three when no part of the face is in view.
static u32 ClipSkyFace(const math::Mat4 & viewProjection, u32 face, SkyVertex (&output)[kSkyMaxVertices])
{
    const SkyFaceAxes & axes = kSkyFaces[face];
    SkyVertex buffers[2][kSkyMaxVertices];
    u32 count = 0;

    for (u32 corner = 0; corner < 4; ++corner)
    {
        // Around the face: (0, 0), (1, 0), (1, 1), (0, 1).
        const float s = corner == 1 || corner == 2 ? 1.0f : 0.0f;
        const float t = corner >= 2 ? 1.0f : 0.0f;
        float direction[3];

        for (u32 axis = 0; axis < 3; ++axis)
        {
            direction[axis] = axes.normal[axis] + (2.0f * s - 1.0f) * axes.sAxis[axis] + (2.0f * t - 1.0f) * axes.tAxis[axis];
        }

        SkyVertex & vertex = buffers[0][count++];
        vertex.x = direction[0] * viewProjection.m[0][0] + direction[1] * viewProjection.m[1][0] + direction[2] * viewProjection.m[2][0];
        vertex.y = direction[0] * viewProjection.m[0][1] + direction[1] * viewProjection.m[1][1] + direction[2] * viewProjection.m[2][1];
        vertex.w = direction[0] * viewProjection.m[0][3] + direction[1] * viewProjection.m[1][3] + direction[2] * viewProjection.m[2][3];
        vertex.s = s;
        vertex.t = t;
    }

    u32 from = 0;

    for (u32 plane = 0; plane < kSkyPlanes && count >= 3; ++plane)
    {
        const SkyVertex * input = buffers[from];
        SkyVertex * clipped = buffers[from ^ 1U];
        u32 kept = 0;

        for (u32 index = 0; index < count; ++index)
        {
            const SkyVertex & current = input[index];
            const SkyVertex & next = input[index + 1U == count ? 0U : index + 1U];
            const float here = SkyDistance(current, plane);
            const float there = SkyDistance(next, plane);

            if (here >= 0.0f && kept < kSkyMaxVertices)
            {
                clipped[kept++] = current;
            }

            // Crossing the plane: the edge's point on it (each value is linear along the edge).
            if ((here >= 0.0f) != (there >= 0.0f) && kept < kSkyMaxVertices)
            {
                const float f = here / (here - there);
                SkyVertex & cut = clipped[kept++];
                cut.x = current.x + f * (next.x - current.x);
                cut.y = current.y + f * (next.y - current.y);
                cut.w = current.w + f * (next.w - current.w);
                cut.s = current.s + f * (next.s - current.s);
                cut.t = current.t + f * (next.t - current.t);
            }
        }

        count = kept;
        from ^= 1U;
    }

    for (u32 index = 0; index < count; ++index)
    {
        output[index] = buffers[from][index];
    }

    return count;
}

} // namespace

struct Textures
{
    // The package's header and tables; the texture files stay in the file 'fd' names.
    void * storage;
    u32 bytes;
    int fd;
    u32 fileBytes;
    tex::Pack pack;
    tex::Image * images;
    Slot * slots;
    // A material with a base pass's texture: its slot in 'states' and 'blocks' (kNoBlockSlot for the
    // rest: untextured, translucent or a sky, which never take a material block; the in-world GUIs'
    // materials, most of the map's, are translucent).
    u16 * blockSlots;
    MaterialState * states;
    qword_t * blocks;
    PassState * passes;
    // Each pass's slot in 'passStates' and 'passBlocks' (and 'colorBlocks' below fixedPassSlots): fixed
    // for a pass of a material area batches draw; the rest (the in-world GUIs' materials) take one of
    // the GUIs' pool's kGuiPassSlots, after the fixed ones, while drawn (kNoBlockSlot without).
    u16 * passSlots;
    u32 fixedPassSlots;
    u16 guiSlotPass[kGuiPassSlots];
    u32 guiSlotFrame[kGuiPassSlots];
    MaterialState * passStates;
    qword_t * passBlocks;
    qword_t * colorBlocks;
    // The GUIs' textures the coming pass planned that no planned area names: read with the drawn
    // areas' (Stream).
    u16 * guiTextures;
    u32 guiTextureCount;
    MaterialState * pageStates;
    qword_t * pageBlocks;
    // The projected light's state block (ProjectorState): one light a pass.
    MaterialState projectorState;
    // Bump index textures (BumpState): each one's slot in 'bumpStates' and 'bumpBlocks' (kNoBlockSlot
    // for every other texture), null without any.
    u16 * bumpSlots;
    MaterialState * bumpStates;
    qword_t * bumpBlocks;
    Range * free;
    u32 freeCount;
    // The coming pass's plan: the textures it draws in first-use order, and a scratch copy of the
    // free ranges for placing them in a simulation first.
    u32 * planOrder;
    Range * planFree;
    u32 planCount;
    u32 planFrame;
    // Each area's textures (its batches' diffuse, pass and page textures, the sky's faces where a
    // material shows it) and its portal neighbours, as [first[area], first[area + 1]) ranges; the
    // areas the coming pass draws, and where the view stands.
    u16 * areaTextures;
    u32 * areaFirst;
    u16 * neighbours;
    u32 * neighbourFirst;
    u32 areaCount;
    u16 * drawnAreas;
    u32 drawnCount;
    int lastViewArea;
    bool streamed;
    bool lastTextured;
    bool lastLightmapped;
    // Textures whose read is pending, and the reads; the textures a pass gathered for its next
    // requests (deduplicated by the stamp), sorted by file offset before they go.
    u32 pendingReads;
    Run runs[kMaxRuns];
    u16 * gathered;
    u32 gatheredCount;
    u32 gatherStamp;
    // The planned batches' textures in draw order, two entries a batch (its diffuse and its page, or
    // kNoUse), and the batch the pass draws now (AdvanceBatch): a mid-pass eviction gives up the
    // texture whose next use is furthest, never the current batch's two (pinned). Once a pass needs
    // a victim, 'nextAt' links each use to its texture's next one and 'nextUse' holds each
    // texture's next use after the current batch, kept as the cursor passes its uses ('linked'): a
    // victim's choice then reads one entry a texture instead of walking the rest of the plan.
    u32 * uses;
    u32 * nextAt;
    u32 useCapacity;
    u32 useCount;
    u32 cursor;
    u32 pinned[2];
    u32 * nextUse;
    bool linked;
    // Set once the pass's planned textures went in (Preload): batches may then evict textures the
    // pass drew or still needs. 'inPass' from BeginTextures to EndTextures: the arena keeps its pages.
    bool drawing;
    bool inPass;
    // The moved state blocks, kMovedBlocks per context, and those this chain's passes took.
    qword_t * movedBlocks;
    u32 movedCount;
    // A serial of the chains the passes build (from 1; it steps when renderer::FrameCount, chainFrame
    // here, changes, which a display mode change sets back to 0): a frame may draw several passes (a
    // mirror's view first, OFFSCREEN_RENDERING.md), and a block one of them REF'd stays as it is until
    // the chain ran.
    u32 chain;
    u32 chainFrame;
    char name[64];
    gs::VramAllocation arena;
    u32 arenaBase;
    u32 arenaBlocks;
    u32 frame;
    u32 generation;
    u32 focalVersion;
    float focal;
    float focalLog2;
#if PS2_D3BFG_DEBUG
    int lodMode;
#endif // PS2_D3BFG_DEBUG
    TextureStats stats;
};

// ------------------------------------------------------------------------------------------------
// Loading
// ------------------------------------------------------------------------------------------------

PS2_COLD_FUNC static u32 NamesHash(const Sections & sections)
{
    u32 hash = kFnv1a32Basis;

    for (u32 index = 0; index < sections.materialCount; ++index)
    {
        const MaterialRecord & material = sections.materials[index];

        // Each name with its NUL, as the D3WD Strings section holds them.
        hash = Fnv1a32(sections.strings + material.nameOffset, material.nameBytes + 1U, hash);
    }

    return hash;
}

// Each area's textures and portal neighbours (Textures::areaTextures, neighbours), in one allocation
// each; 'mark' is scratch of textureCount entries. False without memory.
PS2_COLD_FUNC static bool BuildAreaLists(Textures & textures, const Sections & sections, u32 * mark)
{
    const tex::Pack & pack = textures.pack;
    const u32 areas = sections.areaCount;
    u32 entries = 0;

    // Two walks: the first counts, the second fills.
    for (u32 walk = 0; walk < 2; ++walk)
    {
        for (u32 index = 0; index < pack.textureCount; ++index)
        {
            mark[index] = 0xFFFFFFFFU;
        }

        entries = 0;

        for (u32 area = 0; area < areas; ++area)
        {
            if (walk == 1)
            {
                textures.areaFirst[area] = entries;
            }

            const AreaRecord & record = sections.areas[area];
            const auto Add = [&](u32 texture)
            {
                if (texture < pack.textureCount && mark[texture] != area)
                {
                    mark[texture] = area;

                    if (walk == 1)
                    {
                        textures.areaTextures[entries] = static_cast<u16>(texture);
                    }

                    ++entries;
                }
            };

            for (u32 batch = record.firstBatch; batch < record.firstBatch + record.batchCount; ++batch)
            {
                const BatchRecord & batchRecord = sections.batches[batch];
                const tex::PackMaterial & material = pack.materials[batchRecord.material];
                Add(material.texture);

                for (u32 pass = 0; pass < material.passCount; ++pass)
                {
                    if ((pack.passes[material.firstPass + pass].flags & kModelOnlyPass) == 0)
                    {
                        Add(pack.passes[material.firstPass + pass].texture);
                    }
                }

                if (batchRecord.lightmapPage != kNoLightmap)
                {
                    Add(pack.pages[batchRecord.lightmapPage]);
                }

                for (u32 face = 0; material.texture == tex::kPackSky && face < tex::kPackSkyFaces; ++face)
                {
                    Add(pack.sky->faces[face]);
                }
            }
        }

        if (walk == 0)
        {
            textures.areaTextures = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (entries + 1U), TAG_RENDER));
            textures.areaFirst = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * (areas + 1U), TAG_RENDER));
            textures.neighbours = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (2U * sections.portalCount + 1U), TAG_RENDER));
            textures.neighbourFirst = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * (areas + 1U), TAG_RENDER));
            textures.drawnAreas = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (areas + 1U), TAG_RENDER));

            if (textures.areaTextures == nullptr || textures.areaFirst == nullptr || textures.neighbours == nullptr ||
                textures.neighbourFirst == nullptr || textures.drawnAreas == nullptr) [[unlikely]]
            {
                return false;
            }
        }
    }

    textures.areaFirst[areas] = entries;
    textures.areaCount = areas;

    // Each list in file order: requests queued in it often start where the last one ended, and the
    // loader skips their seek (the cook lays an area's textures out together).
    for (u32 area = 0; area < areas; ++area)
    {
        u16 * const list = textures.areaTextures + textures.areaFirst[area];
        const u32 count = textures.areaFirst[area + 1U] - textures.areaFirst[area];

        for (u32 index = 1; index < count; ++index)
        {
            const u16 texture = list[index];
            u32 at = index;

            while (at > 0 && pack.textures[list[at - 1U]].offset > pack.textures[texture].offset)
            {
                list[at] = list[at - 1U];
                --at;
            }

            list[at] = texture;
        }
    }

    // A portal joins two areas both ways; areas fit u16 (Validate bounds them by the file).
    u32 count = 0;

    for (u32 area = 0; area < areas; ++area)
    {
        textures.neighbourFirst[area] = count;

        for (u32 portal = 0; portal < sections.portalCount; ++portal)
        {
            const PortalRecord & record = sections.portals[portal];

            if (record.areas[0] == area || record.areas[1] == area)
            {
                textures.neighbours[count++] = static_cast<u16>(record.areas[0] == area ? record.areas[1] : record.areas[0]);
            }
        }
    }

    textures.neighbourFirst[areas] = count;
    return true;
}

PS2_COLD_FUNC static void FreeTables(Textures * textures)
{
    system::heap::Free(textures->bumpBlocks);
    system::heap::Free(textures->bumpStates);
    system::heap::Free(textures->bumpSlots);
    system::heap::Free(textures->movedBlocks);
    system::heap::Free(textures->nextUse);
    system::heap::Free(textures->nextAt);
    system::heap::Free(textures->uses);
    system::heap::Free(textures->drawnAreas);
    system::heap::Free(textures->gathered);
    system::heap::Free(textures->neighbourFirst);
    system::heap::Free(textures->neighbours);
    system::heap::Free(textures->areaFirst);
    system::heap::Free(textures->areaTextures);
    system::heap::Free(textures->planFree);
    system::heap::Free(textures->planOrder);
    system::heap::Free(textures->guiTextures);
    system::heap::Free(textures->colorBlocks);
    system::heap::Free(textures->passBlocks);
    system::heap::Free(textures->passStates);
    system::heap::Free(textures->passSlots);
    system::heap::Free(textures->passes);
    system::heap::Free(textures->free);
    system::heap::Free(textures->pageBlocks);
    system::heap::Free(textures->pageStates);
    system::heap::Free(textures->blocks);
    system::heap::Free(textures->blockSlots);
    system::heap::Free(textures->states);
    system::heap::Free(textures->slots);
    system::heap::Free(textures->images);
    system::heap::Free(textures->storage);

    if (textures->fd >= 0)
    {
        system::aio::ForgetDescriptor(textures->fd);
        close(textures->fd);
    }

    system::heap::Free(textures);
}

// The header read before the tables' size is known: a SIF DMA target of whole cache lines.
alignas(64) static u8 s_header[system::aio::RoundUp64(tex::kPackHeaderBytes)];

PS2_COLD_FUNC Textures * OpenTextures(const char * path, const char * name, const Sections & sections)
{
    auto * textures = static_cast<Textures *>(system::heap::TryAlloc(sizeof(Textures), TAG_RENDER, 64));

    if (textures == nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "textures %s refused: no memory for its tables\n", name);
        return nullptr;
    }

    *textures = {};
    textures->fd = open(path, O_RDONLY);
    const char * error = textures->fd < 0 ? "cannot open it" : nullptr;
    const off_t end = error == nullptr ? lseek(textures->fd, 0, SEEK_END) : -1;

    if (error == nullptr && (end < static_cast<off_t>(tex::kPackHeaderBytes) || end > static_cast<off_t>(tex::kPackMaxFileBytes)))
    {
        error = "unusable file size";
    }

    // No request of an earlier package is pending: its FreeTextures cancelled them.
    system::aio::Request request;
    request.fd = textures->fd;
    request.dest = s_header;
    request.destBytes = sizeof(s_header);
    request.bytes = tex::kPackHeaderBytes;

    if (error == nullptr)
    {
        textures->fileBytes = static_cast<u32>(end);
        textures->bytes = system::aio::ReadNow(request) == static_cast<int>(tex::kPackHeaderBytes)
                              ? tex::PackTablesBytes(s_header, textures->fileBytes)
                              : 0U;
        error = textures->bytes == 0 ? "not a D3TX v4 file of this converter" : nullptr;
    }

    if (error == nullptr)
    {
        textures->storage = system::heap::TryAlloc(system::aio::RoundUp64(textures->bytes), TAG_RENDER, 64);
        request.dest = textures->storage;
        request.destBytes = system::aio::RoundUp64(textures->bytes);
        request.bytes = textures->bytes;
        error = textures->storage == nullptr ? "no memory for its tables"
                : system::aio::ReadNow(request) != static_cast<int>(textures->bytes) ? "read failed"
                                                                                      : nullptr;
    }

    tex::Pack pack = {};

    if (error == nullptr)
    {
        error = tex::ValidatePackTables(static_cast<const u8 *>(textures->storage), textures->bytes, textures->fileBytes, pack);
    }

    if (error == nullptr && (pack.materialCount != sections.materialCount || pack.materialsHash != NamesHash(sections)))
    {
        error = "its materials are not the world's";
    }

    if (error == nullptr && pack.pageCount != sections.lightmapPages)
    {
        error = "its lightmap pages are not the world's";
    }

    if (error == nullptr)
    {
        textures->pack = pack;
        const u32 textureCount = pack.textureCount > 0 ? pack.textureCount : 1U;
        textures->images = static_cast<tex::Image *>(system::heap::TryAlloc(sizeof(tex::Image) * textureCount, TAG_RENDER));
        textures->slots = static_cast<Slot *>(system::heap::TryAlloc(sizeof(Slot) * textureCount, TAG_RENDER));
        u32 blockCount = 0;

        for (u32 material = 0; material < pack.materialCount; ++material)
        {
            blockCount += pack.materials[material].texture < tex::kPackSky ? 1U : 0U;
        }

        textures->blockSlots = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (pack.materialCount + 1U), TAG_RENDER));
        textures->states = static_cast<MaterialState *>(system::heap::TryAlloc(sizeof(MaterialState) * (blockCount + 1U), TAG_RENDER));
        textures->blocks = static_cast<qword_t *>(system::heap::TryAlloc(sizeof(qword_t) * kStateStrideQwords * 2U * (blockCount + 1U), TAG_RENDER, 64));

        for (u32 material = 0, slot = 0; textures->blockSlots != nullptr && material < pack.materialCount; ++material)
        {
            textures->blockSlots[material] = pack.materials[material].texture < tex::kPackSky ? static_cast<u16>(slot++) : kNoBlockSlot;
        }
        textures->free = static_cast<Range *>(system::heap::TryAlloc(sizeof(Range) * (textureCount + 1U), TAG_RENDER));
        textures->pageStates = static_cast<MaterialState *>(system::heap::TryAlloc(sizeof(MaterialState) * (pack.pageCount + 1U), TAG_RENDER));
        textures->pageBlocks =
            static_cast<qword_t *>(system::heap::TryAlloc(sizeof(qword_t) * kPageStrideQwords * 2U * (pack.pageCount + 1U), TAG_RENDER, 64));
        // The passes of the materials area batches draw keep blocks of their own; the GUIs' share a pool.
        textures->passes = static_cast<PassState *>(system::heap::TryAlloc(sizeof(PassState) * (pack.passCount + 1U), TAG_RENDER));
        textures->passSlots = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (pack.passCount + 1U), TAG_RENDER));
        u8 * const drawn = static_cast<u8 *>(system::heap::TryAlloc(pack.materialCount + 1U, TAG_RENDER));
        textures->fixedPassSlots = 0;

        if (textures->passSlots != nullptr && drawn != nullptr)
        {
            std::fill_n(drawn, pack.materialCount, static_cast<u8>(0));

            for (u32 batch = 0; batch < sections.batchCount; ++batch)
            {
                drawn[sections.batches[batch].material] = 1;
            }

            for (u32 material = 0; material < pack.materialCount; ++material)
            {
                const tex::PackMaterial & record = pack.materials[material];

                for (u32 pass = record.firstPass; pass < static_cast<u32>(record.firstPass) + record.passCount; ++pass)
                {
                    const bool area = drawn[material] != 0 && (pack.passes[pass].flags & kModelOnlyPass) == 0;
                    textures->passSlots[pass] = area ? static_cast<u16>(textures->fixedPassSlots++) : kNoBlockSlot;
                }
            }
        }

        system::heap::Free(drawn);
        const u32 passSlotCount = textures->fixedPassSlots + kGuiPassSlots;
        textures->passStates = static_cast<MaterialState *>(system::heap::TryAlloc(sizeof(MaterialState) * passSlotCount, TAG_RENDER));
        textures->passBlocks =
            static_cast<qword_t *>(system::heap::TryAlloc(sizeof(qword_t) * kStateStrideQwords * 2U * passSlotCount, TAG_RENDER, 64));
        // A colour block per pass slot and context, the pool's too (a model's translucent passes).
        textures->colorBlocks =
            static_cast<qword_t *>(system::heap::TryAlloc(sizeof(qword_t) * kPageStrideQwords * 2U * passSlotCount, TAG_RENDER, 64));
        textures->guiTextures = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * kMaxGuiTextures, TAG_RENDER));
        textures->planOrder = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * textureCount, TAG_RENDER));
        textures->gathered = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * textureCount, TAG_RENDER));
        textures->planFree = static_cast<Range *>(system::heap::TryAlloc(sizeof(Range) * (textureCount + 1U), TAG_RENDER));
        // Two a batch, and two a material pass of each.
        u32 passUses = 0;

        for (u32 batch = 0; batch < sections.batchCount; ++batch)
        {
            passUses += pack.materials[sections.batches[batch].material].passCount;
        }

        textures->useCapacity = 2U * (sections.batchCount + passUses + kMaxGuiPlans);
        textures->uses = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * (textures->useCapacity + 2U), TAG_RENDER));
        textures->nextAt = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * (textures->useCapacity + 2U), TAG_RENDER));
        textures->nextUse = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * textureCount, TAG_RENDER));
        textures->movedBlocks =
            static_cast<qword_t *>(system::heap::TryAlloc(sizeof(qword_t) * kStateStrideQwords * 2U * kMovedBlocks, TAG_RENDER, 64));

        // A state block per context for each bump index texture (BumpState).
        u32 bumpTextures = 0;

        for (u32 index = 0; index < textureCount; ++index)
        {
            bumpTextures += pack.textures[index].flags == tex::kPackFlagBumpIndex ? 1U : 0U;
        }

        bool bumpMemory = true;

        if (bumpTextures != 0)
        {
            textures->bumpSlots = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * textureCount, TAG_RENDER));
            textures->bumpStates = static_cast<MaterialState *>(system::heap::TryAlloc(sizeof(MaterialState) * bumpTextures, TAG_RENDER));
            textures->bumpBlocks =
                static_cast<qword_t *>(system::heap::TryAlloc(sizeof(qword_t) * kStateStrideQwords * 2U * bumpTextures, TAG_RENDER, 64));
            bumpMemory = textures->bumpSlots != nullptr && textures->bumpStates != nullptr && textures->bumpBlocks != nullptr;

            for (u32 index = 0, slot = 0; bumpMemory && index < textureCount; ++index)
            {
                const bool bump = pack.textures[index].flags == tex::kPackFlagBumpIndex;
                textures->bumpSlots[index] = bump ? static_cast<u16>(slot) : kNoBlockSlot;

                if (bump)
                {
                    textures->bumpStates[slot++] = {};
                }
            }
        }

        error = !bumpMemory || textures->images == nullptr || textures->slots == nullptr || textures->blockSlots == nullptr || textures->states == nullptr ||
                        textures->blocks == nullptr ||
                        textures->free == nullptr || textures->pageStates == nullptr || textures->pageBlocks == nullptr ||
                        textures->passes == nullptr || textures->passSlots == nullptr || textures->passStates == nullptr ||
                        textures->passBlocks == nullptr || textures->colorBlocks == nullptr || textures->guiTextures == nullptr || textures->planOrder == nullptr || textures->planFree == nullptr ||
                        textures->uses == nullptr || textures->nextAt == nullptr || textures->nextUse == nullptr ||
                        textures->movedBlocks == nullptr || textures->gathered == nullptr
                    ? "no memory for its residency"
                    : nullptr;
    }

    // The plan order doubles as the lists' scratch.
    if (error == nullptr && !BuildAreaLists(*textures, sections, textures->planOrder))
    {
        error = "no memory for its area lists";
    }

    if (error != nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "textures %s refused: %s\n", name, error);
        FreeTables(textures);
        return nullptr;
    }

    idStr::Copynz(textures->name, name, static_cast<int>(sizeof(textures->name)));
    textures->lastViewArea = -1;

    // Every pass starts with its cooked colour; BeginTextures evaluates the ones time drives.
    for (u32 index = 0; index < pack.passCount; ++index)
    {
        const tex::PackPass & record = pack.passes[index];
        PassState & state = textures->passes[index];
        state = {};
        state.enabled = record.condition == tex::kPackNoNode;

        for (u32 channel = 0; channel < 4; ++channel)
        {
            state.color[channel] = record.color[channel];
        }
    }

    for (u32 slot = 0; slot < textures->fixedPassSlots + kGuiPassSlots; ++slot)
    {
        textures->passStates[slot] = {};
    }

    for (u32 slot = 0; slot < kGuiPassSlots; ++slot)
    {
        textures->guiSlotPass[slot] = kNoBlockSlot;
        textures->guiSlotFrame[slot] = 0;
    }

    for (u32 index = 0; index < pack.textureCount; ++index)
    {
        textures->slots[index] = {};
        textures->slots[index].run = kNoRun;
        textures->images[index] = {};
    }

    for (u32 index = 0; index < pack.passCount; ++index)
    {
        textures->slots[pack.passes[index].texture].passOnly = true;
    }

    // A pass's phase: an opaque material's passes add over its base pass; a translucent one's stages
    // by their blend.
    for (u32 index = 0; index < pack.materialCount; ++index)
    {
        const tex::PackMaterial & material = pack.materials[index];

        for (u32 pass = material.firstPass; pass < static_cast<u32>(material.firstPass) + material.passCount; ++pass)
        {
            const tex::PackPass & record = pack.passes[pass];
            textures->passes[pass].phase = material.texture != tex::kPackHidden                ? PassPhase::Glow
                                           : (record.flags & tex::kPackPassVertexColor) != 0   ? PassPhase::Lit
                                           : record.blend == tex::kPackBlendMultiply
                                               ? static_cast<PassPhase>(static_cast<u32>(PassPhase::Multiply) + ((record.flags & tex::kPackPassChannelMask) >> tex::kPackPassChannelShift))
                                           : record.blend == tex::kPackBlendDarken
                                               ? static_cast<PassPhase>(static_cast<u32>(PassPhase::Darken) + ((record.flags & tex::kPackPassChannelMask) >> tex::kPackPassChannelShift))
                                           : record.blend == tex::kPackBlendAlpha              ? PassPhase::Alpha
                                                                                               : PassPhase::Add;
        }
    }

    for (u32 index = 0; index < pack.materialCount; ++index)
    {
        if (pack.materials[index].texture < pack.textureCount)
        {
            textures->slots[pack.materials[index].texture].passOnly = false;
        }
    }

    for (u32 face = 0; pack.sky != nullptr && face < tex::kPackSkyFaces; ++face)
    {
        textures->slots[pack.sky->faces[face]].sky = true;
    }

    for (u32 index = 0; index < pack.materialCount; ++index)
    {
        if (textures->blockSlots[index] != kNoBlockSlot)
        {
            textures->states[textures->blockSlots[index]] = {};
        }
    }

    for (u32 index = 0; index < pack.pageCount; ++index)
    {
        textures->pageStates[index] = {};
    }

    Log(LogLevel::Info, "[D3BFG] world textures %s: textures=%u materials=%u pages=%u passes=%u areas=%u bytes=%u tables=%u streamed\n", name,
        static_cast<u32>(pack.textureCount), static_cast<u32>(pack.materialCount), static_cast<u32>(pack.pageCount), static_cast<u32>(pack.passCount),
        textures->areaCount, textures->fileBytes, textures->bytes);
    return textures;
}

static void FreeCopy(Textures & textures, u32 index)
{
    Slot & slot = textures.slots[index];
    PS2_AssertMsg(slot.copy != nullptr && slot.run == kNoRun && dma::ChainDone(slot.uploadChain), "a texture copy freed while in use");

    system::heap::Free(slot.copy);
    textures.stats.copyBytes -= system::aio::RoundUp64(textures.pack.textures[index].bytes);
    textures.stats.copies -= slot.loaded ? 1U : 0U;
    textures.images[index].stream = nullptr;
    slot.copy = nullptr;
    slot.loaded = false;
}

PS2_COLD_FUNC void FreeTextures(Textures * textures)
{
    if (textures == nullptr)
    {
        return;
    }

    if (gs::IsVramLive(textures->arena))
    {
        gs::ReleaseVram(textures->arena);
    }

    tex::SetVramYield(nullptr, nullptr);

    for (Run & run : textures->runs)
    {
        if (run.count == 0)
        {
            continue;
        }

        system::aio::Cancel(run.ticket);

        for (u32 member = run.landed; member < run.count; ++member)
        {
            textures->slots[run.textures[member]].run = kNoRun;
        }

        run = {};
    }

    for (u32 index = 0; index < textures->pack.textureCount; ++index)
    {
        if (textures->slots[index].copy != nullptr)
        {
            FreeCopy(*textures, index);
        }
    }

    FreeTables(textures);
}

// ------------------------------------------------------------------------------------------------
// The arena
// ------------------------------------------------------------------------------------------------

static bool YieldVram(u32 bytes, void * context);

// The largest whole-page arena the texture range has free, shared with the UI's textures (YieldVram,
// GrowArena); every image leaves VRAM with the old one.
static void AllocateArena(Textures & textures)
{
    for (u32 slot = 0; slot < textures.pack.textureCount; ++slot)
    {
        textures.slots[slot].resident = false;
    }

    textures.arenaBlocks = 0;
    textures.freeCount = 0;
    textures.stats.residentBytes = 0;
    textures.stats.resident = 0;
    textures.stats.pagesResident = 0;
    // Every page the UI's textures leave: when one of them needs room, the arena gives back its end
    // (YieldVram), and it grows back over pages they free (GrowArena).
    const gs::VramStats & vram = gs::GetVramStats();
    u32 bytes = (vram.capacityBytes - vram.usedBytes) / gs::kVramPageBytes * gs::kVramPageBytes;

    while (bytes > 0 && !gs::AllocateVram(bytes, textures.arena))
    {
        bytes -= gs::kVramPageBytes;
    }

    if (bytes == 0)
    {
        textures.arena = {};
        textures.stats.arenaBytes = 0;
        return;
    }

    textures.arenaBase = textures.arena.byteAddress / kGsBlockBytes;
    textures.arenaBlocks = bytes / kGsBlockBytes;
    textures.free[0] = { 0, textures.arenaBlocks };
    textures.freeCount = 1;
    textures.stats.arenaBytes = bytes;
    tex::SetVramYield(&YieldVram, &textures);
}

// Best fit over 'ranges' (the smallest that holds 'count' blocks, the lowest of equals), so a nearly
// full arena keeps its large holes for the large textures; from the top (the last range that fits,
// its end) for the material passes' and the sky's textures, so they stay out of the diffuse
// textures' way.
static bool TakeRange(Range * ranges, u32 & rangeCount, u32 count, u32 & start, bool fromTop)
{
    u32 best = rangeCount;

    for (u32 step = 0; step < rangeCount; ++step)
    {
        const u32 index = fromTop ? rangeCount - 1U - step : step;

        if (ranges[index].count < count)
        {
            continue;
        }

        if (fromTop)
        {
            best = index;
            break;
        }

        if (best == rangeCount || ranges[index].count < ranges[best].count)
        {
            best = index;
        }
    }

    if (best == rangeCount)
    {
        return false;
    }

    Range & range = ranges[best];

    if (fromTop)
    {
        start = range.start + range.count - count;
    }
    else
    {
        start = range.start;
        range.start += count;
    }

    range.count -= count;

    if (range.count == 0)
    {
        for (u32 move = best + 1U; move < rangeCount; ++move)
        {
            ranges[move - 1U] = ranges[move];
        }

        --rangeCount;
    }

    return true;
}

// Returns blocks to the sorted 'ranges', merging with their neighbours.
static void GiveRange(Range * ranges, u32 & rangeCount, u32 start, u32 count)
{
    u32 at = 0;

    while (at < rangeCount && ranges[at].start < start)
    {
        ++at;
    }

    for (u32 move = rangeCount; move > at; --move)
    {
        ranges[move] = ranges[move - 1U];
    }

    ranges[at] = { start, count };
    ++rangeCount;

    if (at + 1U < rangeCount && ranges[at].start + ranges[at].count == ranges[at + 1U].start)
    {
        ranges[at].count += ranges[at + 1U].count;

        for (u32 move = at + 2U; move < rangeCount; ++move)
        {
            ranges[move - 1U] = ranges[move];
        }

        --rangeCount;
    }

    if (at > 0 && ranges[at - 1U].start + ranges[at - 1U].count == ranges[at].start)
    {
        ranges[at - 1U].count += ranges[at].count;

        for (u32 move = at + 1U; move < rangeCount; ++move)
        {
            ranges[move - 1U] = ranges[move];
        }

        --rangeCount;
    }
}

static void Evict(Textures & textures, u32 index)
{
    Slot & slot = textures.slots[index];
    const tex::Image & image = textures.images[index];

    GiveRange(textures.free, textures.freeCount, slot.base - textures.arenaBase, image.blocks);
    slot.resident = false;
    textures.stats.residentBytes -= image.blocks * kGsBlockBytes;
    --textures.stats.resident;
    textures.stats.pagesResident -= image.usage == tex::ImageUsage::Lightmap ? 1U : 0U;
    ++textures.stats.evictions;
}

// Grows the arena's end over the free pages right after it (pages the UI's textures released).
static void GrowArena(Textures & textures)
{
    const u32 extra = gs::IsVramLive(textures.arena) ? gs::VramFreeAfter(textures.arena) : 0U;

    if (extra == 0 || !gs::ResizeVram(textures.arena, textures.arena.bytes + extra))
    {
        return;
    }

    const u32 oldBlocks = textures.arenaBlocks;
    textures.arenaBlocks = textures.arena.bytes / kGsBlockBytes;
    GiveRange(textures.free, textures.freeCount, oldBlocks, textures.arenaBlocks - oldBlocks);
    textures.stats.arenaBytes = textures.arena.bytes;
    ++textures.stats.regrows;
}

// tex::VramYield: gives back the arena's last pages, at least 'bytes', for a UI texture, evicting the
// world textures there; the UI fenced every queued draw first, so no chain still reads them. Never
// while a pass is being built (its plan and state blocks count on the arena).
static bool YieldVram(u32 bytes, void * context)
{
    Textures & textures = *static_cast<Textures *>(context);

    if (textures.inPass || !gs::IsVramLive(textures.arena)) [[unlikely]]
    {
        return false;
    }

    PS2_AssertMsg(!dma::InFlight(), "world texture VRAM yielded while a chain may read it");
    const u32 pages = (bytes + gs::kVramPageBytes - 1U) / gs::kVramPageBytes;
    const u32 arenaPages = textures.arena.bytes / gs::kVramPageBytes;
    const u32 keepPages = arenaPages > pages ? arenaPages - pages : 0U;
    const u32 keepBlocks = keepPages * (gs::kVramPageBytes / kGsBlockBytes);

    for (u32 index = 0; index < textures.pack.textureCount; ++index)
    {
        const Slot & slot = textures.slots[index];

        if (slot.resident && slot.base - textures.arenaBase + textures.images[index].blocks > keepBlocks)
        {
            Evict(textures, index);
        }
    }

    // The free ranges stop at the new end.
    u32 kept = 0;

    for (u32 range = 0; range < textures.freeCount; ++range)
    {
        Range current = textures.free[range];

        if (current.start >= keepBlocks)
        {
            continue;
        }

        current.count = current.start + current.count > keepBlocks ? keepBlocks - current.start : current.count;
        textures.free[kept++] = current;
    }

    textures.freeCount = kept;
    textures.stats.yieldedBytes += (arenaPages - keepPages) * gs::kVramPageBytes;
    ++textures.stats.vramYields;

    if (keepPages == 0)
    {
        gs::ReleaseVram(textures.arena);
        textures.arena = {};
        textures.arenaBlocks = 0;
        textures.stats.arenaBytes = 0;
        return true;
    }

    const bool resized = gs::ResizeVram(textures.arena, keepPages * gs::kVramPageBytes);
    PS2_AssertMsg(resized, "a VRAM allocation did not shrink");
    (void)resized;
    textures.arenaBlocks = keepBlocks;
    textures.stats.arenaBytes = textures.arena.bytes;
    return true;
}

// How readily a resident texture gives way: sky faces first, then textures only material passes
// draw, then the rest; the least recently drawn first within each.
static u32 EvictionRank(const Slot & slot)
{
    return slot.sky ? 0U : slot.passOnly ? 1U : 2U;
}

// Links the plan's uses for FurthestUse, the first time a pass needs a victim: each use to its
// texture's next one, a texture's last use past the plan's end to its first one (useCount + first:
// what this pass needs no more ranks by its first use, as if the next frame's pass repeats this
// one), then each texture's next use after the batches already drawn. AdvanceBatch keeps it from
// there. Frames that evict nothing mid-pass never walk the plan.
static void LinkUses(Textures & textures)
{
    const u32 * __restrict uses = textures.uses;
    u32 * __restrict nextAt = textures.nextAt;
    u32 * __restrict nextUse = textures.nextUse;
    const u32 count = textures.useCount;

    for (u32 index = 0; index < textures.pack.textureCount; ++index)
    {
        nextUse[index] = kNoUse;
    }

    for (u32 at = count; at-- > 0;)
    {
        const u32 texture = uses[at];

        if (texture != kNoUse)
        {
            nextAt[at] = nextUse[texture];
            nextUse[texture] = at;
        }
    }

    // 'nextUse' holds each texture's first use now: its last use links back to it.
    for (u32 at = 0; at < count; ++at)
    {
        const u32 texture = uses[at];

        if (texture != kNoUse && nextAt[at] == kNoUse)
        {
            nextAt[at] = count + nextUse[texture];
        }
    }

    // The batches drawn so far, the current one included (the cursor starts at ~0U, before them).
    const u32 drawn = 2U * (textures.cursor + 1U);

    for (u32 at = 0; at < drawn && at < count; ++at)
    {
        const u32 texture = uses[at];

        if (texture != kNoUse)
        {
            nextUse[texture] = nextAt[at];
        }
    }

    textures.linked = true;
}

// The resident texture to give up mid-pass when nothing else may go: the one whose next use in the
// pass's plan is furthest (none at all comes first, then by EvictionRank and least recently drawn),
// never one of the current batch's. The GS runs the chain in order, so an upload into its blocks
// lands after every batch drawn with it; a later batch that needs it again reloads it elsewhere
// with a moved state block. Belady's choice, since the pass's order is known; textureCount for none.
// Each texture's next use is linked once a pass (LinkUses) and kept by AdvanceBatch.
static u32 FurthestUse(Textures & textures)
{
    if (!textures.linked)
    {
        LinkUses(textures);
    }

    u32 victim = textures.pack.textureCount;

    for (u32 candidate = 0; candidate < textures.pack.textureCount; ++candidate)
    {
        const Slot & other = textures.slots[candidate];

        if (!other.resident || candidate == textures.pinned[0] || candidate == textures.pinned[1])
        {
            continue;
        }

        if (victim == textures.pack.textureCount)
        {
            victim = candidate;
            continue;
        }

        const Slot & best = textures.slots[victim];
        const u32 next = textures.nextUse[candidate];
        const u32 bestNext = textures.nextUse[victim];

        if (next > bestNext || (next == bestNext && (EvictionRank(other) < EvictionRank(best) ||
                                                     (EvictionRank(other) == EvictionRank(best) && other.lastFrame < best.lastFrame))))
        {
            victim = candidate;
        }
    }

    return victim;
}

// Places the image, evicting first the least recently drawn ones this pass neither drew nor planned
// (PlanBatch): their last readers are earlier chains, which finish before this frame's upload runs.
// Sky faces are evicted even after this pass drew them: the sky box draws first, its TEX0 inside the
// chain's own DIRECT data, and the GS draws it before any later upload overwrites its blocks.
// Textures only material passes draw go before diffuse ones. Once the pass's planned textures went
// in, any texture then gives up the one the pass needs furthest ahead (FurthestUse). 'fromTop'
// places it at the arena's top end (material passes and the sky, out of the diffuse textures' way).
static bool MakeResident(Textures & textures, dma::DisplayList & list, u32 index, bool fromTop = false)
{
    const bool midPass = textures.drawing;
    Slot & slot = textures.slots[index];
    const tex::Image & image = textures.images[index];
    u32 start = 0;

    // The upload REFs the EE copy: a texture whose read has not landed draws without it this pass.
    if (!slot.loaded)
    {
        ++textures.stats.streamMisses;
        return false;
    }

    while (!TakeRange(textures.free, textures.freeCount, image.blocks, start, fromTop))
    {
        u32 victim = textures.pack.textureCount;

        for (u32 candidate = 0; candidate < textures.pack.textureCount; ++candidate)
        {
            const Slot & other = textures.slots[candidate];

            if (!other.resident || other.plannedFrame == textures.frame || (other.lastFrame == textures.frame && !other.sky))
            {
                continue;
            }

            const Slot * best = victim == textures.pack.textureCount ? nullptr : &textures.slots[victim];

            if (best == nullptr || EvictionRank(other) < EvictionRank(*best) ||
                (EvictionRank(other) == EvictionRank(*best) && other.lastFrame < best->lastFrame))
            {
                victim = candidate;
            }
        }

        if (victim == textures.pack.textureCount && midPass)
        {
            victim = FurthestUse(textures);
            textures.stats.passEvictions += victim != textures.pack.textureCount ? 1U : 0U;
        }

        if (victim == textures.pack.textureCount)
        {
            return false;
        }

        Evict(textures, victim);
    }

    slot.base = textures.arenaBase + start;
    slot.resident = true;
    slot.generation = ++textures.generation;
    list.UploadImage(image.stream, image.streamQwords, slot.base);
    slot.uploadChain = dma::OpenChain();
    textures.stats.residentBytes += image.blocks * kGsBlockBytes;
    ++textures.stats.resident;
    textures.stats.pagesResident += image.usage == tex::ImageUsage::Lightmap ? 1U : 0U;
    ++textures.stats.uploads;
    textures.stats.uploadBytes += image.blocks * kGsBlockBytes;
    return true;
}

// ------------------------------------------------------------------------------------------------
// Residency planning
// ------------------------------------------------------------------------------------------------

static void PlanTexture(Textures & textures, u32 index)
{
    Slot & slot = textures.slots[index];

    if (slot.plannedFrame != textures.planFrame)
    {
        slot.plannedFrame = textures.planFrame;
        textures.planOrder[textures.planCount++] = index;
    }
}

// Where a plan's simulation starts: the free ranges as they stand, with every texture the plan does
// not name gone too, or the whole arena empty.
enum class PlanStart
{
    AsItStands,
    WithoutUnplanned,
    Empty
};

// Whether the planned textures (those whose copies landed) can be placed, in draw order, into the
// arena from 'from', the ones already resident staying unless it is empty: a simulation on a copy.
static bool PlanFits(Textures & textures, PlanStart from)
{
    u32 rangeCount = from == PlanStart::Empty ? 1U : textures.freeCount;
    textures.planFree[0] = { 0, textures.arenaBlocks };

    for (u32 range = 0; range < rangeCount && from != PlanStart::Empty; ++range)
    {
        textures.planFree[range] = textures.free[range];
    }

    for (u32 index = 0; index < textures.pack.textureCount && from == PlanStart::WithoutUnplanned; ++index)
    {
        const Slot & slot = textures.slots[index];

        if (slot.resident && slot.plannedFrame != textures.frame)
        {
            GiveRange(textures.planFree, rangeCount, slot.base - textures.arenaBase, textures.images[index].blocks);
        }
    }

    for (u32 order = 0; order < textures.planCount; ++order)
    {
        const u32 index = textures.planOrder[order];
        const Slot & slot = textures.slots[index];
        u32 start = 0;

        if ((!slot.resident || from == PlanStart::Empty) && slot.loaded &&
            !TakeRange(textures.planFree, rangeCount, textures.images[index].blocks, start, false))
        {
            return false;
        }
    }

    return true;
}

// Makes the planned textures resident before the pass draws, in its draw order. When a view brings
// in textures not resident yet and they do not fit the free ranges as they stand, every texture the
// pass does not need leaves first; if they still cannot be placed around the ones staying (the arena
// near full and fragmented), every texture leaves and the planned set goes in from an empty arena,
// which packs it without holes. Simulations on a copy of the free ranges decide, so the placement
// that follows is the one they found. They are all placed here, even when they fit as things stand:
// the sky box draws before every batch and would otherwise take the room they were counted on.
// Nothing of this pass references any texture yet, and the chain in flight finishes before this
// one's uploads run.
static void Preload(Textures & textures, dma::DisplayList & list)
{
    bool missing = false;

    for (u32 order = 0; order < textures.planCount && !missing; ++order)
    {
        const Slot & slot = textures.slots[textures.planOrder[order]];
        missing = !slot.resident && slot.loaded;
    }

    if (!missing)
    {
        return;
    }

    if (!PlanFits(textures, PlanStart::AsItStands))
    {
        // A set larger than the arena even empty (an overflow) is not repacked each frame, which
        // would upload the whole arena again: what the pass does not need leaves, the resident
        // planned textures stay, and the rest come in as their batches draw (FurthestUse).
        const bool fits = PlanFits(textures, PlanStart::WithoutUnplanned);
        const bool overflow = !fits && !PlanFits(textures, PlanStart::Empty);

        for (u32 index = 0; index < textures.pack.textureCount; ++index)
        {
            if (textures.slots[index].resident && (textures.slots[index].plannedFrame != textures.frame || (!fits && !overflow)))
            {
                Evict(textures, index);
            }
        }

        textures.stats.repacks += fits || overflow ? 0U : 1U;
        textures.stats.overflows += overflow ? 1U : 0U;
    }

    // A texture that still finds no room falls back when its batch draws.
    for (u32 order = 0; order < textures.planCount; ++order)
    {
        const u32 index = textures.planOrder[order];

        if (!textures.slots[index].resident && textures.slots[index].loaded)
        {
            (void)MakeResident(textures, list, index);
        }
    }
}

// ------------------------------------------------------------------------------------------------
// Streaming
// ------------------------------------------------------------------------------------------------

static u32 CopyBytes(const Textures & textures, u32 index)
{
    return system::aio::RoundUp64(textures.pack.textures[index].bytes);
}

// A read that ended with 'result' (bytes delivered, or a loader code): the file is validated and
// kept, or refused for good.
static void Land(Textures & textures, u32 index, int result)
{
    Slot & slot = textures.slots[index];
    const u32 bytes = textures.pack.textures[index].bytes;
    PS2_AssertMsg(slot.copy != nullptr && textures.pendingReads > 0, "a texture read landed with no copy");
    --textures.pendingReads;

    const char * error = result != static_cast<int>(bytes) ? "its read failed" : tex::ValidatePackTexture(textures.pack, index, slot.copy, textures.images[index]);

    if (error != nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "texture %u of %s refused: %s\n", index, textures.name, error);
        FreeCopy(textures, index);
        slot.broken = true;
        ++textures.stats.streamFailures;
        return;
    }

    // The GIF reads the stream from memory: no line of the copy may stay in the data cache.
    SyncDCache(slot.copy, slot.copy + CopyBytes(textures, index));
    slot.loaded = true;
    ++textures.stats.copies;
    ++textures.stats.streamLoads;
    textures.stats.streamBytes += bytes;
}

// Lands a finished run's textures still waiting: each its own file's bytes when the request read the
// whole range ('result' its span), the loader's code otherwise.
static void LandRun(Textures & textures, Run & run, int result, u32 span)
{
    for (u32 member = run.landed; member < run.count; ++member)
    {
        const u32 index = run.textures[member];
        textures.slots[index].run = kNoRun;
        Land(textures, index, result == static_cast<int>(span) ? static_cast<int>(textures.pack.textures[index].bytes)
                                                                 : result < 0 ? result : system::aio::kErrRead);
    }

    run = {};
}

// Lands the textures of a running run whose chunks have all arrived: a large run's first files need
// not wait for its last.
static void LandArrived(Textures & textures, Run & run)
{
    const u32 arrived = run.pieces[0].offset + system::aio::Progress(run.ticket);

    while (run.landed < run.count && run.pieces[run.landed].offset + run.pieces[run.landed].bytes <= arrived)
    {
        const u32 index = run.textures[run.landed];
        textures.slots[index].run = kNoRun;
        ++run.landed;
        Land(textures, index, static_cast<int>(textures.pack.textures[index].bytes));
    }
}

// The bytes of the file a run's request reads, from its first texture's start to its last's end.
static u32 RunSpan(const Run & run)
{
    const system::aio::Piece & last = run.pieces[run.count - 1U];
    return last.offset + last.bytes - run.pieces[0].offset;
}

// Lands every read the loader finished.
static void Harvest(Textures & textures)
{
    for (Run & run : textures.runs)
    {
        if (run.count == 0)
        {
            continue;
        }

        const system::aio::State state = system::aio::Poll(run.ticket);

        if (state == system::aio::State::Done || state == system::aio::State::Failed)
        {
            const int result = system::aio::Result(run.ticket);
            system::aio::Release(run.ticket);
            LandRun(textures, run, result, RunSpan(run));
        }
        else if (state == system::aio::State::Running && run.count > 1U)
        {
            LandArrived(textures, run);
        }
    }
}

// Frees copies until 'bytes' more fit the budget, or as many as can go when 'all': the least recently
// wanted first, never one this pass wants, one still being read, or one a chain not yet done uploads.
static void MakeRoom(Textures & textures, u32 bytes, bool all)
{
    while (all || textures.stats.copyBytes + bytes > kCopyBudgetBytes)
    {
        u32 victim = textures.pack.textureCount;

        for (u32 index = 0; index < textures.pack.textureCount; ++index)
        {
            const Slot & slot = textures.slots[index];

            if (!slot.loaded || slot.wantedFrame == textures.frame || !dma::ChainDone(slot.uploadChain))
            {
                continue;
            }

            if (victim == textures.pack.textureCount || slot.wantedFrame < textures.slots[victim].wantedFrame)
            {
                victim = index;
            }
        }

        if (victim == textures.pack.textureCount)
        {
            return;
        }

        FreeCopy(textures, victim);
    }
}

// A new copy for texture 'index', within the budget if the copies leaving allow and leaving the heap's
// reserve (kStreamHeapReserveBytes); null when none fits.
static u8 * AllocateCopy(Textures & textures, u32 index)
{
    const u32 bytes = CopyBytes(textures, index);
    MakeRoom(textures, bytes, false);

    if (!StreamCopyFits(bytes))
    {
        MakeRoom(textures, bytes, true);

        if (!StreamCopyFits(bytes))
        {
            return nullptr;
        }
    }

    void * copy = TryAllocStreamCopy(bytes, false);

    if (copy == nullptr)
    {
        MakeRoom(textures, bytes, true);
        copy = TryAllocStreamCopy(bytes, false);
    }

    return static_cast<u8 *>(copy);
}

// Queues the gathered textures' reads, in file order: each run of neighbouring files (gaps up to
// kRunGapBytes, at most kRunSpanBytes and kRunTextures) as one request, while runs, the pending
// limit and copies allow. Without the loader thread a run reads at once, each file on its own.
static void SubmitGathered(Textures & textures, system::aio::Priority priority)
{
    u16 * const gathered = textures.gathered;
    const tex::PackTexture * const files = textures.pack.textures;
    std::sort(gathered, gathered + textures.gatheredCount, [files](u16 a, u16 b)
              {
                  return files[a].offset < files[b].offset;
              });

    u32 next = 0;

    while (next < textures.gatheredCount && textures.pendingReads < kMaxPendingReads)
    {
        Run * run = nullptr;

        for (Run & candidate : textures.runs)
        {
            if (candidate.count == 0)
            {
                run = &candidate;
                break;
            }
        }

        if (run == nullptr)
        {
            return;
        }

        // The run: the next files while they stay close and within its limits, each with its copy.
        const u32 start = files[gathered[next]].offset;
        u32 end = start;

        while (next < textures.gatheredCount && run->count < kRunTextures && textures.pendingReads + run->count < kMaxPendingReads)
        {
            const u32 index = gathered[next];
            const tex::PackTexture & file = files[index];

            if (run->count != 0 && (file.offset - end > kRunGapBytes || file.offset + file.bytes - start > kRunSpanBytes))
            {
                break;
            }

            u8 * const copy = AllocateCopy(textures, index);

            if (copy == nullptr)
            {
                break;
            }

            textures.slots[index].copy = copy;
            run->textures[run->count] = static_cast<u16>(index);
            run->pieces[run->count] = { file.offset, file.bytes, copy };
            ++run->count;
            end = file.offset + file.bytes;
            ++next;
        }

        if (run->count == 0)
        {
            return; // no copy fits now
        }

        // One file reads straight into its copy; more gather through the loader's chunk buffer.
        system::aio::Request request;
        request.priority = priority;
        request.fd = textures.fd;
        request.offset = start;
        request.bytes = end - start;

        if (run->count == 1U)
        {
            request.dest = run->pieces[0].dest;
            request.destBytes = CopyBytes(textures, run->textures[0]);
        }
        else
        {
            request.pieces = run->pieces;
            request.pieceCount = run->count;
        }

        const system::aio::Ticket ticket = system::aio::Submit(request);

        if (!ticket.IsValid() && system::aio::Enabled())
        {
            // No loader slot free: the copies go back, and these textures queue on a later pass.
            for (u32 member = 0; member < run->count; ++member)
            {
                system::heap::Free(textures.slots[run->textures[member]].copy);
                textures.slots[run->textures[member]].copy = nullptr;
            }

            *run = {};
            return;
        }

        run->ticket = ticket;
        const u8 runIndex = static_cast<u8>(run - textures.runs);

        for (u32 member = 0; member < run->count; ++member)
        {
            textures.slots[run->textures[member]].run = runIndex;
            textures.stats.copyBytes += CopyBytes(textures, run->textures[member]);
        }

        textures.pendingReads += run->count;
        textures.stats.copyPeakBytes = textures.stats.copyBytes > textures.stats.copyPeakBytes ? textures.stats.copyBytes : textures.stats.copyPeakBytes;
        ++textures.stats.streamReads;

        if (!ticket.IsValid())
        {
            LandRun(textures, *run, system::aio::ReadNow(request), request.bytes);
        }
    }
}

// Whether this pass reads texture 'index': pages for the lightmap pass, a projected light's image for
// either (the projector phase draws lightmapped alone too), the rest for textured passes.
static bool Streams(const Textures & textures, u32 index, bool textured, bool lightmapped)
{
    const u32 flags = textures.pack.textures[index].flags;
    return flags == tex::kPackFlagProjector ? textured || lightmapped : (flags & tex::kPackFlagLightmap) != 0 ? lightmapped : textured;
}

// Marks the 'count' textures at 'list' wanted this pass at 'want' (or more).
static void WantList(Textures & textures, const u16 * list, u32 count, Want want, bool textured, bool lightmapped)
{
    for (u32 entry = 0; entry < count; ++entry)
    {
        const u32 index = list[entry];
        Slot & slot = textures.slots[index];

        if (!Streams(textures, index, textured, lightmapped))
        {
            continue;
        }

        if (slot.wantedFrame != textures.frame)
        {
            slot.wantedFrame = textures.frame;
            slot.want = Want::None;
        }

        slot.want = want > slot.want ? want : slot.want;
    }
}

// Marks area 'area''s textures wanted this pass at 'want' (or more).
static void WantArea(Textures & textures, u32 area, Want want, bool textured, bool lightmapped)
{
    WantList(textures, textures.areaTextures + textures.areaFirst[area], textures.areaFirst[area + 1U] - textures.areaFirst[area], want, textured,
             lightmapped);
}

// Starts a gathering: the textures Gather lists next go to the loader together (SubmitGathered).
static void BeginGather(Textures & textures)
{
    textures.gatheredCount = 0;
    ++textures.gatherStamp;
}

// Lists the wanted textures of the 'count' at 'list' that have no copy and no read pending, once each a
// gathering.
static void GatherList(Textures & textures, const u16 * list, u32 count)
{
    for (u32 entry = 0; entry < count; ++entry)
    {
        const u32 index = list[entry];
        Slot & slot = textures.slots[index];

        if (slot.wantedFrame != textures.frame || slot.want == Want::None || slot.loaded || slot.broken || slot.copy != nullptr ||
            slot.gathered == textures.gatherStamp)
        {
            continue;
        }

        slot.gathered = textures.gatherStamp;
        textures.gathered[textures.gatheredCount++] = static_cast<u16>(index);
    }
}

static void Gather(Textures & textures, u32 area)
{
    GatherList(textures, textures.areaTextures + textures.areaFirst[area], textures.areaFirst[area + 1U] - textures.areaFirst[area]);
}

// Whether a wanted texture of 'area' still has no landed copy (or refusal).
static bool Missing(const Textures & textures, u32 area)
{
    for (u32 entry = textures.areaFirst[area]; entry < textures.areaFirst[area + 1U]; ++entry)
    {
        const Slot & slot = textures.slots[textures.areaTextures[entry]];

        if (slot.wantedFrame == textures.frame && slot.want != Want::None && !slot.loaded && !slot.broken)
        {
            return true;
        }
    }

    return false;
}

static bool Adjacent(const Textures & textures, int from, int to)
{
    if (from < 0)
    {
        return false;
    }

    for (u32 entry = textures.neighbourFirst[from]; entry < textures.neighbourFirst[from + 1]; ++entry)
    {
        if (textures.neighbours[entry] == static_cast<u32>(to))
        {
            return true;
        }
    }

    return false;
}

// The pass's streaming: see BeginTextures.
static void Stream(Textures & textures, bool textured, bool lightmapped, int viewArea)
{
    Harvest(textures);

    const bool planned = textures.planFrame == textures.frame;
    bool jump = !textures.streamed || (textured && !textures.lastTextured) || (lightmapped && !textures.lastLightmapped) ||
                (viewArea >= 0 && viewArea != textures.lastViewArea && !Adjacent(textures, textures.lastViewArea, viewArea));

#if PS2_D3BFG_DEBUG
    jump = jump || s_streamWait.GetBool();
#endif // PS2_D3BFG_DEBUG

    const int view = viewArea >= 0 && static_cast<u32>(viewArea) < textures.areaCount ? viewArea : -1;

    textures.streamed = true;
    textures.lastTextured = textured;
    textures.lastLightmapped = lightmapped;
    textures.lastViewArea = view;

    if (!planned || (!textured && !lightmapped))
    {
        return;
    }

    for (u32 area = 0; area < textures.drawnCount; ++area)
    {
        WantArea(textures, textures.drawnAreas[area], Want::Drawn, textured, lightmapped);
    }

    WantList(textures, textures.guiTextures, textures.guiTextureCount, Want::Drawn, textured, lightmapped);

    for (u32 entry = view >= 0 ? textures.neighbourFirst[view] : 0U; view >= 0 && entry < textures.neighbourFirst[view + 1]; ++entry)
    {
        WantArea(textures, textures.neighbours[entry], Want::Neighbour, textured, lightmapped);
    }

    if (view >= 0)
    {
        WantArea(textures, static_cast<u32>(view), Want::Neighbour, textured, lightmapped);
    }

    // The drawn areas' reads first, at high priority; then the neighbours'. After a jump the pass
    // waits for every drawn area's texture (or its refusal), queueing more as reads land.
    const u32 start = gs::ReadCycles();
    bool waited = false;

    for (;;)
    {
        BeginGather(textures);

        for (u32 area = 0; area < textures.drawnCount; ++area)
        {
            Gather(textures, textures.drawnAreas[area]);
        }

        GatherList(textures, textures.guiTextures, textures.guiTextureCount);
        SubmitGathered(textures, system::aio::Priority::High);
        bool missing = false;

        for (u32 area = 0; area < textures.drawnCount && !missing; ++area)
        {
            missing = Missing(textures, textures.drawnAreas[area]);
        }

        if (!jump || !missing || textures.pendingReads == 0)
        {
            break;
        }

        waited = true;

        for (const Run & run : textures.runs)
        {
            if (run.count != 0)
            {
                system::aio::Wait(run.ticket);
            }
        }

        Harvest(textures);
    }

    if (waited)
    {
        ++textures.stats.streamWaits;
        textures.stats.streamWaitMs += (gs::ReadCycles() - start) / kCyclesPerMs;
    }

    // The view's area and its neighbours read ahead, gathered together.
    BeginGather(textures);

    for (u32 entry = view >= 0 ? textures.neighbourFirst[view] : 0U; view >= 0 && entry < textures.neighbourFirst[view + 1]; ++entry)
    {
        Gather(textures, textures.neighbours[entry]);
    }

    if (view >= 0)
    {
        Gather(textures, static_cast<u32>(view));
    }

    SubmitGathered(textures, system::aio::Priority::Low);
}

// ------------------------------------------------------------------------------------------------
// Passes
// ------------------------------------------------------------------------------------------------

// The passes time drives, evaluated at 'time': their colour and whether they draw this frame.
static void EvaluatePasses(Textures & textures, float time)
{
    float registers[tex::kPackMaxNodesPerPass];

    for (u32 index = 0; index < textures.pack.passCount; ++index)
    {
        const tex::PackPass & record = textures.pack.passes[index];

        if (record.nodeCount == 0)
        {
            continue;
        }

        tex::EvaluatePassNodes(textures.pack, record, time, registers);
        PassState & state = textures.passes[index];
        state.enabled = record.condition == tex::kPackNoNode || registers[record.condition - record.firstNode] != 0.0f;

        for (u32 channel = 0; channel < 4; ++channel)
        {
            if (record.colorNodes[channel] != tex::kPackNoNode)
            {
                // 0x80 = 1.0, clamped to the colour byte.
                const float value = registers[record.colorNodes[channel] - record.firstNode] * 128.0f + 0.5f;
                state.color[channel] = value <= 0.0f ? 0U : value >= 255.0f ? 255U : static_cast<u32>(value);
            }
        }
    }
}

void BeginPlan(Textures * textures)
{
    if (textures != nullptr)
    {
        textures->planFrame = textures->frame + 1U;
        textures->planCount = 0;
        textures->drawnCount = 0;
        textures->useCount = 0;
        textures->guiTextureCount = 0;
    }
}

gs::PassBlend PhaseBlend(PassPhase phase)
{
    return phase == PassPhase::Multiply        ? gs::PassBlend::Multiply
           : phase == PassPhase::MultiplyRed   ? gs::PassBlend::MultiplyRed
           : phase == PassPhase::MultiplyGreen ? gs::PassBlend::MultiplyGreen
           : phase == PassPhase::MultiplyBlue  ? gs::PassBlend::MultiplyBlue
           : phase == PassPhase::Darken      ? gs::PassBlend::Darken
           : phase == PassPhase::DarkenRed   ? gs::PassBlend::DarkenRed
           : phase == PassPhase::DarkenGreen ? gs::PassBlend::DarkenGreen
           : phase == PassPhase::DarkenBlue  ? gs::PassBlend::DarkenBlue
           : phase == PassPhase::Alpha       ? gs::PassBlend::Alpha
                                             : gs::PassBlend::Add;
}

void PlanMaterialPasses(Textures * textures, u32 material, PassPhase phase)
{
    if (textures == nullptr)
    {
        return;
    }

    const tex::PackMaterial & record = textures->pack.materials[material];

    for (u32 pass = 0; pass < record.passCount && textures->useCount + 2U <= textures->useCapacity; ++pass)
    {
        if (textures->passes[record.firstPass + pass].phase == phase && (textures->pack.passes[record.firstPass + pass].flags & kModelOnlyPass) == 0)
        {
            textures->uses[textures->useCount++] = textures->pack.passes[record.firstPass + pass].texture;
            textures->uses[textures->useCount++] = kNoUse;
        }
    }
}

u32 BatchOrderKey(const Textures * textures, u32 material, u32 page)
{
    const u32 texture = textures != nullptr ? textures->pack.materials[material].texture : tex::kPackNoTexture;
    return ((texture < tex::kPackMaxTextures ? texture : 0xFFFFU) << 16) | (page & 0xFFFFU);
}

void PlanAreaTextures(Textures * textures, u32 area)
{
    if (textures == nullptr)
    {
        return;
    }

    PS2_AssertMsg(area < textures->areaCount && textures->drawnCount < textures->areaCount, "planned area outside the texture package");
    textures->drawnAreas[textures->drawnCount++] = static_cast<u16>(area);
}

void PlanBatch(Textures * textures, u32 material, u32 page, bool textured, bool lightmapped)
{
    if (textures == nullptr)
    {
        return;
    }

    PS2_AssertMsg(material < textures->pack.materialCount && (page == kNoLightmap || page < textures->pack.pageCount),
                  "planned batch outside the texture package");
    const u32 texture = textures->pack.materials[material].texture;
    const bool diffuse = textured && texture < textures->pack.textureCount;
    const bool lit = lightmapped && page != kNoLightmap;

    if (diffuse)
    {
        PlanTexture(*textures, texture);
    }

    if (lit)
    {
        PlanTexture(*textures, textures->pack.pages[page]);
    }

    // The batch's two uses, in draw order (a batch planned twice in a pass overruns nothing: the
    // capacity is two a batch of the level, and a plan past it just stops looking ahead).
    if (textures->useCount + 2U <= textures->useCapacity)
    {
        textures->uses[textures->useCount++] = diffuse ? texture : kNoUse;
        textures->uses[textures->useCount++] = lit ? textures->pack.pages[page] : kNoUse;
    }
}

void BeginTextures(Textures * textures, dma::DisplayList & list, gs::DrawContext context, float focal, bool textured, bool lightmapped, float time,
                   int viewArea)
{
    s_context = context;
    s_textured = textured;
    s_lightmapped = lightmapped;

    if (textures == nullptr)
    {
        return;
    }

    ++textures->frame;
    textures->drawing = false;

    if (textures->chain == 0 || textures->chainFrame != renderer::FrameCount())
    {
        ++textures->chain;
        textures->chainFrame = renderer::FrameCount();
        textures->movedCount = 0;
    }

    textures->cursor = 0xFFFFFFFFU; // the first AdvanceBatch makes it 0
    textures->pinned[0] = kNoUse;
    textures->pinned[1] = kNoUse;
    textures->useCount = textures->planFrame == textures->frame ? textures->useCount : 0U;
    textures->linked = false;
    Stream(*textures, textured, lightmapped, viewArea);
    EvaluatePasses(*textures, time);

    textures->inPass = true;

    // UI textures idle for a while give their pages back, and the arena grows over what follows it.
    const u32 frame = renderer::FrameCount();
    tex::ReleaseIdle(frame > kUiIdleFrames ? frame - kUiIdleFrames : 0U);

    if (!gs::IsVramLive(textures->arena))
    {
        AllocateArena(*textures);
    }
    else
    {
        GrowArena(*textures);
    }

    if (focal != textures->focal)
    {
        textures->focal = focal;
        textures->focalLog2 = ApproxLog2(focal > 1.0f ? focal : 1.0f);
        ++textures->focalVersion;
    }

#if PS2_D3BFG_DEBUG
    // The blocks carry TEX1: a changed LOD mode rewrites them as a changed focal length does.
    if (s_lodMode != textures->lodMode)
    {
        textures->lodMode = s_lodMode;
        ++textures->focalVersion;
    }
#endif // PS2_D3BFG_DEBUG

    if (textures->planFrame == textures->frame && textures->arenaBlocks != 0)
    {
        Preload(*textures, list);
    }

    textures->drawing = true;
}

// The block to REF for one context's state, written by 'write' when stale: 'block' itself while the
// pass has not REF'd it yet, else (the texture moved within the pass) a moved block, shared by the
// pass's later batches of this state; null when the pool is spent.
template<typename Write>
static const qword_t * CurrentBlock(Textures & textures, MaterialState & state, int context, qword_t * block, u32 generation, u32 focal,
                                    Write write)
{
    if (state.generation[context] == generation && state.focal[context] == focal)
    {
        state.referencedFrame[context] = textures.chain;
        return block;
    }

    if (state.referencedFrame[context] != textures.chain)
    {
        write(block);
        state.generation[context] = generation;
        state.focal[context] = focal;
        state.referencedFrame[context] = textures.chain;
        return block;
    }

    if (state.movedFrame[context] == textures.chain && state.movedGeneration[context] == generation)
    {
        return state.moved[context];
    }

    if (textures.movedCount == kMovedBlocks)
    {
        ++textures.stats.movedFallbacks;
        return nullptr;
    }

    qword_t * const moved = textures.movedBlocks + (static_cast<u32>(context) * kMovedBlocks + textures.movedCount++) * kStateStrideQwords;
    write(moved);
    state.moved[context] = moved;
    state.movedFrame[context] = textures.chain;
    state.movedGeneration[context] = generation;
    ++textures.stats.movedStates;
    return moved;
}

void AdvanceBatch(Textures * textures)
{
    if (textures == nullptr)
    {
        return;
    }

    // Past the plan (a batch drawn that was not planned) nothing is pinned and every use lies behind.
    textures->cursor = textures->cursor + 1U;
    const u32 at = 2U * textures->cursor;
    textures->pinned[0] = at < textures->useCount ? textures->uses[at] : kNoUse;
    textures->pinned[1] = at + 1U < textures->useCount ? textures->uses[at + 1U] : kNoUse;

    // Once the pass linked its plan, the batch's uses fall behind: each of its textures is next used
    // where its link points.
    for (u32 entry = at; textures->linked && entry < at + 2U && entry < textures->useCount; ++entry)
    {
        const u32 texture = textures->uses[entry];

        if (texture != kNoUse)
        {
            textures->nextUse[texture] = textures->nextAt[entry];
        }
    }
}

const void * BatchState(Textures * textures, dma::DisplayList & list, u32 material)
{
    if (textures == nullptr || !s_textured)
    {
        return Untextured(s_context);
    }

    PS2_AssertMsg(material < textures->pack.materialCount, "batch material outside the texture package");
    const tex::PackMaterial & record = textures->pack.materials[material];

    if (record.texture == tex::kPackHidden || record.texture == tex::kPackSky)
    {
        return nullptr;
    }

    if (record.texture == tex::kPackNoTexture)
    {
        return Untextured(s_context);
    }

    Slot & slot = textures->slots[record.texture];

    if (!slot.resident && (textures->arenaBlocks == 0 || !MakeResident(*textures, list, record.texture)))
    {
        ++textures->stats.untexturedFallbacks;
        return Untextured(s_context);
    }

    slot.lastFrame = textures->frame;
    const int index = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    const u32 blockSlot = textures->blockSlots[material];
    PS2_AssertMsg(blockSlot != kNoBlockSlot, "a material drawn with a base pass has no state block");
    qword_t * const block = textures->blocks + (blockSlot * 2U + static_cast<u32>(index)) * kStateStrideQwords;
    const tex::Image & image = textures->images[record.texture];
    const bool alphaTest = (textures->pack.textures[record.texture].flags & tex::kPackFlagAlphaTest) != 0;

    // Only this context's block is rewritten: the chain in flight drew the other one.
    const qword_t * const current =
        CurrentBlock(*textures, textures->states[blockSlot], index, block, slot.generation, textures->focalVersion, [&](qword_t * target)
                     {
                         WriteState(target, s_context, true, tex::RelocateTex0(image.tex0, slot.base),
                                    Tex1(image, record.uvDensityLog2, textures->focalLog2), tex::RelocateMiptbp(image.miptbp1, slot.base),
                                    tex::RelocateMiptbp(image.miptbp2, slot.base), image.clamp, TestState(alphaTest ? record.alphaRef : 0U));
                     });

    if (current == nullptr)
    {
        ++textures->stats.untexturedFallbacks;
        return Untextured(s_context);
    }

    return current;
}

u32 ProjectorTexture(const Textures * textures, u32 material)
{
    if (textures == nullptr || material >= textures->pack.materialCount)
    {
        return kNoUse;
    }

    const u32 texture = textures->pack.materials[material].texture;
    return texture < textures->pack.textureCount && textures->pack.textures[texture].flags == tex::kPackFlagProjector ? texture : kNoUse;
}

void PlanProjectorBatch(Textures * textures, u32 material, u32 projector, bool textured)
{
    const u32 light = ProjectorTexture(textures, projector);

    if (light == kNoUse)
    {
        return;
    }

    PS2_AssertMsg(material < textures->pack.materialCount, "planned projector batch outside the texture package");
    const u32 texture = textures->pack.materials[material].texture;
    const bool diffuse = textured && texture < textures->pack.textureCount;

    if (diffuse)
    {
        PlanTexture(*textures, texture);
    }

    // The light's image is in no area's list: it is read with the drawn areas' (Stream).
    if (textures->slots[light].plannedFrame != textures->planFrame && textures->guiTextureCount < kMaxGuiTextures)
    {
        textures->guiTextures[textures->guiTextureCount++] = static_cast<u16>(light);
    }

    PlanTexture(*textures, light);

    if (textures->useCount + 2U <= textures->useCapacity)
    {
        textures->uses[textures->useCount++] = diffuse ? texture : kNoUse;
        textures->uses[textures->useCount++] = light;
    }
}

const void * ProjectorState(Textures * textures, dma::DisplayList & list, u32 projector)
{
    const u32 texture = ProjectorTexture(textures, projector);

    if (texture == kNoUse || (!s_textured && !s_lightmapped))
    {
        return nullptr;
    }

    Slot & slot = textures->slots[texture];

    // Until its read lands the light is simply not drawn: a light switched on is no jump the pass
    // waits for, and it is no texture the pass missed (MakeResident would count each batch's call).
    if (!slot.resident && (!slot.loaded || textures->arenaBlocks == 0 || !MakeResident(*textures, list, texture)))
    {
        return nullptr;
    }

    slot.lastFrame = textures->frame;
    const int index = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    qword_t * const block = s_projectorBlocks + static_cast<u32>(index) * kPageStrideQwords;
    const u64 tex0 = tex::RelocateTex0(textures->images[texture].tex0, slot.base) & ~kTex0TfxMask;

    return CurrentBlock(*textures, textures->projectorState, index, block, slot.generation, 0U,
                        [&](qword_t * target)
                        {
                            WritePage(target, s_context, tex0, 2U);
                        });
}

u32 BumpTextures(const Textures * textures, u32 meshHash, u32 surface, u32 & layers)
{
    if (textures == nullptr)
    {
        return kNoUse;
    }

    // Ascending by mesh, then surface: a binary search.
    const tex::Pack & pack = textures->pack;
    u32 low = 0;
    u32 high = pack.bumpCount;

    while (low < high)
    {
        const u32 middle = (low + high) / 2U;
        const tex::PackBump & bump = pack.bumps[middle];

        if (bump.meshHash < meshHash || (bump.meshHash == meshHash && bump.surface < surface))
        {
            low = middle + 1U;
        }
        else
        {
            high = middle;
        }
    }

    if (low == pack.bumpCount || pack.bumps[low].meshHash != meshHash || pack.bumps[low].surface != surface)
    {
        return kNoUse;
    }

    layers = pack.bumps[low].layers;
    return pack.bumps[low].firstTexture;
}

void PlanBumpBatch(Textures * textures, u32 texture)
{
    if (textures == nullptr || texture >= textures->pack.textureCount)
    {
        return;
    }

    // An index texture is in no area's list: it is read with the drawn areas' (Stream).
    if (textures->slots[texture].plannedFrame != textures->planFrame && textures->guiTextureCount < kMaxGuiTextures)
    {
        textures->guiTextures[textures->guiTextureCount++] = static_cast<u16>(texture);
    }

    PlanTexture(*textures, texture);

    if (textures->useCount + 2U <= textures->useCapacity)
    {
        textures->uses[textures->useCount++] = texture;
        textures->uses[textures->useCount++] = kNoUse;
    }
}

const void * BumpState(Textures * textures, dma::DisplayList & list, u32 texture, u32 material)
{
    if (textures == nullptr || !s_textured || textures->bumpSlots == nullptr || texture >= textures->pack.textureCount ||
        textures->bumpSlots[texture] == kNoBlockSlot)
    {
        return nullptr;
    }

    PS2_AssertMsg(material < textures->pack.materialCount, "bumped batch's material outside the texture package");
    Slot & slot = textures->slots[texture];

    // Until its read lands the batch keeps its flat light: a missing bump is no texture the pass missed.
    if (!slot.resident && (!slot.loaded || textures->arenaBlocks == 0 || !MakeResident(*textures, list, texture)))
    {
        return nullptr;
    }

    slot.lastFrame = textures->frame;
    const int context = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    const u32 bumpSlot = textures->bumpSlots[texture];
    qword_t * const block = textures->bumpBlocks + (bumpSlot * 2U + static_cast<u32>(context)) * kStateStrideQwords;
    const tex::Image & image = textures->images[texture];
    const float density = textures->pack.materials[material].uvDensityLog2;

    // The cooked TEX0 is TCC RGBA, MODULATE, CLD 1 on its own CLUT: the relit CLUT goes over that.
    return CurrentBlock(*textures, textures->bumpStates[bumpSlot], context, block, slot.generation, textures->focalVersion, [&](qword_t * target)
                        {
                            WriteState(target, s_context, true, tex::RelocateTex0(image.tex0, slot.base), Tex1(image, density, textures->focalLog2),
                                       tex::RelocateMiptbp(image.miptbp1, slot.base), tex::RelocateMiptbp(image.miptbp2, slot.base), image.clamp,
                                       TestState(0), true);
                        });
}

bool BumpClut(const Textures * textures, u32 texture, u32 & block)
{
    if (textures == nullptr || texture >= textures->pack.textureCount || !textures->slots[texture].resident)
    {
        return false;
    }

    // TEX0's CBP, bits 37-50, after the slot's relocation.
    block = static_cast<u32>((tex::RelocateTex0(textures->images[texture].tex0, textures->slots[texture].base) >> 37) & 0x3FFFU);
    return true;
}

const void * PageState(Textures * textures, dma::DisplayList & list, u32 page)
{
    if (textures == nullptr || !s_lightmapped || page == kNoLightmap)
    {
        return Unlit();
    }

    PS2_AssertMsg(page < textures->pack.pageCount, "batch page outside the texture package");
    const u32 texture = textures->pack.pages[page];
    Slot & slot = textures->slots[texture];

    if (!slot.resident && (textures->arenaBlocks == 0 || !MakeResident(*textures, list, texture)))
    {
        ++textures->stats.unlitFallbacks;
        return Unlit();
    }

    slot.lastFrame = textures->frame;
    const int index = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    qword_t * const block = textures->pageBlocks + (page * 2U + static_cast<u32>(index)) * kPageStrideQwords;
    const u64 tex0 = tex::RelocateTex0(textures->images[texture].tex0, slot.base) | kTex0Decal;

    // As with materials, only this context's block is rewritten. A page block fits a moved one.
    const qword_t * const current = CurrentBlock(*textures, textures->pageStates[page], index, block, slot.generation, 0U,
                                                 [&](qword_t * target)
                                                 {
                                                     WritePage(target, s_context, tex0, 1U);
                                                 });

    if (current == nullptr)
    {
        ++textures->stats.unlitFallbacks;
        return Unlit();
    }

    return current;
}

PassPhase PassPhaseOf(const Textures * textures, u32 material, u32 pass)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    return textures->passes[textures->pack.materials[material].firstPass + pass].phase;
}

bool AreaPass(const Textures * textures, u32 material, u32 pass)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    return (textures->pack.passes[textures->pack.materials[material].firstPass + pass].flags & kModelOnlyPass) == 0;
}

u32 PassCount(const Textures * textures, u32 material)
{
    if (textures == nullptr || !s_textured)
    {
        return 0;
    }

    PS2_AssertMsg(material < textures->pack.materialCount, "batch material outside the texture package");
    return textures->pack.materials[material].passCount;
}

// A pass's colour block in 'context', rewritten only when its colour changed since it was written.
static const void * PassColorBlock(PassState & dynamic, qword_t * colorBlock, int context)
{
    bool same = dynamic.written[context];

    for (u32 channel = 0; channel < 4; ++channel)
    {
        same = same && dynamic.writtenColor[context][channel] == dynamic.color[channel];
    }

    if (!same)
    {
        WriteColor(colorBlock, dynamic.color);
        dynamic.written[context] = true;

        for (u32 channel = 0; channel < 4; ++channel)
        {
            dynamic.writtenColor[context][channel] = dynamic.color[channel];
        }
    }

    return colorBlock;
}

bool PassBlocks(Textures * textures, dma::DisplayList & list, u32 material, u32 pass, const void *& state, const void *& color)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    const tex::PackMaterial & owner = textures->pack.materials[material];
    const u32 index = owner.firstPass + pass;
    const tex::PackPass & record = textures->pack.passes[index];
    PassState & dynamic = textures->passes[index];

    if (!dynamic.enabled)
    {
        return false;
    }

    Slot & slot = textures->slots[record.texture];

    if (!slot.resident && (textures->arenaBlocks == 0 || !MakeResident(*textures, list, record.texture, true)))
    {
        ++textures->stats.passFallbacks;
        return false;
    }

    slot.lastFrame = textures->frame;
    const int context = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    const u32 blockSlot = textures->passSlots[index];
    PS2_AssertMsg(blockSlot < textures->fixedPassSlots, "an area batch's material pass has no state block");
    qword_t * const block = textures->passBlocks + (blockSlot * 2U + static_cast<u32>(context)) * kStateStrideQwords;
    qword_t * const colorBlock = textures->colorBlocks + (blockSlot * 2U + static_cast<u32>(context)) * kPageStrideQwords;
    const tex::Image & image = textures->images[record.texture];

    // As with materials, only this context's blocks are rewritten: the chain in flight reads the other's.
    // The base pass's UVs, density and depth; additive, its tags blending through ALPHA.
    const qword_t * const current =
        CurrentBlock(*textures, textures->passStates[blockSlot], context, block, slot.generation, textures->focalVersion, [&](qword_t * target)
                     {
                         WriteState(target, s_context, true, tex::RelocateTex0(image.tex0, slot.base),
                                    Tex1(image, owner.uvDensityLog2, textures->focalLog2), tex::RelocateMiptbp(image.miptbp1, slot.base),
                                    tex::RelocateMiptbp(image.miptbp2, slot.base), image.clamp, TestState(0), true);
                     });

    if (current == nullptr)
    {
        ++textures->stats.passFallbacks;
        return false;
    }

    ++textures->stats.passes;
    state = current;

    // A translucent material's lit diffuse draws with the batch's vertex colours, the cook's light.
    if ((record.flags & tex::kPackPassVertexColor) != 0)
    {
        color = Unlit();
        return true;
    }

    color = PassColorBlock(dynamic, colorBlock, context);
    return true;
}

bool HasBasePass(const Textures * textures, u32 material)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount, "GUI material outside the texture package");
    const u32 texture = textures->pack.materials[material].texture;
    return texture != tex::kPackHidden && texture != tex::kPackSky;
}

bool AlphaTested(const Textures * textures, u32 material)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount, "material outside the texture package");
    const u32 texture = textures->pack.materials[material].texture;
    return texture < textures->pack.textureCount && (textures->pack.textures[texture].flags & tex::kPackFlagAlphaTest) != 0;
}

bool BaseTextured(const Textures * textures, u32 material)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount, "material outside the texture package");
    const u32 texture = textures->pack.materials[material].texture;
    return texture != tex::kPackHidden && texture != tex::kPackSky && texture != tex::kPackNoTexture;
}

bool PassColorAt(const Textures * textures, u32 material, u32 pass, float time, u32 (&color)[4], const float * parms)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    const tex::PackPass & record = textures->pack.passes[textures->pack.materials[material].firstPass + pass];

    for (u32 channel = 0; channel < 4; ++channel)
    {
        color[channel] = record.color[channel];
    }

    if (record.nodeCount == 0)
    {
        return record.condition == tex::kPackNoNode;
    }

    // As EvaluatePasses will at the pass's BeginTextures.
    float registers[tex::kPackMaxNodesPerPass];
    tex::EvaluatePassNodes(textures->pack, record, time, registers, parms);

    for (u32 channel = 0; channel < 4; ++channel)
    {
        if (record.colorNodes[channel] != tex::kPackNoNode)
        {
            const float value = registers[record.colorNodes[channel] - record.firstNode] * 128.0f + 0.5f;
            color[channel] = value <= 0.0f ? 0U : value >= 255.0f ? 255U : static_cast<u32>(value);
        }
    }

    return record.condition == tex::kPackNoNode || registers[record.condition - record.firstNode] != 0.0f;
}

bool PassMatrixAt(const Textures * textures, u32 material, u32 pass, float time, float (&matrix)[6])
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    const tex::PackPass & record = textures->pack.passes[textures->pack.materials[material].firstPass + pass];

    if ((record.flags & tex::kPackPassMatrix) == 0)
    {
        return false;
    }

    float registers[tex::kPackMaxNodesPerPass];
    tex::EvaluatePassNodes(textures->pack, record, time, registers);

    for (u32 entry = 0; entry < 6; ++entry)
    {
        matrix[entry] = registers[record.matrixNodes[entry] - record.firstNode];
    }

    return true;
}

bool PassFadeAlpha(const Textures * textures, u32 material, u32 pass)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    return (textures->pack.passes[textures->pack.materials[material].firstPass + pass].flags & tex::kPackPassFadeAlpha) != 0;
}

u32 PassChannel(const Textures * textures, u32 material, u32 pass)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    return (textures->pack.passes[textures->pack.materials[material].firstPass + pass].flags & tex::kPackPassChannelMask) >> tex::kPackPassChannelShift;
}

u8 PassDeform(const Textures * textures, u32 material, u32 pass)
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    return textures->pack.passes[textures->pack.materials[material].firstPass + pass].flags & (tex::kPackPassSprite | tex::kPackPassTube);
}

bool DeformPassAt(const Textures * textures, u32 material, u32 pass, float time, const float * parms, bool & transformed, float (&matrix)[6])
{
    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "material pass outside the texture package");
    const tex::PackPass & record = textures->pack.passes[textures->pack.materials[material].firstPass + pass];
    float registers[tex::kPackMaxNodesPerPass];
    tex::EvaluatePassNodes(textures->pack, record, time, registers, parms);
    transformed = (record.flags & tex::kPackPassMatrix) != 0;

    for (u32 entry = 0; transformed && entry < 6; ++entry)
    {
        matrix[entry] = registers[record.matrixNodes[entry] - record.firstNode];
    }

    return record.condition == tex::kPackNoNode || registers[record.condition - record.firstNode] != 0.0f;
}

void PlanModelBatch(Textures * textures, u32 material, bool textured)
{
    if (textures == nullptr)
    {
        return;
    }

    PS2_AssertMsg(material < textures->pack.materialCount, "planned model batch outside the texture package");
    const u32 texture = textures->pack.materials[material].texture;

    // A texture no planned area names is read with the drawn areas' (Stream), once a pass.
    if (textured && texture < textures->pack.textureCount && textures->slots[texture].plannedFrame != textures->planFrame &&
        textures->guiTextureCount < kMaxGuiTextures)
    {
        textures->guiTextures[textures->guiTextureCount++] = static_cast<u16>(texture);
    }

    PlanBatch(textures, material, kNoLightmap, textured, false);
}

void PlanGuiPass(Textures * textures, u32 material, u32 pass)
{
    if (textures == nullptr)
    {
        return;
    }

    if (pass == kGuiBasePass)
    {
        PlanBatch(textures, material, kNoLightmap, true, false);
        return;
    }

    PS2_AssertMsg(material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "planned GUI pass outside the texture package");
    const u32 texture = textures->pack.passes[textures->pack.materials[material].firstPass + pass].texture;

    // A texture no planned area names is read with the drawn areas' (Stream), once a pass.
    if (textures->slots[texture].plannedFrame != textures->planFrame && textures->guiTextureCount < kMaxGuiTextures)
    {
        textures->guiTextures[textures->guiTextureCount++] = static_cast<u16>(texture);
    }

    PlanTexture(*textures, texture);

    if (textures->useCount + 2U <= textures->useCapacity)
    {
        textures->uses[textures->useCount++] = texture;
        textures->uses[textures->useCount++] = kNoUse;
    }
}

// A block slot of the GUIs' pool for pass 'index', which has none: a free one, else the one drawn
// longest ago, unless this pass drew it (its blocks may be REF'd in the chain being built). Its old
// pass loses it; the new one writes this context's block on first use, and the other context's only
// in a frame of that context, once the chain that read it has ended.
static u32 TakeGuiSlot(Textures & textures, u32 index)
{
    u32 best = kGuiPassSlots;

    for (u32 slot = 0; slot < kGuiPassSlots; ++slot)
    {
        if (textures.guiSlotPass[slot] == kNoBlockSlot)
        {
            best = slot;
            break;
        }

        if (textures.guiSlotFrame[slot] != textures.chain && (best == kGuiPassSlots || textures.guiSlotFrame[slot] < textures.guiSlotFrame[best]))
        {
            best = slot;
        }
    }

    if (best == kGuiPassSlots)
    {
        return kNoBlockSlot;
    }

    if (textures.guiSlotPass[best] != kNoBlockSlot)
    {
        textures.passSlots[textures.guiSlotPass[best]] = kNoBlockSlot;
    }

    const u32 blockSlot = textures.fixedPassSlots + best;
    textures.guiSlotPass[best] = static_cast<u16>(index);
    textures.passSlots[index] = static_cast<u16>(blockSlot);
    textures.passStates[blockSlot] = {};
    return blockSlot;
}

const void * GuiState(Textures * textures, dma::DisplayList & list, u32 material, u32 pass, const void ** color)
{
    if (pass == kGuiBasePass)
    {
        return BatchState(textures, list, material);
    }

    PS2_AssertMsg(textures != nullptr && material < textures->pack.materialCount && pass < textures->pack.materials[material].passCount,
                  "GUI pass outside the texture package");
    const tex::PackMaterial & owner = textures->pack.materials[material];
    const u32 index = owner.firstPass + pass;
    const tex::PackPass & record = textures->pack.passes[index];

    // A deform pass's condition reads its entity's parms (DeformPassAt), not the frame's.
    if (!textures->passes[index].enabled && (record.flags & (tex::kPackPassSprite | tex::kPackPassTube)) == 0)
    {
        return nullptr;
    }

    Slot & slot = textures->slots[record.texture];

    if (!slot.resident && (textures->arenaBlocks == 0 || !MakeResident(*textures, list, record.texture, true)))
    {
        ++textures->stats.passFallbacks;
        return nullptr;
    }

    u32 blockSlot = textures->passSlots[index];
    blockSlot = blockSlot != kNoBlockSlot ? blockSlot : TakeGuiSlot(*textures, index);

    if (blockSlot == kNoBlockSlot)
    {
        ++textures->stats.passFallbacks;
        return nullptr;
    }

    const bool pooled = blockSlot >= textures->fixedPassSlots;

    if (pooled)
    {
        textures->guiSlotFrame[blockSlot - textures->fixedPassSlots] = textures->chain;
    }

    slot.lastFrame = textures->frame;
    const int context = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    qword_t * const block = textures->passBlocks + (blockSlot * 2U + static_cast<u32>(context)) * kStateStrideQwords;
    const tex::Image & image = textures->images[record.texture];

    // A pooled block samples the base level (TEX1.LCM fixed, K 0); a fixed one keeps its areas' LOD.
    const qword_t * const current =
        CurrentBlock(*textures, textures->passStates[blockSlot], context, block, slot.generation, textures->focalVersion, [&](qword_t * target)
                     {
                         const u64 tex1 = pooled ? (image.tex1 & ~(0xFFFULL << 32)) | 1U : Tex1(image, owner.uvDensityLog2, textures->focalLog2);
                         WriteState(target, s_context, true, tex::RelocateTex0(image.tex0, slot.base), tex1,
                                    tex::RelocateMiptbp(image.miptbp1, slot.base), tex::RelocateMiptbp(image.miptbp2, slot.base), image.clamp,
                                    TestState(0), true);
                     });

    if (current == nullptr)
    {
        ++textures->stats.passFallbacks;
        return nullptr;
    }

    ++textures->stats.passes;

    // A pooled slot's colour block is written every time: the pool hands its slots to other passes,
    // whose own record of what they wrote is about other blocks.
    if (color != nullptr)
    {
        qword_t * const colorBlock = textures->colorBlocks + (blockSlot * 2U + static_cast<u32>(context)) * kPageStrideQwords;
        PassState & dynamic = textures->passes[index];

        if ((record.flags & tex::kPackPassVertexColor) != 0)
        {
            *color = nullptr;
        }
        else if (pooled)
        {
            WriteColor(colorBlock, dynamic.color);
            *color = colorBlock;
        }
        else
        {
            *color = PassColorBlock(dynamic, colorBlock, context);
        }
    }

    return current;
}

bool IsSky(const Textures * textures, u32 material)
{
    PS2_AssertMsg(textures == nullptr || material < textures->pack.materialCount, "batch material outside the texture package");
    return textures != nullptr && textures->pack.materials[material].texture == tex::kPackSky;
}

const void * SkyDepthState()
{
    const int index = s_context == gs::DrawContext::Ctx1 ? 1 : 0;

    if (!s_skyDepthWritten[index])
    {
        WriteState(s_skyDepth[index], s_context, false, 0, 0, 0, 0, 0, GS_SET_TEST(1, 0, 0, 2, 0, 0, 1, 2));
        s_skyDepthWritten[index] = true;
    }

    return s_skyDepth[index];
}

// The planar shadows' state, per drawing context (CHARACTER_SHADOWS.md, SH2): untextured, depth tested
// GEQUAL with no alpha test; the shadow phase's FRAME and ZBUF (gs::BeginShadowMask) keep the colour and
// depth unwritten.
alignas(64) static qword_t s_shadowState[2][kStateStrideQwords];
static bool s_shadowStateWritten[2] = {};

const void * ShadowState()
{
    const int index = s_context == gs::DrawContext::Ctx1 ? 1 : 0;

    if (!s_shadowStateWritten[index])
    {
        WriteState(s_shadowState[index], s_context, false, 0, 0, 0, 0, 0, GS_SET_TEST(0, 0, 0, 0, 0, 0, 1, 2));
        s_shadowStateWritten[index] = true;
    }

    return s_shadowState[index];
}

// Per context, untextured and textured: blended strip and list tags over the material state's.
alignas(64) static qword_t s_blendedTags[2][2][4];
static bool s_blendedTagsWritten[2][2] = {};

const void * BlendedTags(const void * state)
{
    const int index = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    const int textured = state != Untextured(s_context) ? 1 : 0;
    qword_t * const block = s_blendedTags[index][textured];

    if (!s_blendedTagsWritten[index][textured])
    {
        block[0].sw[0] = static_cast<s32>(dma::kVifNop);
        block[0].sw[1] = static_cast<s32>(dma::kVifNop);
        block[0].sw[2] = static_cast<s32>(dma::VifStcycl(1U, 1U));
        block[0].sw[3] = static_cast<s32>(dma::VifUnpack(dma::UnpackFormat::V4_32, 2U, vu::kBatchStateOffset + vu::kBatchStateQwords - 2U, true, false));
        block[1] = gs::DrawingTag(gs::Primitive::TriangleStrip, gs::VertexFormat::StColorPosition, s_context, textured != 0, true);
        block[2] = gs::DrawingTag(gs::Primitive::Triangle, gs::VertexFormat::StColorPosition, s_context, textured != 0, true);
        SyncDCache(block, block + 4);
        s_blendedTagsWritten[index][textured] = true;
    }

    return block;
}

// The lightmap pass's drawing tags in this context's tag place, per drawing context; written once.
alignas(64) static qword_t s_projectorTags[2][4];
static bool s_projectorTagsWritten[2] = {};

const void * ProjectorTags()
{
    const int index = s_context == gs::DrawContext::Ctx1 ? 1 : 0;
    qword_t * const block = s_projectorTags[index];

    if (!s_projectorTagsWritten[index])
    {
        block[0].sw[0] = static_cast<s32>(dma::kVifNop);
        block[0].sw[1] = static_cast<s32>(dma::kVifNop);
        block[0].sw[2] = static_cast<s32>(dma::VifStcycl(1U, 1U));
        block[0].sw[3] = static_cast<s32>(dma::VifUnpack(dma::UnpackFormat::V4_32, 2U, vu::kBatchStateOffset + vu::kBatchStateQwords - 2U, true, false));
        block[1] = gs::LightmapTag(gs::Primitive::TriangleStrip, gs::VertexFormat::StColorPosition, s_context);
        block[2] = gs::LightmapTag(gs::Primitive::Triangle, gs::VertexFormat::StColorPosition, s_context);
        SyncDCache(block, block + 4);
        s_projectorTagsWritten[index] = true;
    }

    return block;
}

bool PageClut(const Textures * textures, u32 page, u32 & block, u32 & generation)
{
    if (textures == nullptr || page >= textures->pack.pageCount)
    {
        return false;
    }

    const u32 texture = textures->pack.pages[page];
    const Slot & slot = textures->slots[texture];

    if (!slot.resident)
    {
        return false;
    }

    // TEX0's CBP, bits 37-50, after the slot's relocation.
    block = static_cast<u32>((tex::RelocateTex0(textures->images[texture].tex0, slot.base) >> 37) & 0x3FFFU);
    generation = slot.generation;
    return true;
}

void DrawSkyBox(Textures * textures, dma::DisplayList & list, gs::DrawContext context, const math::Mat4 & viewProjection)
{
    if (textures == nullptr || !s_textured || textures->pack.sky == nullptr)
    {
        return;
    }

    const tex::PackSky & sky = *textures->pack.sky;
    const u64 c = context == gs::DrawContext::Ctx1 ? 1U : 0U;
    const math::Vec4 scale = gs::WindowScale();
    const math::Vec4 offset = gs::WindowOffset();
    bool flushed = false;

    // Face by face, each made resident and drawn before the next: a face may evict one drawn before
    // it (MakeResident), never one still to draw.
    for (u32 face = 0; face < tex::kPackSkyFaces; ++face)
    {
        SkyVertex polygon[kSkyMaxVertices];
        const u32 count = ClipSkyFace(viewProjection, face, polygon);

        if (count < 3)
        {
            continue;
        }

        // From the arena's top, like the passes' textures, out of the diffuse textures' way.
        const u32 texture = sky.faces[face];
        Slot & slot = textures->slots[texture];

        // A face drawn before the areas: when the view's textures leave no room, it takes the place of
        // the one the pass needs furthest ahead, and gives way to the areas' textures in turn (nothing
        // later in the pass uses it), so the sky always draws.
        if (!slot.resident && (textures->arenaBlocks == 0 || !MakeResident(*textures, list, texture, true)))
        {
            ++textures->stats.skyFallbacks;
            continue;
        }

        slot.lastFrame = textures->frame;
        ++textures->stats.skyFaces;

        if (!flushed)
        {
            list.FlushPaths();
            flushed = true;
        }

        // One A+D tag: TEX0, TEX1, CLAMP, TEST and PRIM, then ST, RGBAQ and XYZ2 per corner. One
        // level, bilinear, clamped at the face's edges; depth neither tested nor written (the 2D
        // environment masks it); a fan of perspective-correct STQ, the sky's colour modulating.
        const int writes = 5 + 3 * static_cast<int>(count);
        gs::GifWriter writer = list.BeginDirect(1 + writes);
        writer.BeginAd(writes);
        writer.Ad(GS_REG_TEX0_1 + c, tex::RelocateTex0(textures->images[texture].tex0, slot.base));
        writer.Ad(GS_REG_TEX1_1 + c, textures->images[texture].tex1);
        writer.Ad(GS_REG_CLAMP_1 + c, GS_SET_CLAMP(1, 1, 0, 0, 0, 0));
        writer.Ad(GS_REG_TEST_1 + c, GS_SET_TEST(0, 0, 0, 0, 0, 0, 1, 1));
        writer.Ad(GS_REG_PRIM, GS_SET_PRIM(PRIM_TRIANGLE_FAN, PRIM_SHADE_GOURAUD, 1, 0, 0, 0, PRIM_MAP_ST, c, 0));

        for (u32 index = 0; index < count; ++index)
        {
            const SkyVertex & vertex = polygon[index];
            const float q = 1.0f / vertex.w;
            const float x = (vertex.x * q * scale.x + offset.x) * 16.0f + 0.5f;
            const float y = (vertex.y * q * scale.y + offset.y) * 16.0f + 0.5f;

            writer.Ad(GS_REG_ST, GS_SET_ST(std::bit_cast<u32>(vertex.s * q), std::bit_cast<u32>(vertex.t * q)));
            writer.Ad(GS_REG_RGBAQ, GS_SET_RGBAQ(sky.color[0], sky.color[1], sky.color[2], sky.color[3], std::bit_cast<u32>(q)));
            writer.Ad(GS_REG_XYZ2, GS_SET_XYZ(static_cast<u32>(x), static_cast<u32>(y), 0));
        }

        list.EndDirect(writer);
    }
}

void EndTextures(Textures * textures)
{
    if (textures != nullptr)
    {
        textures->inPass = false;
    }
}

TextureStats GetTextureStats(const Textures * textures)
{
    return textures != nullptr ? textures->stats : TextureStats{};
}

#if PS2_D3BFG_DEBUG
PS2_COLD_FUNC void SetLodMode(int mode)
{
    s_lodMode = mode;
}
#endif // PS2_D3BFG_DEBUG

} // namespace ps2::renderer::world

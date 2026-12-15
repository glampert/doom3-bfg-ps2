// ================================================================================================
// File: draw.cpp
// Brief: Adapt native quad/text contracts to bounded ordered GS sprites on a 640x480 canvas.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/ui/draw.h"
#include "ps2/renderer/image_backend.h"
#include "ps2/renderer/logical_renderer.h"
#include "ps2/renderer/render_system.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"
#include "ps2/ui/masks.h"
#include "ps2/ui/page_image.h"

#include <bit>
#include <cstdint>
#include <idlib/precompiled.h>
#include <renderer/tr_local.h>

namespace
{

static bool s_initialized = false;
static bool s_swfDraw = false;
static uint64 s_savedSwfState = 0;
static uint32 s_savedSwfColor = 0;
static const void * s_maskKeys[ps2::ui::kMaxActiveMasks] = {};
static ps2::ui::ConvexMask s_masks[ps2::ui::kMaxActiveMasks] = {};
static int s_maskCount = 0;
static const void * s_captureMask = nullptr;
static ps2::ui::MaskBuilder s_maskBuilder;

// A mask the convex bridge cannot express is replayed into the GS depth buffer, one at a time.
static constexpr int kMaxCaptureTriangles = 256;
static constexpr int kMaxCaptureLines = 192;
static ps2::ui::MaskPoint (*s_captureTriangles)[3] = nullptr;
static ps2::ui::MaskPoint (*s_captureLines)[2] = nullptr;
static int s_captureTriangleCount = 0;
static int s_captureLineCount = 0;
static bool s_captureOverflow = false;
static const void * s_depthMaskKey = nullptr;
static int s_depthBounds[4] = {};

// The EE's native RGBA byte order is little endian; no idlib swap initialization is required.
static_assert(std::endian::native == std::endian::little);
static constexpr uint64 kBlendAlpha = GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA;
static constexpr uint64 kBlendSwf = GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA;
static constexpr uint64 kBlendSwfAdd = GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE;

// SWF screen asks for DST_COLOR/ONE with a subtract op; the shipped GL backend ignores blend ops,
// so the PC result is Cd + Cd * Cs.
static constexpr uint64 kBlendSwfScreen = GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ONE;
static constexpr uint64 kAllowedState = GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_DEPTHMASK | GLS_DEPTHFUNC_BITS | GLS_OVERRIDE;

// Native SWF also draws outlines in line mode and requests the screen blend op.
static constexpr uint64 kAllowedSwfState = kAllowedState | GLS_POLYMODE_LINE | GLS_BLENDOP_SUB;

struct Profile
{
    const idImage * image;
    ps2::renderer::gs::BlendMode blend;
    ps2::renderer::gs::Color tint;
    bool vertexColor;
    bool enabled;
    bool swf = false;
    // Native line mode: each triangle draws its edges as one-pixel lines.
    bool lines = false;
};

struct Batch
{
    Profile profile;
    int firstVertex;
    int vertexCount;
    int firstIndex;
    int indexCount;
    // An in-world GUI's draw (BeginWorldGui): its material, which the world's textures draw.
    const idMaterial * material = nullptr;
};

static idDrawVert * s_vertices = nullptr;
static triIndex_t * s_indexes = nullptr;
static Batch * s_batches = nullptr;
static int s_vertexCount = 0;
static int s_indexCount = 0;
static int s_batchCount = 0;
static bool s_flushing = false;
static ps2::ui::GeometryStats s_geometryStats = {};

// An in-world GUI redraws into the collector (BeginWorldGui): nothing flushes until EndWorldGui
// hands its draws over, and what does not fit is left out.
static bool s_worldGui = false;
static u32 s_worldGuiDropped = 0;

PS2_COLD_FUNC void FreeGeometry()
{
    ps2::system::heap::Free(s_captureLines);
    ps2::system::heap::Free(s_captureTriangles);
    ps2::system::heap::Free(s_batches);
    ps2::system::heap::Free(s_indexes);
    ps2::system::heap::Free(s_vertices);

    s_captureLines = nullptr;
    s_captureTriangles = nullptr;
    s_batches = nullptr;
    s_indexes = nullptr;
    s_vertices = nullptr;
    s_vertexCount = s_indexCount = s_batchCount = 0;
}

// The pixel rectangle holding a fixed point, widened to cover every pixel a primitive may touch.
void GrowBounds(int (&bounds)[4], int x, int y)
{
    const int left = x / 16;
    const int top  = y / 16;
    const int right  = Min((x + 15) / 16 + 1, ps2::renderer::gs::Width());
    const int bottom = Min((y + 15) / 16 + 1, ps2::renderer::gs::Height());

    if (bounds[0] >= bounds[2])
    {
        bounds[0] = left;
        bounds[1] = top;
        bounds[2] = right;
        bounds[3] = bottom;
        return;
    }

    bounds[0] = Min(bounds[0], left);
    bounds[1] = Min(bounds[1], top);
    bounds[2] = Max(bounds[2], right);
    bounds[3] = Max(bounds[3], bottom);
}

// Replays a captured mask into the depth buffer and records the pixels it may cover.
void WriteDepthMask()
{
    using namespace ps2::ui;

    const Viewport viewport{ ps2::renderer::gs::Width(), ps2::renderer::gs::Height() };
    int bounds[4] = {};

    for (int index = 0; index < s_captureTriangleCount; ++index)
    {
        const auto & points = s_captureTriangles[index];
        const Vertex input[3] = { { points[0].x, points[0].y, 0.0f, 0.0f, 0, 0, 0, 255 },
                                  { points[1].x, points[1].y, 0.0f, 0.0f, 0, 0, 0, 255 },
                                  { points[2].x, points[2].y, 0.0f, 0.0f, 0, 0, 0, 255 } };
        FixedTriangle pieces[kMaxClippedTriangles];
        int count = 0;
        const Result mapped = MapTriangle(input, viewport, 1, 1, pieces, count);
        PS2_AssertMsg(mapped != Result::Invalid, "invalid native SWF mask triangle");

        for (int piece = 0; piece < count; ++piece)
        {
            for (const auto & vertex : pieces[piece].vertices)
            {
                GrowBounds(bounds, vertex.x, vertex.y);
            }

            ps2::renderer::MaskTriangleFixed(pieces[piece]);
        }
    }

    for (int index = 0; index < s_captureLineCount; ++index)
    {
        const auto & points = s_captureLines[index];
        const Vertex input[2] = { { points[0].x, points[0].y, 0.0f, 0.0f, 0, 0, 0, 255 },
                                  { points[1].x, points[1].y, 0.0f, 0.0f, 0, 0, 0, 255 } };
        FixedLine line = {};
        const Result result = MapLine(input, viewport, line);
        PS2_AssertMsg(result != Result::Invalid, "invalid native SWF mask line");

        if (result == Result::Draw)
        {
            for (const auto & vertex : line.vertices)
            {
                GrowBounds(bounds, vertex.x, vertex.y);
            }

            ps2::renderer::MaskLineFixed(line);
        }
    }

    for (int i = 0; i < 4; ++i)
    {
        s_depthBounds[i] = bounds[i];
    }
}

#if PS2_D3BFG_ASSERTS
void Require(const idRenderSystemLocal * owner, const char * method, bool drawing = false)
{
    PS2_Assert(owner != nullptr);
    if (!s_initialized || owner != &tr || !ps2::renderer::IsInitialized() || (drawing && !ps2::renderer::FrameStarted())) [[unlikely]]
    {
        ps2::renderer::Unavailable(method);
    }
}
#endif // PS2_D3BFG_ASSERTS

inline bool PortableFloat(float value)
{
    const auto bits = std::bit_cast<std::uint32_t>(value) & 0x7FFFFFFFU;
    return bits < 0x7F800000U && (bits == 0 || bits >= 0x00800000U);
}

inline bool UnitValue(float value)
{
    return PortableFloat(value) && value >= 0.0f && value <= 1.0f;
}

inline u8 ByteColor(float value)
{
#if PS2_D3BFG_ASSERTS
    if (!UnitValue(value)) [[unlikely]]
    {
        ps2::FatalError("invalid native UI color");
    }
#endif // PS2_D3BFG_ASSERTS

    return static_cast<u8>(value * 255.0f); // Match native PackColor/Ftob truncation.
}

inline ps2::renderer::gs::Color CurrentColor()
{
    const uint32 packed = tr.currentColorNativeBytesOrder;
    return { static_cast<u8>(packed & 255U), static_cast<u8>((packed >> 8) & 255U),
             static_cast<u8>((packed >> 16) & 255U), static_cast<u8>((packed >> 24) & 255U) };
}

ps2::renderer::gs::BlendMode Blend(uint64 state)
{
    const uint64 equation = state & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS);

    // The subtract op belongs only to screen blending, whose PC result ignores it.
    const bool screen = s_swfDraw && equation == kBlendSwfScreen;

#if PS2_D3BFG_ASSERTS
    const uint64 depth = state & GLS_DEPTHFUNC_BITS;

    if ((state & ~(s_swfDraw ? kAllowedSwfState : kAllowedState)) != 0 || ((state & GLS_BLENDOP_SUB) != 0 && !screen) ||
        (depth != GLS_DEPTHFUNC_LESS && depth != GLS_DEPTHFUNC_ALWAYS) ||
        (equation != GLS_DEFAULT && equation != kBlendAlpha &&
         !(s_swfDraw && (equation == kBlendSwf || equation == kBlendSwfAdd || screen)))) [[unlikely]]
    {
        ps2::renderer::Unavailable("native UI blend/state profile");
    }
#endif // PS2_D3BFG_ASSERTS

    if (screen)
    {
        return ps2::renderer::gs::BlendMode::Screen;
    }

    if (s_swfDraw && equation == kBlendSwfAdd)
    {
        return ps2::renderer::gs::BlendMode::AdditiveAlpha;
    }

    return equation == GLS_DEFAULT ? ps2::renderer::gs::BlendMode::Replace : ps2::renderer::gs::BlendMode::StraightAlpha;
}

uint64 CombinedState(uint64 stageState)
{
    return (tr.currentGLState & GLS_OVERRIDE) != 0 ? tr.currentGLState & ~GLS_OVERRIDE : tr.currentGLState | stageState;
}

// The registers a 2D material whose expressions read shader parameters may have (the armor pulse uses a few).
static constexpr int kMaxEvaluatedRegisters = 32;

Profile MaterialProfile(const idMaterial * material, ps2::renderer::gs::Color base)
{
    PS2_Assert(material != nullptr);

    // id's level purge resets every declaration a map load did not name, the menu's file-declared
    // materials included; id's backend parses a material it draws again (EnsureNotPurged), as this does.
    const_cast<idMaterial *>(material)->EnsureNotPurged();
    const shaderStage_t & stage = *material->GetStage(0);

#if PS2_D3BFG_ASSERTS
    if (material->GetNumStages() != 1 || (material->ConstantRegisters() == nullptr && material->GetNumRegisters() > kMaxEvaluatedRegisters) ||
        material->TestMaterialFlag(MF_DEFAULTED | MF_POLYGONOFFSET) || material->HasSubview() || material->Deform() != DFRM_NONE ||
        material->GetNumRegisters() < 1 || material->GetNumRegisters() > MAX_EXPRESSION_REGISTERS) [[unlikely]]
    {
        ps2::renderer::Unavailable("native UI requires one constant material stage");
    }

    if (stage.lighting != SL_AMBIENT || stage.hasAlphaTest || stage.newStage != nullptr ||
        stage.texture.texgen != TG_EXPLICIT || stage.texture.hasMatrix || stage.texture.cinematic != nullptr ||
        stage.texture.dynamic != DI_STATIC || stage.privatePolygonOffset != 0.0f || stage.ignoreAlphaTest ||
        (stage.vertexColor != SVC_IGNORE && stage.vertexColor != SVC_MODULATE)) [[unlikely]]
    {
        ps2::renderer::Unavailable("native UI material stage profile");
    }
#endif // PS2_D3BFG_ASSERTS

    // id's GUI model evaluates a 2D material's registers with every shader parameter 1 (GuiModel.cpp): the
    // player view's armor pulse reads one (armorViewEffect's alpha parm3).
    const int registers = material->GetNumRegisters();
    float evaluated[kMaxEvaluatedRegisters];
    const float * values = material->ConstantRegisters();

    if (values == nullptr)
    {
        static constexpr float kParms[MAX_ENTITY_SHADER_PARMS] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        static constexpr float kGlobalParms[MAX_GLOBAL_SHADER_PARMS] = {};
        material->EvaluateRegisters(evaluated, kParms, kGlobalParms, 0.0f, nullptr);
        values = evaluated;
    }

    const auto Register = [registers, values](int index)
    {
        PS2_AssertMsg(index >= 0 && index < registers, "native UI material register outside bounds");
        const float value = values[index];
        PS2_AssertMsg(UnitValue(value), "native UI material register outside unit range");
        return value;
    };

    const float condition = Register(stage.conditionRegister);
    const u8 channels[] = { base.r, base.g, base.b, base.a };
    u8 modulated[4] = {};

    for (int i = 0; i < 4; ++i)
    {
        modulated[i] = static_cast<u8>(Register(stage.color.registers[i]) * static_cast<float>(channels[i]));
    }

#if PS2_D3BFG_ASSERTS
    ps2::renderer::ValidateUiImage(stage.texture.image);
#endif // PS2_D3BFG_ASSERTS

    const uint64 state = CombinedState(stage.drawStateBits);
    return { stage.texture.image, Blend(state), { modulated[0], modulated[1], modulated[2], modulated[3] }, stage.vertexColor == SVC_MODULATE,
             condition != 0.0f, s_swfDraw, (state & GLS_POLYMODE_LINE) != 0 };
}

float DecodeHalf(halfFloat_t value)
{
    const u32 bits = value;
    const u32 exponent = (bits >> 10) & 31U;
    const u32 mantissa = bits & 1023U;

#if PS2_D3BFG_ASSERTS
    if (exponent == 31U) [[unlikely]]
    {
        ps2::FatalError("native UI half UV is not finite");
    }
#endif //PS2_D3BFG_ASSERTS

    // Native F16toF32 uses powf and maps Inf/NaN to small numbers. Decode checked bits directly.
    if (exponent != 0)
    {
        return std::bit_cast<float>(((bits & 32768U) << 16) | ((exponent + 112U) << 23) | (mantissa << 13));
    }

    const float magnitude = static_cast<float>(mantissa) * (1.0f / 16777216.0f);
    return (bits & 32768U) != 0 ? -magnitude : magnitude;
}

struct DecodedVertex
{
    ps2::ui::Vertex vertex;

    // Native GUI shading adds color2 * 2 - 1 to the textured color: per unit, 2 * byte - 255.
    s16 add[3];
};

DecodedVertex DecodeVertex(const idDrawVert & vertex, const Profile & profile)
{
#if PS2_D3BFG_ASSERTS
    if (!PortableFloat(vertex.xyz.z) || vertex.xyz.z != 0.0f) [[unlikely]]
    {
        ps2::FatalError("native UI vertex requires zero depth");
    }
#endif // PS2_D3BFG_ASSERTS

    // PackColor(0.5) gives 127 and a cleared vertex 128: both are the zero term. Only native
    // SWF shading admits other color terms, and only for RGB.
    const auto ZeroTerm = [&profile](u8 value) { return value == 128 || (profile.swf && value == 127); };

#if PS2_D3BFG_ASSERTS
    for (int channel = 0; channel < 4; ++channel)
    {
        if (!ZeroTerm(vertex.color2[channel]) && (!profile.swf || channel == 3)) [[unlikely]]
        {
            ps2::renderer::Unavailable("native UI additive vertex color");
        }
    }
#endif // PS2_D3BFG_ASSERTS

    DecodedVertex output = {};

    for (int channel = 0; channel < 3; ++channel)
    {
        const u8 value = vertex.color2[channel];

        if (!ZeroTerm(value))
        {
            output.add[channel] = static_cast<s16>(2 * static_cast<int>(value) - 255);
        }
    }

    const auto Modulate = [](u8 color, u8 tint) { return static_cast<u8>((static_cast<u32>(color) * tint + 127U) / 255U); };
    const auto & tint = profile.tint;

    output.vertex = { vertex.xyz.x, vertex.xyz.y, DecodeHalf(vertex.st[0]), DecodeHalf(vertex.st[1]),
                      profile.vertexColor ? Modulate(vertex.color[0], tint.r) : tint.r,
                      profile.vertexColor ? Modulate(vertex.color[1], tint.g) : tint.g,
                      profile.vertexColor ? Modulate(vertex.color[2], tint.b) : tint.b,
                      profile.vertexColor ? Modulate(vertex.color[3], tint.a) : tint.a };
    return output;
}

// The shading of a primitive whose vertices share one native color term.
template <size_t Count>
ps2::renderer::Shading MakeShading(const DecodedVertex (&vertices)[Count], ps2::renderer::gs::BlendMode blend)
{
    ps2::renderer::Shading shading;
    shading.blend = blend;
    shading.masked = s_depthMaskKey != nullptr;
    bool any = false;
    bool negative = false;
    bool black = true;

    for (int channel = 0; channel < 3; ++channel)
    {
        shading.add[channel] = vertices[0].add[channel];
        any = any || shading.add[channel] != 0;
        negative = negative || shading.add[channel] < 0;
    }

    for (const auto & decoded : vertices)
    {
#if PS2_D3BFG_ASSERTS
        for (int channel = 0; channel < 3; ++channel)
        {
            if (decoded.add[channel] != shading.add[channel]) [[unlikely]]
            {
                ps2::renderer::Unavailable("native UI varying additive color");
            }
        }
#endif // PS2_D3BFG_ASSERTS

        black = black && decoded.vertex.r == 0 && decoded.vertex.g == 0 && decoded.vertex.b == 0;
    }

    // A zero color multiply leaves only the additive color, drawn in one constant-color pass.
    shading.replaceColor = any && black && !negative;
    return shading;
}

idDrawVert * Allocate(int vertexCount, const triIndex_t * indexes, int indexCount, const Profile & profile)
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "native UI indexed allocation", true);

    if (s_flushing || vertexCount <= 0 || vertexCount > ps2::ui::kMaxVertices || indexes == nullptr ||
        indexCount <= 0 || indexCount > ps2::ui::kMaxIndexes || indexCount % 3 != 0 ||
        (profile.blend != ps2::renderer::gs::BlendMode::Replace && profile.blend != ps2::renderer::gs::BlendMode::StraightAlpha &&
         profile.blend != ps2::renderer::gs::BlendMode::AdditiveAlpha && profile.blend != ps2::renderer::gs::BlendMode::Screen)) [[unlikely]]
    {
        ps2::FatalError("invalid native UI indexed request");
    }

    ps2::renderer::ValidateUiImage(profile.image);

    for (int index = 0; index < indexCount; ++index)
    {
        if (indexes[index] >= vertexCount) [[unlikely]]
        {
            ps2::FatalError("native UI index outside vertex span");
        }
    }
#endif // PS2_D3BFG_ASSERTS

    // Prior callers have completed their write-only spans; reject oversized requests before any flush.
    if (vertexCount > ps2::ui::kMaxVertices - s_vertexCount || indexCount > ps2::ui::kMaxIndexes - s_indexCount ||
        s_batchCount == ps2::ui::kMaxDraws)
    {
        ps2::ui::Flush();
    }

    idDrawVert * const output = s_vertices + s_vertexCount;
    s_batches[s_batchCount++] = { profile, s_vertexCount, vertexCount, s_indexCount, indexCount };
    memcpy(s_indexes + s_indexCount, indexes, static_cast<size_t>(indexCount) * sizeof(*indexes));
    s_vertexCount += vertexCount;
    s_indexCount += indexCount;

    if (static_cast<u32>(s_vertexCount) > s_geometryStats.peakVertices)
    {
        s_geometryStats.peakVertices = static_cast<u32>(s_vertexCount);
    }
    if (static_cast<u32>(s_indexCount) > s_geometryStats.peakIndexes)
    {
        s_geometryStats.peakIndexes = static_cast<u32>(s_indexCount);
    }
    if (static_cast<u32>(s_batchCount) > s_geometryStats.peakDraws)
    {
        s_geometryStats.peakDraws = static_cast<u32>(s_batchCount);
    }

    return output;
}

// Records an in-world GUI's draw: null (counted) when the collector has no room left, since a GUI
// redraw cannot flush.
idDrawVert * AllocateWorldGui(int vertexCount, const triIndex_t * indexes, int indexCount, const idMaterial * material)
{
#if PS2_D3BFG_ASSERTS
    if (vertexCount <= 0 || indexes == nullptr || indexCount <= 0 || indexCount % 3 != 0) [[unlikely]]
    {
        ps2::FatalError("invalid in-world GUI draw");
    }

    for (int index = 0; index < indexCount; ++index)
    {
        if (indexes[index] >= vertexCount) [[unlikely]]
        {
            ps2::FatalError("in-world GUI index outside its vertices");
        }
    }
#endif // PS2_D3BFG_ASSERTS

    if (vertexCount > ps2::ui::kMaxVertices - s_vertexCount || indexCount > ps2::ui::kMaxIndexes - s_indexCount)
    {
        ++s_worldGuiDropped;
        return nullptr;
    }

    idDrawVert * const output = s_vertices + s_vertexCount;

    // A draw of the previous one's material continues it (a string's glyphs), its indexes moved past
    // the earlier vertices.
    if (s_batchCount != 0)
    {
        Batch & previous = s_batches[s_batchCount - 1];

        if (previous.material == material && previous.vertexCount + vertexCount <= ps2::ui::kWorldGuiMergeVertices)
        {
            for (int index = 0; index < indexCount; ++index)
            {
                s_indexes[s_indexCount + index] = static_cast<triIndex_t>(indexes[index] + previous.vertexCount);
            }

            previous.vertexCount += vertexCount;
            previous.indexCount += indexCount;
            s_vertexCount += vertexCount;
            s_indexCount += indexCount;
            return output;
        }
    }

    if (s_batchCount == ps2::ui::kMaxDraws)
    {
        ++s_worldGuiDropped;
        return nullptr;
    }

    Batch & batch = s_batches[s_batchCount++];
    batch = {};
    batch.firstVertex = s_vertexCount;
    batch.vertexCount = vertexCount;
    batch.firstIndex = s_indexCount;
    batch.indexCount = indexCount;
    batch.material = material;
    memcpy(s_indexes + s_indexCount, indexes, static_cast<size_t>(indexCount) * sizeof(*indexes));
    s_vertexCount += vertexCount;
    s_indexCount += indexCount;
    return output;
}

// An in-world GUI's quad or triangle from corners (x, y, s, t), in id's vertex colour, the current one.
void WorldGuiCorners(const idVec4 * const * corners, int count, const triIndex_t * indexes, int indexCount, const idMaterial * material)
{
    idDrawVert * const vertices = AllocateWorldGui(count, indexes, indexCount, material);

    for (int corner = 0; vertices != nullptr && corner < count; ++corner)
    {
        vertices[corner].Clear();
        vertices[corner].xyz.Set((*corners[corner])[0], (*corners[corner])[1], 0.0f);
        vertices[corner].SetTexCoord((*corners[corner])[2], (*corners[corner])[3]);
        vertices[corner].SetNativeOrderColor(tr.currentColorNativeBytesOrder);
        vertices[corner].ClearColor2();
    }
}

void CountTriangles(u32 count)
{
    PS2_AssertMsg(s_geometryStats.triangles <= UINT_MAX - count, "native UI geometry counter overflow");
    s_geometryStats.triangles += count;
}

bool HasColorTerm(const ps2::renderer::Shading & shading)
{
    return shading.replaceColor || shading.add[0] != 0 || shading.add[1] != 0 || shading.add[2] != 0;
}

#if PS2_D3BFG_ASSERTS
// Screen passes carry the source in alpha; an additive term has no place in that equation.
void ValidateShading(const ps2::renderer::Shading & shading)
{
    if (shading.blend == ps2::renderer::gs::BlendMode::Screen && HasColorTerm(shading)) [[unlikely]]
    {
        ps2::renderer::Unavailable("native SWF screen blending with an additive color term");
    }
}
#endif // PS2_D3BFG_ASSERTS

// Counts a drawn source primitive's screen blending and additive color term.
void CountShading(const ps2::renderer::Shading & shading)
{
    const bool colorTerm = HasColorTerm(shading);
    PS2_AssertMsg(s_geometryStats.screen != UINT_MAX && s_geometryStats.colorTerms != UINT_MAX, "native UI geometry counter overflow");

    s_geometryStats.screen += shading.blend == ps2::renderer::gs::BlendMode::Screen ? 1U : 0U;
    s_geometryStats.colorTerms += colorTerm ? 1U : 0U;
}

void Triangle(const ps2::ui::Vertex (&input)[3], const idImage * image,
              const ps2::renderer::Shading & shading, bool emit)
{
    using namespace ps2::ui;

    FixedTriangle fixed[kMaxClippedTriangles];
    auto * const pages = ps2::renderer::UiPageImage(image);
    int fixedCount = 0;

    // Assertion builds validate the original input too: an empty/offscreen mask must never hide malformed UVs.
    if (pages == nullptr)
    {
        const Result mapped = MapTriangle(input, { ps2::renderer::gs::Width(), ps2::renderer::gs::Height() }, image->GetUploadWidth(),
                                          image->GetUploadHeight(), fixed, fixedCount);
        PS2_AssertMsg(mapped != Result::Invalid, "invalid native UI triangle or UV");
    }
    else
    {
        PS2_AssertMsg(pages->ValidateTriangle(input), "invalid native UI triangle or UV");
    }

#if PS2_D3BFG_ASSERTS
    // A screen pass reads one color channel as alpha: white texels, or a paletted channel CLUT.
    if (shading.blend == ps2::renderer::gs::BlendMode::Screen &&
        (pages != nullptr ? !pages->SupportsScreen() : image != ps2::renderer::ConsoleWhiteImage())) [[unlikely]]
    {
        ps2::renderer::Unavailable("native SWF screen blending over this image");
    }

    ValidateShading(shading);
#endif // PS2_D3BFG_ASSERTS

    if (emit)
    {
        CountShading(shading);
    }

    // Most text/console geometry has no mask. Keep it on the original page/fixed path.
    if (s_maskCount == 0)
    {
        if (emit && pages != nullptr)
        {
            const u32 before = pages->GetStats().triangles;
            const bool drawn = pages->DrawTriangle(input, shading);
            PS2_AssertMsg(drawn, "native UI paged triangle failed");
            CountTriangles(pages->GetStats().triangles - before);
        }
        else if (emit)
        {
            CountTriangles(static_cast<u32>(fixedCount));
            for (int triangle = 0; triangle < fixedCount; ++triangle)
            {
                const bool drawn = ps2::renderer::TexturedTriangleFixed(ps2::renderer::ConsoleImageTexture(image), fixed[triangle], shading);
                PS2_AssertMsg(drawn, "native UI triangle texture residency failed");
            }
        }

        return;
    }

    Vertex clipped[kMaxMaskClipVertices];
    int count = 0;
    const bool clippedValid = ClipMaskTriangle(input, s_masks, s_maskCount, clipped, count);
    PS2_AssertMsg(clippedValid, "native UI mask clipping exceeds bounded geometry");

    for (int i = 1; i + 1 < count; ++i)
    {
        const Vertex piece[3] = { clipped[0], clipped[i], clipped[i + 1] };
        if (pages != nullptr)
        {
            #if PS2_D3BFG_ASSERTS
            if (!pages->ValidateTriangle(piece)) [[unlikely]]
            {
                ps2::FatalError("invalid native UI masked page geometry");
            }
            #endif //PS2_D3BFG_ASSERTS

            if (emit)
            {
                const u32 before = pages->GetStats().triangles;
                const bool drawn = pages->DrawTriangle(piece, shading);
                PS2_AssertMsg(drawn, "native UI paged triangle failed");
                CountTriangles(pages->GetStats().triangles - before);
            }
        }
        else
        {
            fixedCount = 0;
            const Result mapped = MapTriangle(piece, { ps2::renderer::gs::Width(), ps2::renderer::gs::Height() }, image->GetUploadWidth(),
                                              image->GetUploadHeight(), fixed, fixedCount);
            PS2_AssertMsg(mapped != Result::Invalid, "invalid native UI masked triangle");

            if (emit)
            {
                CountTriangles(static_cast<u32>(fixedCount));
                for (int triangle = 0; triangle < fixedCount; ++triangle)
                {
                    const bool drawn = ps2::renderer::TexturedTriangleFixed(ps2::renderer::ConsoleImageTexture(image), fixed[triangle], shading);
                    PS2_AssertMsg(drawn, "native UI triangle texture residency failed");
                }
            }
        }
    }
}

void Line(const ps2::ui::Vertex (&input)[2], const ps2::renderer::Shading & shading, bool emit)
{
    using namespace ps2::ui;

    const Viewport viewport{ ps2::renderer::gs::Width(), ps2::renderer::gs::Height() };
    FixedLine fixed = {};

#if PS2_D3BFG_ASSERTS
    // Validate the original segment even when a mask or the screen hides all of it.
    if (MapLine(input, viewport, fixed) == Result::Invalid) [[unlikely]]
    {
        ps2::FatalError("invalid native UI line");
    }

    ValidateShading(shading);
#endif // PS2_D3BFG_ASSERTS

    Vertex visible[2] = { input[0], input[1] };
    bool shown = true;

    if (s_maskCount != 0)
    {
        const bool clippedValid = ClipMaskLine(input, s_masks, s_maskCount, visible, shown);
        PS2_AssertMsg(clippedValid, "native UI mask clipping rejects a line");
    }

    if (!emit || !shown || MapLine(visible, viewport, fixed) != Result::Draw)
    {
        return;
    }

    CountShading(shading);
    PS2_AssertMsg(s_geometryStats.lines != UINT_MAX, "native UI geometry counter overflow");
    ++s_geometryStats.lines;

    const bool drawn = ps2::renderer::LineFixed(fixed, shading);
    PS2_AssertMsg(drawn, "native UI line submission failed");
}

void Emit(const ps2::ui::Rect & rect, const idImage * image, ps2::renderer::gs::Color color, ps2::renderer::gs::BlendMode blend)
{
#if PS2_D3BFG_ASSERTS
    if (s_captureMask != nullptr) [[unlikely]]
    {
        ps2::FatalError("native SWF mask requires indexed fill geometry");
    }
    if (image == nullptr || !image->IsLoaded()) [[unlikely]]
    {
        ps2::FatalError("native UI unloaded image");
    }
#endif // PS2_D3BFG_ASSERTS

    auto * const pages = ps2::renderer::UiPageImage(image);

    // PageImage validates full-atlas UVs, including the admitted retail font's outer half texel.
    // MapRect validates rectangle positions/sizes independently of texture coordinates here.
    auto validation = rect;

    if (pages != nullptr)
    {
        validation.s0 = validation.t0 = 0.0f;
        validation.s1 = validation.t1 = 1.0f;
    }

    ps2::ui::FixedRect fixed = {};
    const auto result = ps2::ui::MapRect(validation, { ps2::renderer::gs::Width(), ps2::renderer::gs::Height() },
                                         pages != nullptr ? 1 : image->GetUploadWidth(),
                                         pages != nullptr ? 1 : image->GetUploadHeight(), fixed);
    PS2_AssertMsg(result != ps2::ui::Result::Invalid, "invalid native UI rectangle or UV");

    if (result == ps2::ui::Result::Clipped && pages == nullptr)
    {
        return;
    }

    ps2::renderer::Shading shading;
    shading.blend = blend;
    shading.masked = s_depthMaskKey != nullptr;

    if (pages != nullptr || s_maskCount != 0 || shading.masked || blend == ps2::renderer::gs::BlendMode::Screen)
    {
        const ps2::ui::Vertex corners[] = {
            { rect.x, rect.y, rect.s0, rect.t0, color.r, color.g, color.b, color.a },
            { rect.x + rect.width, rect.y, rect.s1, rect.t0, color.r, color.g, color.b, color.a },
            { rect.x + rect.width, rect.y + rect.height, rect.s1, rect.t1, color.r, color.g, color.b, color.a },
            { rect.x, rect.y + rect.height, rect.s0, rect.t1, color.r, color.g, color.b, color.a }
        };
        const ps2::ui::Vertex triangles[][3] = {
            { corners[0], corners[1], corners[2] },
            { corners[0], corners[2], corners[3] }
        };

#if PS2_D3BFG_ASSERTS
        for (const auto & triangle : triangles)
        {
            Triangle(triangle, image, shading, false);
        }
#endif // PS2_D3BFG_ASSERTS

        if (result == ps2::ui::Result::Clipped)
        {
            return;
        }

        // Direct glyph/quad draws must retire older indexed SWF runs before loading cache pages.
        ps2::ui::Flush();

        for (const auto & triangle : triangles)
        {
            Triangle(triangle, image, shading, true);
        }

        return;
    }

    const bool drawn = ps2::renderer::TexturedRectFixed(ps2::renderer::ConsoleImageTexture(image), fixed, color, blend);
    PS2_AssertMsg(drawn, "native UI texture residency failed");
}

void Character(int x, int y, int character, bool big)
{
    const int ch = character & 255;
    if (ch == ' ')
    {
        return;
    }

    const int width = big ? BIGCHAR_WIDTH : SMALLCHAR_WIDTH;
    const int height = SMALLCHAR_HEIGHT;
    const float s = static_cast<float>(ch & 15) / 16.0f;
    const float t = static_cast<float>(ch >> 4) / 16.0f;

    Emit({ static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height),
           s, t, s + 0.0625f, t + 0.0625f },
         ps2::renderer::ConsoleCharsetImage(), CurrentColor(), Blend(CombinedState(kBlendAlpha)));
}

void String(idRenderSystemLocal * owner, int x, int y, const char * string, const idVec4 & color, bool forceColor, bool big)
{
    const int advance = big ? BIGCHAR_WIDTH : SMALLCHAR_WIDTH;

#if PS2_D3BFG_ASSERTS
    if (string == nullptr) [[unlikely]]
    {
        ps2::FatalError("native UI text is null");
    }

    int bytes = 0;
    while (bytes < MAX_STRING_CHARS && string[bytes] != '\0')
    {
        ++bytes;
    }

    if (bytes == MAX_STRING_CHARS || x < -32768 || x > 32768 || y < -32768 || y > 32768) [[unlikely]]
    {
        ps2::FatalError("native UI text exceeds bounded input profile");
    }

    int glyphs = 0;
    for (int i = 0; i < bytes; ++i)
    {
        if (idStr::IsColor(string + i))
        {
            ++i;
        }
        else
        {
            ++glyphs;
        }
    }

    if (glyphs > (32768 - x) / advance) [[unlikely]]
    {
        ps2::FatalError("native UI text coordinate overflow");
    }
#endif // PS2_D3BFG_ASSERTS

    owner->SetColor(color);
    const auto * cursor = reinterpret_cast<const unsigned char *>(string);
    int pen = x;

    while (*cursor != 0)
    {
        if (idStr::IsColor(reinterpret_cast<const char *>(cursor)))
        {
            if (!forceColor)
            {
                idVec4 next = cursor[1] == C_COLOR_DEFAULT ? color : idStr::ColorForIndex(cursor[1]);
                next[3] = color[3];
                owner->SetColor(next);
            }
            cursor += 2;
            continue;
        }

        Character(pen, y, *cursor, big);
        pen += advance;
        ++cursor;
    }

    owner->SetColor(colorWhite);
}

} // namespace

namespace ps2::ui
{

PS2_COLD_FUNC bool Init()
{
    if (s_initialized || tr.registered || tr.guiModel != nullptr || renderer::ConsoleImagesInitialized()) [[unlikely]]
    {
        FatalError("native UI initialized with existing ownership");
    }

    if (!renderer::IsInitialized() || renderer::FrameStarted())
    {
        return false;
    }

    s_vertices = static_cast<idDrawVert *>(system::heap::TryAlloc(sizeof(idDrawVert) * kMaxVertices, TAG_RENDER, 16));
    s_indexes = static_cast<triIndex_t *>(system::heap::TryAlloc(sizeof(triIndex_t) * kMaxIndexes, TAG_RENDER, 16));
    s_batches = static_cast<Batch *>(system::heap::TryAlloc(sizeof(Batch) * kMaxDraws, TAG_RENDER, 16));
    s_captureTriangles = static_cast<MaskPoint(*)[3]>(system::heap::TryAlloc(sizeof(MaskPoint[3]) * kMaxCaptureTriangles, TAG_RENDER, 16));
    s_captureLines = static_cast<MaskPoint(*)[2]>(system::heap::TryAlloc(sizeof(MaskPoint[2]) * kMaxCaptureLines, TAG_RENDER, 16));

    if (s_vertices == nullptr || s_indexes == nullptr || s_batches == nullptr || s_captureTriangles == nullptr ||
        s_captureLines == nullptr || !renderer::InitConsoleImages())
    {
        FreeGeometry();
        return false;
    }

    s_geometryStats = {};
    tr.registered = true;
    tr.currentGLState = 0;
    tr.currentColorNativeBytesOrder = 0xFFFFFFFFU;
    s_initialized = true;

    Log(LogLevel::Info, "[D3BFG] UI adapters ready virtual=640x480 physical=%dx%d\n", renderer::gs::Width(), renderer::gs::Height());
    return true;
}

PS2_COLD_FUNC void Shutdown()
{
    if (!s_initialized)
    {
        return;
    }

    if (renderer::FrameStarted()) [[unlikely]]
    {
        FatalError("native UI shutdown with an open frame");
    }

    if (s_batchCount != 0 || s_flushing || s_swfDraw || s_captureMask != nullptr || s_maskCount != 0 || s_depthMaskKey != nullptr) [[unlikely]]
    {
        FatalError("native UI shutdown with pending geometry");
    }

    FreeGeometry();
    renderer::ShutdownConsoleImages();
    tr.whiteMaterial = tr.charSetMaterial = nullptr;
    tr.registered = false;
    tr.currentGLState = 0;
    tr.currentColorNativeBytesOrder = 0xFFFFFFFFU;
    s_initialized = false;
}

bool IsInitialized()
{
    return s_initialized;
}

const GeometryStats & GetGeometryStats()
{
    return s_geometryStats;
}

void BeginWorldGui()
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "in-world GUI collection", true);
    if (s_worldGui || s_swfDraw || s_captureMask != nullptr || s_maskCount != 0 || s_depthMaskKey != nullptr) [[unlikely]]
    {
        FatalError("in-world GUI collection inside another 2D scope");
    }
#endif // PS2_D3BFG_ASSERTS

    // The screen's 2D queued so far draws first: the GUI's draws are the world's.
    Flush();
    s_worldGui = true;
}

void EndWorldGui(WorldGuiVisitor visit, void * context, u32 & dropped)
{
    PS2_AssertMsg(s_worldGui && visit != nullptr, "in-world GUI collection not open");

    for (int batchIndex = 0; batchIndex < s_batchCount; ++batchIndex)
    {
        const Batch & batch = s_batches[batchIndex];
        visit(context, { batch.material, s_vertices + batch.firstVertex, s_indexes + batch.firstIndex, batch.vertexCount, batch.indexCount });
    }

    s_vertexCount = s_indexCount = s_batchCount = 0;
    dropped = s_worldGuiDropped;
    s_worldGuiDropped = 0;
    s_worldGui = false;
}

bool WorldGuiOpen()
{
    return s_worldGui;
}

void BeginSwfDraw()
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "native SWF draw scope", true);
    if (s_swfDraw || s_captureMask != nullptr || s_maskCount != 0 || s_depthMaskKey != nullptr) [[unlikely]]
    {
        FatalError("nested native SWF drawing");
    }
#endif // PS2_D3BFG_ASSERTS

    Flush();
    s_savedSwfState = tr.currentGLState;
    s_savedSwfColor = tr.currentColorNativeBytesOrder;
    s_swfDraw = true;
}

void EndSwfDraw()
{
#if PS2_D3BFG_ASSERTS
    if (!s_swfDraw) [[unlikely]]
    {
        FatalError("native SWF draw scope not active");
    }

    if (s_captureMask != nullptr || s_maskCount != 0 || s_depthMaskKey != nullptr) [[unlikely]]
    {
        FatalError("native SWF draw ended with outstanding mask ownership");
    }
#endif // PS2_D3BFG_ASSERTS

    Flush();
    s_swfDraw = false;
    tr.currentGLState = s_savedSwfState;
    tr.currentColorNativeBytesOrder = s_savedSwfColor;
}

void BeginSwfMask(const void * key)
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "native SWF mask capture", true);
    if (!s_swfDraw || s_flushing || s_captureMask != nullptr || key == nullptr || key == s_depthMaskKey) [[unlikely]]
    {
        FatalError("invalid native SWF mask begin");
    }

    for (int i = 0; i < s_maskCount; ++i)
    {
        if (s_maskKeys[i] == key) [[unlikely]]
        {
            FatalError("duplicate native SWF mask key");
        }
    }
#endif // PS2_D3BFG_ASSERTS

    Flush();
    s_maskBuilder.Reset();
    s_captureTriangleCount = s_captureLineCount = 0;
    s_captureOverflow = false;
    s_captureMask = key;
}

void EndSwfMask()
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "native SWF mask completion", true);
    if (!s_swfDraw || s_flushing || s_captureMask == nullptr) [[unlikely]]
    {
        FatalError("native SWF mask capture not active");
    }
#endif // PS2_D3BFG_ASSERTS

    Flush();
    PS2_AssertMsg(s_geometryStats.masks != UINT_MAX && s_geometryStats.depthMasks != UINT_MAX, "native UI geometry counter overflow");

    // The convex CPU bridge keeps exact geometric clipping; outlines and any other fill topology
    // become the one depth mask, whose coverage follows the GS rasterization of the native geometry.
    if (s_captureLineCount == 0 && s_maskCount < kMaxActiveMasks && s_maskBuilder.Finish(s_masks[s_maskCount]))
    {
        s_maskKeys[s_maskCount++] = s_captureMask;
    }
    else
    {
#if PS2_D3BFG_ASSERTS
        if (s_depthMaskKey != nullptr) [[unlikely]]
        {
            renderer::Unavailable("nested native SWF depth masks");
        }
#endif // PS2_D3BFG_ASSERTS

        // A capture past either bound replays only its first triangles and lines.
        PS2_AssertMsg(!s_captureOverflow, "native SWF mask exceeds bounded fill geometry");

        WriteDepthMask();
        s_depthMaskKey = s_captureMask;
        ++s_geometryStats.depthMasks;
    }

    s_captureMask = nullptr;
    ++s_geometryStats.masks;
    s_geometryStats.peakMasks = Max(s_geometryStats.peakMasks, static_cast<u32>(s_maskCount + (s_depthMaskKey != nullptr ? 1 : 0)));
}

void RemoveSwfMask(const void * key)
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "native SWF mask removal", true);
    if (!s_swfDraw || s_flushing || s_captureMask != nullptr || key == nullptr) [[unlikely]]
    {
        FatalError("invalid native SWF mask removal");
    }
#endif // PS2_D3BFG_ASSERTS

    if (key == s_depthMaskKey)
    {
        // Only this mask wrote depth 0, and only inside its bounds: restore 1 there.
        Flush();
        renderer::ClearMask(s_depthBounds[0], s_depthBounds[1], s_depthBounds[2], s_depthBounds[3]);
        s_depthMaskKey = nullptr;
        return;
    }

    int index = 0;
    while (index < s_maskCount && s_maskKeys[index] != key)
    {
        ++index;
    }

    PS2_AssertMsg(index != s_maskCount, "unknown native SWF mask key");

    Flush();
    for (int i = index; i + 1 < s_maskCount; ++i)
    {
        s_masks[i] = s_masks[i + 1];
        s_maskKeys[i] = s_maskKeys[i + 1];
    }

    s_masks[--s_maskCount] = {};
    s_maskKeys[s_maskCount] = nullptr;
}

void ValidateSwfMaskState(int activeMasks, bool capturing)
{
#if PS2_D3BFG_ASSERTS
    const int active = s_maskCount + (s_depthMaskKey != nullptr ? 1 : 0);

    if (!s_swfDraw || s_flushing || capturing != (s_captureMask != nullptr) ||
        activeMasks != (capturing ? 0 : active)) [[unlikely]]
    {
        FatalError("native SWF mask state disagrees with active geometry");
    }
#endif // PS2_D3BFG_ASSERTS

    (void)activeMasks;
    (void)capturing;
}

void BeginGeometryFrame()
{
    if (!s_initialized)
    {
        return;
    }

#if PS2_D3BFG_ASSERTS
    if (s_batchCount != 0 || s_flushing || s_swfDraw || s_captureMask != nullptr || s_maskCount != 0 || s_depthMaskKey != nullptr) [[unlikely]]
    {
        FatalError("native UI geometry crossed a frame boundary");
    }
#endif // PS2_D3BFG_ASSERTS
}

void EndGeometryFrame()
{
#if PS2_D3BFG_ASSERTS
    if (s_initialized && (s_swfDraw || s_captureMask != nullptr || s_maskCount != 0 || s_depthMaskKey != nullptr)) [[unlikely]]
    {
        FatalError("native UI frame ended with outstanding SWF ownership");
    }
#endif // PS2_D3BFG_ASSERTS

    Flush();
}

void DrawImageRect(float x, float y, float width, float height, float s0, float t0, float s1, float t1,
                   const idImage * image, const idMaterial * material)
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "native UI image rectangle", true);
#endif // PS2_D3BFG_ASSERTS

    // A pre-rendered glyph is screen space; an in-world GUI's text waits for the world's fonts.
    if (s_worldGui)
    {
        return;
    }

    const Profile profile = MaterialProfile(material, CurrentColor());
    if (profile.enabled)
    {
        Emit({ x, y, width, height, s0, t0, s1, t1 }, image, profile.tint, profile.blend);
    }
}

void DrawPagedRect(PagedImage & image, float x, float y, float width, float height, float s0, float t0, float s1, float t1)
{
#if PS2_D3BFG_ASSERTS
    Require(&tr, "native UI paged rectangle", true);

    if (s_swfDraw || s_captureMask != nullptr || s_maskCount != 0 || s_depthMaskKey != nullptr || !image.IsOpen()) [[unlikely]]
    {
        FatalError("native UI paged rectangle inside a SWF scope or from a closed image");
    }
#endif // PS2_D3BFG_ASSERTS

    const Vertex corners[] = {
        { x, y, s0, t0, 255, 255, 255, 255 },
        { x + width, y, s1, t0, 255, 255, 255, 255 },
        { x + width, y + height, s1, t1, 255, 255, 255, 255 },
        { x, y + height, s0, t1, 255, 255, 255, 255 }
    };
    const Vertex triangles[][3] = {
        { corners[0], corners[1], corners[2] },
        { corners[0], corners[2], corners[3] }
    };

    // Older collected runs draw first, as for any direct quad.
    Flush();
    const renderer::Shading shading;

    for (const auto & triangle : triangles)
    {
        PS2_AssertMsg(image.ValidateTriangle(triangle), "invalid native UI paged rectangle");

        const u32 before = image.GetStats().triangles;
        const bool drawn = image.DrawTriangle(triangle, shading);
        PS2_AssertMsg(drawn, "native UI paged rectangle failed");
        CountTriangles(image.GetStats().triangles - before);
    }
}

idDrawVert * AllocTrisForImage(int vertices, const u16 * indexes, int indexCount, const idImage * image, renderer::gs::BlendMode blend)
{
    PS2_AssertMsg(!s_worldGui, "a screen image drawn inside an in-world GUI");
    return Allocate(vertices, indexes, indexCount, { image, blend, { 255, 255, 255, 255 }, true, true });
}

void DrawIndexed(const idDrawVert * vertices, int vertexCount, const u16 * indexes, int indexCount,
                 const idImage * image, renderer::gs::BlendMode blend)
{
#if PS2_D3BFG_ASSERTS
    if (vertices == nullptr) [[unlikely]]
    {
        FatalError("native UI indexed vertices are null");
    }
#endif // PS2_D3BFG_ASSERTS

    idDrawVert * const output = AllocTrisForImage(vertexCount, indexes, indexCount, image, blend);
    memmove(static_cast<void *>(output), vertices, static_cast<size_t>(vertexCount) * sizeof(*vertices));
}

void Flush()
{
    // An in-world GUI's draws stay collected until EndWorldGui.
    if (!s_initialized || s_flushing || s_batchCount == 0 || s_worldGui)
    {
        return;
    }

#if PS2_D3BFG_ASSERTS
    Require(&tr, "native UI geometry flush", true);
    PS2_Assert(s_vertexCount > 0 && s_indexCount > 0);
    if (s_geometryStats.flushes == UINT_MAX) [[unlikely]]
    {
        FatalError("native UI geometry counter overflow");
    }
#endif // PS2_D3BFG_ASSERTS

    ++s_geometryStats.flushes;
    if (s_captureMask != nullptr)
    {
        // Mask fills and outlines are coverage, independent of UV/color or existing parent clips.
        for (int batchIndex = 0; batchIndex < s_batchCount; ++batchIndex)
        {
            const Batch & batch = s_batches[batchIndex];
            if (!batch.profile.enabled)
            {
                continue;
            }

            for (int first = 0; first < batch.indexCount; first += 3)
            {
                MaskPoint points[3];
                for (int corner = 0; corner < 3; ++corner)
                {
                    const int index = s_indexes[batch.firstIndex + first + corner];
                    const auto & position = s_vertices[batch.firstVertex + index].xyz;

                    #if PS2_D3BFG_ASSERTS
                    if (!PortableFloat(position.x) || !PortableFloat(position.y) || !PortableFloat(position.z) || position.z != 0.0f) [[unlikely]]
                    {
                        FatalError("native SWF mask vertex requires zero depth");
                    }
                    #endif // PS2_D3BFG_ASSERTS

                    points[corner] = { position.x, position.y };
                }

                // A line-mode triangle covers its edges; the convex bridge takes fills only.
                if (batch.profile.lines)
                {
                    for (int edge = 0; edge < 3; ++edge)
                    {
                        const MaskPoint from = points[edge];
                        const MaskPoint to = points[(edge + 1) % 3];

                        if (from.x == to.x && from.y == to.y)
                        {
                            continue;
                        }

                        if (s_captureLineCount == kMaxCaptureLines) [[unlikely]]
                        {
                            s_captureOverflow = true;
                            continue;
                        }

                        s_captureLines[s_captureLineCount][0] = from;
                        s_captureLines[s_captureLineCount++][1] = to;
                    }

                    continue;
                }

                // A rejected convex capture stays rejected; the depth mask still needs the triangle.
                (void)s_maskBuilder.AddTriangle(points);

                if (s_captureTriangleCount == kMaxCaptureTriangles)
                {
                    s_captureOverflow = true;
                    continue;
                }

                for (int corner = 0; corner < 3; ++corner)
                {
                    s_captureTriangles[s_captureTriangleCount][corner] = points[corner];
                }

                ++s_captureTriangleCount;
            }
        }

        s_vertexCount = s_indexCount = s_batchCount = 0;
        return;
    }

    const auto Visit = [](const Batch & batch, int first, bool emit)
    {
        DecodedVertex decoded[3];
        for (int corner = 0; corner < 3; ++corner)
        {
            const int index = s_indexes[batch.firstIndex + first + corner];
            decoded[corner] = DecodeVertex(s_vertices[batch.firstVertex + index], batch.profile);
        }

        if (batch.profile.lines)
        {
            // Native line mode draws all three edges, as GL does: an outline segment arrives as
            // (a, a, b) and draws a to b in both directions, while its zero-length edge draws nothing.
            for (int edge = 0; edge < 3; ++edge)
            {
                const DecodedVertex ends[2] = { decoded[edge], decoded[(edge + 1) % 3] };

                if (ends[0].vertex.x == ends[1].vertex.x && ends[0].vertex.y == ends[1].vertex.y)
                {
                    continue;
                }

                const Vertex segment[2] = { ends[0].vertex, ends[1].vertex };
                Line(segment, MakeShading(ends, batch.profile.blend), emit);
            }

            return;
        }

        const Vertex input[3] = { decoded[0].vertex, decoded[1].vertex, decoded[2].vertex };
        Triangle(input, batch.profile.image, MakeShading(decoded, batch.profile.blend), emit);
    };

#if PS2_D3BFG_ASSERTS
    // Preflight the complete collection, including clipped-away inputs, before any GS emission.
    for (int batchIndex = 0; batchIndex < s_batchCount; ++batchIndex)
    {
        const Batch & batch = s_batches[batchIndex];
        renderer::ValidateUiImage(batch.profile.image);
        for (int index = 0; index < batch.indexCount; index += 3)
        {
            Visit(batch, index, false);
        }
    }
#endif // PS2_D3BFG_ASSERTS

    s_flushing = true;
    for (int batchIndex = 0; batchIndex < s_batchCount; ++batchIndex)
    {
        const Batch & batch = s_batches[batchIndex];
        if (!batch.profile.enabled)
        {
            continue;
        }

        for (int index = 0; index < batch.indexCount; index += 3)
        {
            Visit(batch, index, true);
        }
    }

    s_vertexCount = s_indexCount = s_batchCount = 0;
    s_flushing = false;
}

} // namespace ps2::ui

int idRenderSystemLocal::GetWidth() const
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::GetWidth");
#endif // PS2_D3BFG_ASSERTS

    return ps2::renderer::gs::Width();
}

int idRenderSystemLocal::GetHeight() const
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::GetHeight");
#endif // PS2_D3BFG_ASSERTS

    return ps2::renderer::gs::Height();
}

float idRenderSystemLocal::GetPixelAspect() const
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::GetPixelAspect");
#endif // PS2_D3BFG_ASSERTS

    return 4.0f * static_cast<float>(ps2::renderer::gs::Height()) / (3.0f * static_cast<float>(ps2::renderer::gs::Width()));
}

void idRenderSystemLocal::SetColor(const idVec4 & color)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::SetColor");
#endif // PS2_D3BFG_ASSERTS

    const uint32 packed = static_cast<uint32>(ByteColor(color[0])) | (static_cast<uint32>(ByteColor(color[1])) << 8) |
                          (static_cast<uint32>(ByteColor(color[2])) << 16) | (static_cast<uint32>(ByteColor(color[3])) << 24);
    currentColorNativeBytesOrder = packed;
}

uint32 idRenderSystemLocal::GetColor()
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::GetColor");
#endif // PS2_D3BFG_ASSERTS

    return currentColorNativeBytesOrder;
}

void idRenderSystemLocal::SetGLState(uint64 state)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::SetGLState");
#endif // PS2_D3BFG_ASSERTS

    (void)Blend(state);
    currentGLState = state;
}

void idRenderSystemLocal::DrawFilled(const idVec4 & color, float x, float y, float width, float height)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawFilled", true);
#endif // PS2_D3BFG_ASSERTS

    SetColor(color);

    // The world's textures have no console white: an in-world GUI fills through its own materials.
    if (s_worldGui)
    {
        return;
    }

    Emit({ x, y, width, height, 0.0f, 0.0f, 1.0f, 1.0f }, ps2::renderer::ConsoleWhiteImage(), CurrentColor(), Blend(CombinedState(kBlendAlpha)));
}

void idRenderSystemLocal::DrawStretchPic(float x, float y, float width, float height,
                                         float s0, float t0, float s1, float t1, const idMaterial * material)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawStretchPic", true);
#endif // PS2_D3BFG_ASSERTS

    // id's corners and indexes (RenderSystem.cpp's quadPicIndexes).
    if (s_worldGui)
    {
        static constexpr triIndex_t kQuadIndexes[] = { 3, 0, 2, 2, 0, 1 };
        const idVec4 corners[] = { idVec4(x, y, s0, t0), idVec4(x + width, y, s1, t0), idVec4(x + width, y + height, s1, t1), idVec4(x, y + height, s0, t1) };
        const idVec4 * const pointers[] = { &corners[0], &corners[1], &corners[2], &corners[3] };

        if (material != nullptr)
        {
            WorldGuiCorners(pointers, 4, kQuadIndexes, 6, material);
        }

        return;
    }

    const Profile profile = MaterialProfile(material, CurrentColor());
    if (!profile.enabled)
    {
        return;
    }

    Emit({ x, y, width, height, s0, t0, s1, t1 }, profile.image, profile.tint, profile.blend);
}

void idRenderSystemLocal::DrawStretchPic(const idVec4 & tl, const idVec4 & trCorner, const idVec4 & br, const idVec4 & bl, const idMaterial * material)
{
    const idVec4 * const corners[] = { &tl, &trCorner, &br, &bl };

    if (s_worldGui)
    {
        static constexpr triIndex_t kWorldQuadIndexes[] = { 3, 0, 2, 2, 0, 1 };

        if (material != nullptr)
        {
            WorldGuiCorners(corners, 4, kWorldQuadIndexes, 6, material);
        }

        return;
    }

#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawStretchPic", true);
    for (const auto * corner : corners)
    {
        for (int i = 0; i < 4; ++i)
        {
            if (!PortableFloat((*corner)[i]) || (*corner)[i] < -32768.0f || (*corner)[i] > 32768.0f) [[unlikely]]
            {
                ps2::FatalError("invalid native UI quad coordinate");
            }
        }
    }
#endif // PS2_D3BFG_ASSERTS

    if (tl.y == trCorner.y && bl.y == br.y && tl.x == bl.x && trCorner.x == br.x &&
        tl.z == bl.z && trCorner.z == br.z && tl.w == trCorner.w && bl.w == br.w &&
        trCorner.x >= tl.x && bl.y >= tl.y && trCorner.x - tl.x <= 32768.0f && bl.y - tl.y <= 32768.0f &&
        br.z >= tl.z && br.w >= tl.w)
    {
        DrawStretchPic(tl.x, tl.y, trCorner.x - tl.x, bl.y - tl.y, tl.z, tl.w, br.z, br.w, material);
        return;
    }

    static constexpr triIndex_t kQuadIndexes[] = { 0, 1, 2, 0, 2, 3 };
    const Profile profile = MaterialProfile(material, CurrentColor());

#if PS2_D3BFG_ASSERTS
    const bool paged = ps2::renderer::UiPageImage(profile.image) != nullptr;

    for (const auto * corner : corners)
    {
        if (!paged && (corner->z < 0.0f || corner->w < 0.0f ||
                       corner->z > 1023.0f / static_cast<float>(profile.image->GetUploadWidth()) ||
                       corner->w > 1023.0f / static_cast<float>(profile.image->GetUploadHeight()))) [[unlikely]]
        {
            ps2::FatalError("invalid native UI triangle or UV");
        }
    }
#endif // PS2_D3BFG_ASSERTS

    idDrawVert * const vertices = Allocate(4, kQuadIndexes, 6, profile);
    for (int corner = 0; corner < 4; ++corner)
    {
        vertices[corner].Clear();
        vertices[corner].xyz.Set((*corners[corner])[0], (*corners[corner])[1], 0.0f);
        vertices[corner].SetTexCoord((*corners[corner])[2], (*corners[corner])[3]);
        vertices[corner].SetNativeOrderColor(0xFFFFFFFFU);
        vertices[corner].ClearColor2();
    }
}

idDrawVert * idRenderSystemLocal::AllocTris(int vertices, const triIndex_t * indexes, int count,
                                            const idMaterial * material, stereoDepthType_t stereo)
{
    (void)stereo;

#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::AllocTris", true);
    // Native GUI surfaces sort by stereo depth only with stereoscopic rendering on; mono ignores it.
    if (stereo != STEREO_DEPTH_TYPE_NONE && stereo != STEREO_DEPTH_TYPE_NEAR &&
        stereo != STEREO_DEPTH_TYPE_MID  && stereo != STEREO_DEPTH_TYPE_FAR) [[unlikely]]
    {
        ps2::FatalError("invalid native UI stereo depth");
    }
#endif // PS2_D3BFG_ASSERTS

    // Native SWF shapes can hold empty fill records; their callers skip a null span.
    if (material == nullptr || (vertices == 0 && count == 0))
    {
        return nullptr;
    }

    if (s_worldGui)
    {
        return AllocateWorldGui(vertices, indexes, count, material);
    }

    return Allocate(vertices, indexes, count, MaterialProfile(material, { 255, 255, 255, 255 }));
}

void idRenderSystemLocal::DrawStretchTri(const idVec2 & p1, const idVec2 & p2, const idVec2 & p3,
                                         const idVec2 & t1, const idVec2 & t2, const idVec2 & t3, const idMaterial * material)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawStretchTri", true);
#endif // PS2_D3BFG_ASSERTS

    if (material == nullptr)
    {
        return;
    }

    static constexpr triIndex_t kIndexes[] = { 1, 0, 2 };
    const idVec2 positions[] = { p1, p2, p3 };
    const idVec2 coords[] = { t1, t2, t3 };

    if (s_worldGui)
    {
        const idVec4 corners[] = { idVec4(p1.x, p1.y, t1.x, t1.y), idVec4(p2.x, p2.y, t2.x, t2.y), idVec4(p3.x, p3.y, t3.x, t3.y) };
        const idVec4 * const pointers[] = { &corners[0], &corners[1], &corners[2] };
        WorldGuiCorners(pointers, 3, kIndexes, 3, material);
        return;
    }

    const Profile profile = MaterialProfile(material, CurrentColor());

#if PS2_D3BFG_ASSERTS
    ps2::ui::Vertex input[3];
    for (int corner = 0; corner < 3; ++corner)
    {
        input[corner] = { positions[corner].x, positions[corner].y, coords[corner].x, coords[corner].y, 255, 255, 255, 255 };
    }

    ps2::ui::FixedTriangle output[ps2::ui::kMaxClippedTriangles];
    int count = 0;
    auto * const pages = ps2::renderer::UiPageImage(profile.image);

    if (pages != nullptr ? !pages->ValidateTriangle(input)
                         : ps2::ui::MapTriangle(input, { ps2::renderer::gs::Width(), ps2::renderer::gs::Height() }, profile.image->GetUploadWidth(),
                                                profile.image->GetUploadHeight(), output, count) == ps2::ui::Result::Invalid) [[unlikely]]
    {
        ps2::FatalError("invalid native UI triangle or UV");
    }
#endif // PS2_D3BFG_ASSERTS

    idDrawVert * const vertices = Allocate(3, kIndexes, 3, profile);
    for (int corner = 0; corner < 3; ++corner)
    {
        vertices[corner].Clear();
        vertices[corner].xyz.Set(positions[corner].x, positions[corner].y, 0.0f);
        vertices[corner].SetTexCoord(coords[corner]);
        vertices[corner].SetNativeOrderColor(0xFFFFFFFFU);
        vertices[corner].ClearColor2();
    }
}

void idRenderSystemLocal::DrawSmallChar(int x, int y, int ch)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawSmallChar", true);
#endif // PS2_D3BFG_ASSERTS

    Character(x, y, ch, false);
}

void idRenderSystemLocal::DrawBigChar(int x, int y, int ch)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawBigChar", true);
#endif // PS2_D3BFG_ASSERTS

    Character(x, y, ch, true);
}

void idRenderSystemLocal::DrawSmallStringExt(int x, int y, const char * text, const idVec4 & color, bool forceColor)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawSmallStringExt", true);
#endif // PS2_D3BFG_ASSERTS

    String(this, x, y, text, color, forceColor, false);
}

void idRenderSystemLocal::DrawBigStringExt(int x, int y, const char * text, const idVec4 & color, bool forceColor)
{
#if PS2_D3BFG_ASSERTS
    Require(this, "idRenderSystemLocal::DrawBigStringExt", true);
#endif // PS2_D3BFG_ASSERTS

    String(this, x, y, text, color, forceColor, true);
}

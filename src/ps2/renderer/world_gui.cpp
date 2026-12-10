// ================================================================================================
// File: world_gui.cpp
// Brief: The in-world GUIs (RENDERING_TODO R7): which game entities' GUIs the cooked world places
// (BindEntity), and each pass's GUIs. A GUI in view redraws into the 2D collector (ui::BeginWorldGui)
// and its triangles become world batch packets of their own, in the cooked packets' format: a run of
// draws of one material once a pass of it, id's vertex colours times the pass's colour. The world
// program draws them after the glows under the GUI's matrix (world.cpp), as it draws a moved entity.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/math/math.h"
#include "ps2/renderer/gs.h"
#include "ps2/renderer/render_system.h"
#include "ps2/renderer/vif.h"
#include "ps2/renderer/world.h"
#include "ps2/renderer/world_textures.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"
#include "ps2/ui/draw.h"

#include <kernel.h>

#include <idlib/precompiled.h>
#include <renderer/tr_local.h>
#include <renderer/RenderWorld_local.h>
#include <ui/UserInterface.h>

#include <algorithm>
#include <cstring>

namespace ps2::renderer::world
{
namespace
{

// How far a GUI still draws (world units from the eye to its centre), and how many GUIs in reach a
// view weighs before drawing the nearest kMaxGuiViews.
static constexpr float kMaxGuiDistance = 1024.0f;
static constexpr u32 kMaxGuiCandidates = 32;

// A GUI's text whose glyphs would be shorter than this on screen (GS pixels) is left out: it cannot
// be read, and a wall of screens would spend the packets on it.
static constexpr float kMinTextPixels = 3.0f;

// A GUI batch: at most this many vertices and stream entries (2 header qwords, the entries four a
// qword and kVertexQwords a vertex fit the input half's kBatchQwords).
static constexpr u32 kBatchVertices = 64;
static constexpr u32 kBatchEntries = 96;
static_assert(2U + kBatchEntries / 4U + kVertexQwords * kBatchVertices <= kBatchQwords, "a GUI batch overflows the input half");

// A full batch's packet: STCYCL and the header's unpack with its 8 words, the entries' unpack, STCYCL,
// three vertex unpacks (V4-16, V4-16, V4-8) with their words, ITOP, and the padding to a qword.
static constexpr u32 kMaxPacketWords = 10U + 1U + kBatchEntries / 2U + 2U + 2U * kBatchVertices + 1U + 2U * kBatchVertices + 1U +
                                       kBatchVertices + 1U + 3U;
static constexpr u32 kMaxPacketBytes = 4U * kMaxPacketWords;

// GUI positions in 1/16 units and UVs in 1/2048 (s16: UVs reach +-16); a batch whose UVs reach
// further (a texture matrix's scale) takes coarser units, as many as fit.
static constexpr float kPositionUnits = 16.0f;
static constexpr float kUvUnits = 2048.0f;
static constexpr float kMaxUnitsValue = 32767.0f;

static constexpr u16 kNoMaterial = 0xFFFFU;

// The batch the packer is filling: its vertices and stream entries, staged until it closes.
struct Packer
{
    GameGuis * guis;
    Textures * textures;
    const Sections * sections;
    float time;
    // The GUI-space height under which the GUI's text is left out (kMinTextPixels on screen).
    float minTextHeight;
    u8 view;
    // The open run's material and pass (kNoMaterial: none), and whether the next draw of that
    // material may join it: its material draws one pass.
    u16 material;
    u8 pass;
    bool joinable;
    bool first;
    bool full;
    // The open run's texture matrix (its pass's, at this frame's time), when it has one.
    bool transformed;
    float matrix[6];
    u32 color[4];
    u32 vertexCount;
    u32 entryCount;
    s16 positions[kBatchVertices][2];
    float uvs[kBatchVertices][2];
    u8 colors[kBatchVertices][4];
    u16 entries[kBatchEntries]; // a vertex index, kEntryAdc on the two that open a triangle
};

static Packer s_packer;

s16 ToS16(float value)
{
    const float rounded = value + (value >= 0.0f ? 0.5f : -0.5f);
    return static_cast<s16>(rounded >= 32767.0f ? 32767.0f : rounded <= -32767.0f ? -32767.0f : rounded);
}

// Writes the open batch's packet into the frame's packet buffer and lists it in the pass's draws. The
// packet is the cooked one's (assets/world.cpp): the header (position offset, entry qwords, position
// scale, UV scale and offset), the entries (each its vertex's qword offset in the input half), then
// the vertices' positions, UVs and colours, and ITOP their count.
void CloseBatch(Packer & packer)
{
    if (packer.entryCount == 0)
    {
        packer.vertexCount = 0;
        return;
    }

    GameGuis & guis = *packer.guis;

    if (guis.drawCount == kMaxGuiDraws || guis.packetBytes + kMaxPacketBytes > kGuiPacketBytes)
    {
        ++guis.dropped;
        packer.full = true;
        packer.vertexCount = packer.entryCount = 0;
        return;
    }

    u32 * const start = static_cast<u32 *>(static_cast<void *>(guis.packets + guis.packetContext * kGuiPacketBytes + guis.packetBytes));
    u32 * words = start;
    const u32 count = packer.vertexCount;
    const u32 indexQwords = (packer.entryCount + 3U) / 4U;
    const u32 vertexBase = 2U + indexQwords;
    float uvReach = 0.0f;

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        uvReach = math::Maxf(uvReach, math::Maxf(math::Fabsf(packer.uvs[vertex][0]), math::Fabsf(packer.uvs[vertex][1])));
    }

    const float uvUnits = uvReach * kUvUnits > kMaxUnitsValue ? kMaxUnitsValue / uvReach : kUvUnits;
    const auto Float = [](float value)
    {
        u32 bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    };

    *words++ = dma::VifStcycl(1U, 1U);
    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_32, 2U, 0U, true, false);
    *words++ = 0;
    *words++ = 0;
    *words++ = 0;
    *words++ = indexQwords;
    *words++ = Float(1.0f / kPositionUnits);
    *words++ = Float(1.0f / uvUnits);
    *words++ = 0;
    *words++ = 0;

    // Padding repeats the first vertex with ADC, which draws nothing.
    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, indexQwords, 2U, true, true);

    for (u32 entry = 0; entry < indexQwords * 4U; entry += 2U)
    {
        u32 pair = 0;

        for (u32 lane = 0; lane < 2U; ++lane)
        {
            const u32 value = entry + lane < packer.entryCount ? packer.entries[entry + lane] : kEntryAdc;
            const u32 offset = vertexBase + kVertexQwords * (value & ~kEntryAdc);
            pair |= ((offset | (value & kEntryAdc)) & 0xFFFFU) << (16U * lane);
        }

        *words++ = pair;
    }

    *words++ = dma::VifStcycl(kVertexQwords, 1U);
    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, count, vertexBase, true, false);

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        *words++ = static_cast<u16>(packer.positions[vertex][0]) | (static_cast<u32>(static_cast<u16>(packer.positions[vertex][1])) << 16);
        *words++ = 0;
    }

    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_16, count, vertexBase + 1U, true, false);

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        const s16 s = ToS16(packer.uvs[vertex][0] * uvUnits);
        const s16 t = ToS16(packer.uvs[vertex][1] * uvUnits);
        *words++ = static_cast<u16>(s) | (static_cast<u32>(static_cast<u16>(t)) << 16);
        *words++ = 0;
    }

    *words++ = dma::VifUnpack(dma::UnpackFormat::V4_8, count, vertexBase + 2U, true, true);

    for (u32 vertex = 0; vertex < count; ++vertex)
    {
        const u8 * const color = packer.colors[vertex];
        *words++ = color[0] | (static_cast<u32>(color[1]) << 8) | (static_cast<u32>(color[2]) << 16) | (static_cast<u32>(color[3]) << 24);
    }

    *words++ = dma::VifItop(count);

    while (((words - start) & 3) != 0)
    {
        *words++ = dma::kVifNop;
    }

    const u32 qwords = static_cast<u32>(words - start) / 4U;
    guis.draws[guis.drawCount++] = { start, static_cast<u16>(qwords), packer.material, packer.view, packer.pass, packer.first };
    guis.packetBytes += qwords * 16U;
    packer.first = false;
    packer.vertexCount = packer.entryCount = 0;
}

// Ends the open run: its last batch goes out, and the next draw opens a run of its own.
void CloseRun(Packer & packer)
{
    CloseBatch(packer);
    packer.material = kNoMaterial;
}

// Opens a run of 'pass' of 'material' with the pass's colour and texture matrix (null: none), unless
// the open one is the same.
void OpenRun(Packer & packer, u16 material, u8 pass, const u32 (&color)[4], const float * matrix, bool joinable)
{
    if (packer.material == material && packer.pass == pass && packer.joinable && joinable)
    {
        return;
    }

    CloseRun(packer);
    packer.material = material;
    packer.pass = pass;
    packer.joinable = joinable;
    packer.first = true;

    for (u32 channel = 0; channel < 4; ++channel)
    {
        packer.color[channel] = color[channel];
    }

    packer.transformed = matrix != nullptr;

    for (u32 entry = 0; packer.transformed && entry < 6; ++entry)
    {
        packer.matrix[entry] = matrix[entry];
    }
}

// Adds a draw's triangles to the open run: id's vertex colours (255 = 1.0) times the pass's (0x80 =
// 1.0). A draw of up to a batch's vertices (the collector merges a string's glyphs that far) shares
// them between its triangles.
void AddTriangles(Packer & packer, const ui::WorldGuiDraw & draw)
{
    static constexpr u32 kShared = kBatchVertices;
    static_assert(ui::kWorldGuiMergeVertices <= static_cast<int>(kShared), "merged GUI draws would not share their vertices");
    u8 batchIndex[kShared];
    const bool share = draw.vertexCount <= static_cast<int>(kShared);
    std::fill_n(batchIndex, kShared, static_cast<u8>(0xFF));

    for (int first = 0; first + 2 < draw.indexCount && !packer.full; first += 3)
    {
        u32 needed = 0;

        for (int corner = 0; corner < 3; ++corner)
        {
            const u32 index = draw.indexes[first + corner];
            needed += !share || batchIndex[index] == 0xFF ? 1U : 0U;
        }

        if (packer.vertexCount + needed > kBatchVertices || packer.entryCount + 3U > kBatchEntries)
        {
            CloseBatch(packer);
            std::fill_n(batchIndex, kShared, static_cast<u8>(0xFF));

            if (packer.full)
            {
                return;
            }
        }

        for (int corner = 0; corner < 3; ++corner)
        {
            const u32 index = draw.indexes[first + corner];
            u32 local = share ? batchIndex[index] : 0xFFU;

            if (local == 0xFFU)
            {
                local = packer.vertexCount++;
                const idDrawVert & vertex = draw.vertices[index];
                const idVec2 st = vertex.GetTexCoord();
                packer.positions[local][0] = ToS16(vertex.xyz.x * kPositionUnits);
                packer.positions[local][1] = ToS16(vertex.xyz.y * kPositionUnits);
                const float * const m = packer.matrix;
                packer.uvs[local][0] = packer.transformed ? m[0] * st.x + m[1] * st.y + m[2] : st.x;
                packer.uvs[local][1] = packer.transformed ? m[3] * st.x + m[4] * st.y + m[5] : st.y;

                for (u32 channel = 0; channel < 4; ++channel)
                {
                    const u32 value = (static_cast<u32>(vertex.color[channel]) * packer.color[channel] + 127U) / 255U;
                    packer.colors[local][channel] = static_cast<u8>(value > 255U ? 255U : value);
                }

                if (share)
                {
                    batchIndex[index] = static_cast<u8>(local);
                }
            }

            packer.entries[packer.entryCount++] = static_cast<u16>(local | (corner < 2 ? kEntryAdc : 0U));
        }
    }
}

// The world material an idMaterial is (by name, lowercase in the D3WD), kNoMaterial for none.
u16 FindMaterial(GameGuis & guis, const Sections & sections, const idMaterial * material)
{
    const u32 hash = (static_cast<u32>(reinterpret_cast<uiptr>(material)) >> 4) % kGuiMaterialCache;

    if (guis.cachedMaterials[hash] == material)
    {
        return guis.cachedIndices[hash];
    }

    const char * const name = material->GetName();
    u32 low = 0;
    u32 high = sections.materialCount;
    u16 found = kNoMaterial;

    while (low < high)
    {
        const u32 middle = (low + high) / 2U;
        const u16 index = guis.materials[middle];
        const int order = idStr::Icmp(sections.strings + sections.materials[index].nameOffset, name);

        if (order == 0)
        {
            found = index;
            break;
        }

        if (order < 0)
        {
            low = middle + 1U;
        }
        else
        {
            high = middle;
        }
    }

    guis.cachedMaterials[hash] = material;
    guis.cachedIndices[hash] = found;
    return found;
}

// A recorded 2D draw of the GUI being redrawn: its material's passes, each a run (a material of one
// pass continues the open run of it).
void PackDraw(void * context, const ui::WorldGuiDraw & draw)
{
    Packer & packer = *static_cast<Packer *>(context);
    GameGuis & guis = *packer.guis;

    if (packer.full || draw.material == nullptr)
    {
        return;
    }

    // A font's glyphs too small to read on screen: their GUI-space height against the GUI's.
    if (idStr::Cmpn(draw.material->GetName(), "newfonts/", 9) == 0)
    {
        float top = draw.vertices[0].xyz.y;
        float bottom = top;

        for (int index = 1; index < draw.vertexCount; ++index)
        {
            top = draw.vertices[index].xyz.y < top ? draw.vertices[index].xyz.y : top;
            bottom = draw.vertices[index].xyz.y > bottom ? draw.vertices[index].xyz.y : bottom;
        }

        if (bottom - top < packer.minTextHeight)
        {
            ++guis.textSkipped;
            return;
        }
    }

    const Sections & sections = *packer.sections;
    const u16 material = FindMaterial(guis, sections, draw.material);

    if (material == kNoMaterial)
    {
        return;
    }

    static constexpr u32 kWhite[4] = { 0x80U, 0x80U, 0x80U, 0x80U };
    const bool base = HasBasePass(packer.textures, material);
    const u32 passes = PassCount(packer.textures, material);
    const bool joinable = (base ? 1U : 0U) + passes == 1U;

    if (base)
    {
        OpenRun(packer, material, kGuiBasePass, kWhite, nullptr, joinable);
        AddTriangles(packer, draw);
    }

    for (u32 pass = 0; pass < passes && !packer.full; ++pass)
    {
        u32 color[4] = {};

        if (!PassColorAt(packer.textures, material, pass, packer.time, color))
        {
            continue;
        }

        // A matrix's offset loses its whole periods (the textures repeat), so a scroll stays small.
        float matrix[6];
        const bool transformed = PassMatrixAt(packer.textures, material, pass, packer.time, matrix);

        if (transformed)
        {
            matrix[2] -= math::Floorf(matrix[2]);
            matrix[5] -= math::Floorf(matrix[5]);
        }

        OpenRun(packer, material, static_cast<u8>(pass), color, transformed ? matrix : nullptr, joinable);
        AddTriangles(packer, draw);
    }
}

PS2_COLD_FUNC GameGuis * CreateGameGuis(const Level & level)
{
    const Sections & sections = level.sections;
    const u32 guiCount = sections.guiCount;
    const u32 materialCount = sections.materialCount;

    // One block, which Unload frees whole: the record, the packets (64-byte aligned), the transforms,
    // the draws, the bindings and the two sorted tables.
    const u32 headBytes = (static_cast<u32>(sizeof(GameGuis)) + 63U) & ~63U;
    const u32 packetsBytes = 2U * kGuiPacketBytes;
    const u32 transformsBytes = static_cast<u32>(sizeof(math::Mat4)) * kMaxGuiViews;
    const u32 drawsBytes = (static_cast<u32>(sizeof(GuiDraw)) * kMaxGuiDraws + 15U) & ~15U;
    const u32 bindingsBytes = static_cast<u32>(sizeof(GuiBinding)) * guiCount;
    const u32 tablesBytes = static_cast<u32>(sizeof(u16)) * (guiCount + materialCount);
    u8 * const block = static_cast<u8 *>(
        system::heap::TryAlloc(headBytes + packetsBytes + transformsBytes + drawsBytes + bindingsBytes + tablesBytes, TAG_RENDER, 64));

    if (block == nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "in-world GUIs left out: no memory for their tables and packets\n");
        return nullptr;
    }

    auto * const guis = static_cast<GameGuis *>(static_cast<void *>(block));
    std::memset(static_cast<void *>(guis), 0, sizeof(GameGuis));
    u8 * cursor = block + headBytes;
    guis->packets = cursor;
    cursor += packetsBytes;
    guis->transforms = static_cast<math::Mat4 *>(static_cast<void *>(cursor));
    cursor += transformsBytes;
    guis->draws = static_cast<GuiDraw *>(static_cast<void *>(cursor));
    cursor += drawsBytes;
    guis->bindings = static_cast<GuiBinding *>(static_cast<void *>(cursor));
    cursor += bindingsBytes;
    guis->byName = static_cast<u16 *>(static_cast<void *>(cursor));
    guis->materials = guis->byName + guiCount;
    guis->packetFrame = ~0U;

    for (u32 index = 0; index < guiCount; ++index)
    {
        guis->byName[index] = static_cast<u16>(index);
    }

    for (u32 index = 0; index < materialCount; ++index)
    {
        guis->materials[index] = static_cast<u16>(index);
    }

    std::sort(guis->byName, guis->byName + guiCount, [&sections](u16 a, u16 b)
              {
                  return idStr::Icmp(sections.guiNames + sections.guis[a].nameOffset, sections.guiNames + sections.guis[b].nameOffset) < 0;
              });

    std::sort(guis->materials, guis->materials + materialCount, [&sections](u16 a, u16 b)
              {
                  return idStr::Icmp(sections.strings + sections.materials[a].nameOffset, sections.strings + sections.materials[b].nameOffset) < 0;
              });

    Log(LogLevel::Info, "[D3BFG] world guis: records=%u materials=%u packets=%u\n", guiCount, materialCount, packetsBytes);
    return guis;
}

// The bound entity 'entityNumber''s binding, or null.
const GuiBinding * FindBinding(const GameGuis & guis, int entityNumber)
{
    const GuiBinding * const begin = guis.bindings;
    const GuiBinding * const end = begin + guis.bindingCount;
    const GuiBinding * const found =
        std::lower_bound(begin, end, entityNumber, [](const GuiBinding & binding, int number) { return binding.entity < number; });
    return found != end && found->entity == entityNumber ? found : nullptr;
}

// Whether a GUI rectangle (its corners) lies wholly outside one side of the guard band, or behind the eye.
bool Outside(const math::Mat4 & viewProjection, const idVec3 (&corners)[4])
{
    const float bandX = static_cast<float>(gs::Width()) / 4096.0f;
    const float bandY = static_cast<float>(gs::Height()) / 4096.0f;
    u32 all = 0x1FU;

    for (const idVec3 & corner : corners)
    {
        float clip[4];

        for (int column = 0; column < 4; ++column)
        {
            clip[column] = corner.x * viewProjection.m[0][column] + corner.y * viewProjection.m[1][column] + corner.z * viewProjection.m[2][column] +
                           viewProjection.m[3][column];
        }

        const u32 outside = (clip[0] > bandX * clip[3] ? 1U : 0U) | (clip[0] < -bandX * clip[3] ? 2U : 0U) | (clip[1] > bandY * clip[3] ? 4U : 0U) |
                            (clip[1] < -bandY * clip[3] ? 8U : 0U) | (clip[3] <= 0.0f ? 16U : 0U);
        all &= outside;
    }

    return all != 0;
}

} // namespace

PS2_COLD_FUNC void BindEntityGuis(Level & level, int entityNumber, const char * name)
{
    const Sections & sections = level.sections;

    if (sections.guiCount == 0 || entityNumber < 0 || entityNumber >= static_cast<int>(kMaxGameEntities))
    {
        return;
    }

    if (level.guis == nullptr)
    {
        level.guis = CreateGameGuis(level);

        if (level.guis == nullptr)
        {
            return;
        }
    }

    GameGuis & guis = *level.guis;

    // The records named 'name': a range of the sorted ones.
    u32 first = 0;
    u32 count = 0;

    if (name != nullptr && name[0] != '\0')
    {
        const u16 * const begin = guis.byName;
        const u16 * const end = guis.byName + sections.guiCount;
        const auto Less = [&sections](u16 record, const char * key) { return idStr::Icmp(sections.guiNames + sections.guis[record].nameOffset, key) < 0; };
        const u16 * const low = std::lower_bound(begin, end, name, Less);
        const u16 * high = low;

        while (high != end && idStr::Icmp(sections.guiNames + sections.guis[*high].nameOffset, name) == 0)
        {
            ++high;
        }

        first = static_cast<u32>(low - begin);
        count = static_cast<u32>(high - low);
    }

    // The bindings stay sorted by entity number.
    GuiBinding * const end = guis.bindings + guis.bindingCount;
    GuiBinding * const at =
        std::lower_bound(guis.bindings, end, entityNumber, [](const GuiBinding & binding, int number) { return binding.entity < number; });
    const bool bound = at != end && at->entity == entityNumber;

    if (count == 0)
    {
        if (bound)
        {
            std::memmove(static_cast<void *>(at), at + 1, static_cast<size_t>(end - at - 1) * sizeof(GuiBinding));
            --guis.bindingCount;
        }

        return;
    }

    if (!bound)
    {
        if (guis.bindingCount == sections.guiCount) [[unlikely]]
        {
            Log(LogLevel::Warning, "in-world GUI of %s left out: more bound entities than GUI records\n", name);
            return;
        }

        std::memmove(static_cast<void *>(at + 1), at, static_cast<size_t>(end - at) * sizeof(GuiBinding));
        ++guis.bindingCount;
    }

    *at = { static_cast<u16>(entityNumber), static_cast<u16>(first), static_cast<u16>(count), 0 };
}

void CollectGuis(const Level & level, const viewDef_t & view, const math::Mat4 & viewProjection)
{
    GameGuis * const guis = level.guis;

    if (guis == nullptr || level.textures == nullptr || !TexturesEnabled() || !GuisEnabled())
    {
        return;
    }

    // A frame's GUI packets fill the buffer of its drawing context: the chain in flight reads the other's.
    const u32 frame = renderer::FrameCount();
    const u32 context = renderer::DrawingContext() == gs::DrawContext::Ctx1 ? 1U : 0U;

    if (guis->packetFrame != frame || guis->packetContext != context)
    {
        guis->packetFrame = frame;
        guis->packetContext = context;
        guis->packetBytes = 0;
    }

    const u32 start = guis->packetBytes;
    guis->drawn = 0;
    guis->dropped = 0;

    const Sections & sections = level.sections;
    const idVec3 & eye = view.renderView.vieworg;
    Packer & packer = s_packer;
    packer.guis = guis;
    packer.textures = level.textures;
    packer.sections = &sections;
    packer.time = static_cast<float>(view.renderView.time[0]) * 0.001f;
    packer.full = false;

    // The depth buffer's 16 bits: a depth step at distance d spans d^2 / (near x 65535) units.
    const float zNear = r_znear.GetFloat() > vu::kClipMinNear ? r_znear.GetFloat() : vu::kClipMinNear;

    // GS pixels per world unit at distance 1, across the view's horizontal field of view.
    const float pixelsPerUnit = static_cast<float>(gs::Width()) * 0.5f / idMath::Tan(DEG2RAD(view.renderView.fov_x * 0.5f));
    guis->textSkipped = 0;

    // The GUIs in reach, nearest first: when the packets run out of room, the farthest go.
    struct Candidate
    {
        idUserInterface * gui;
        idVec3 x;
        idVec3 y;
        idVec3 normal;
        idVec3 origin;
        float distanceSquared;
        u16 record;
    };

    Candidate candidates[kMaxGuiCandidates];
    u32 candidateCount = 0;

    guis->skippedScissor = guis->skippedUnbound = guis->skippedFacing = guis->skippedFar = guis->skippedOutside = 0;

    for (const viewEntity_t * entity = view.viewEntitys; entity != nullptr; entity = entity->next)
    {
        const renderEntity_t & parms = entity->entityDef->parms;

        if (parms.gui[0] == nullptr && parms.gui[1] == nullptr && parms.gui[2] == nullptr)
        {
            continue;
        }

        if (entity->scissorRect.IsEmpty())
        {
            ++guis->skippedScissor;
            continue;
        }

        const GuiBinding * const binding = FindBinding(*guis, parms.entityNum);
        guis->skippedUnbound += binding == nullptr ? 1U : 0U;

        for (u32 entry = 0; binding != nullptr && entry < binding->count; ++entry)
        {
            const u16 recordIndex = guis->byName[binding->first + entry];
            const GuiRecord & record = sections.guis[recordIndex];
            idUserInterface * const gui = parms.gui[record.gui - 1U];

            if (gui == nullptr)
            {
                continue;
            }

            // GUI space to the model (the record's rows), then to the world (the entity's pose).
            Candidate candidate;
            candidate.gui = gui;
            candidate.record = recordIndex;
            candidate.x = idVec3(record.rows[0][0], record.rows[0][1], record.rows[0][2]) * parms.axis;
            candidate.y = idVec3(record.rows[1][0], record.rows[1][1], record.rows[1][2]) * parms.axis;
            candidate.normal = idVec3(record.rows[2][0], record.rows[2][1], record.rows[2][2]) * parms.axis;
            candidate.origin = idVec3(record.rows[3][0], record.rows[3][1], record.rows[3][2]) * parms.axis + parms.origin;
            const idVec3 toEye = eye - (candidate.origin + candidate.x * 320.0f + candidate.y * 240.0f);
            candidate.distanceSquared = toEye.LengthSqr();

            if (toEye * candidate.normal <= 0.0f || candidate.distanceSquared > kMaxGuiDistance * kMaxGuiDistance)
            {
                guis->skippedFacing += toEye * candidate.normal <= 0.0f ? 1U : 0U;
                guis->skippedFar += toEye * candidate.normal > 0.0f ? 1U : 0U;
                continue;
            }

            const idVec3 corners[4] = { candidate.origin, candidate.origin + candidate.x * 640.0f, candidate.origin + candidate.y * 480.0f,
                                        candidate.origin + candidate.x * 640.0f + candidate.y * 480.0f };

            if (Outside(viewProjection, corners))
            {
                ++guis->skippedOutside;
                continue;
            }

            // Past the candidates' room, a nearer GUI replaces the farthest.
            u32 slot = candidateCount;

            if (candidateCount == kMaxGuiCandidates)
            {
                slot = 0;

                for (u32 index = 1; index < candidateCount; ++index)
                {
                    slot = candidates[index].distanceSquared > candidates[slot].distanceSquared ? index : slot;
                }

                if (candidates[slot].distanceSquared <= candidate.distanceSquared)
                {
                    continue;
                }
            }
            else
            {
                ++candidateCount;
            }

            candidates[slot] = candidate;
        }
    }

    std::sort(candidates, candidates + candidateCount, [](const Candidate & left, const Candidate & right)
    {
        return left.distanceSquared < right.distanceSquared;
    });

    for (u32 index = 0; index < candidateCount && guis->viewCount < kMaxGuiViews && !packer.full; ++index)
    {
        const Candidate & candidate = candidates[index];

        // The GUI floats two depth steps (and a fiftieth of a unit) off its surface, towards the eye.
        const float lift = 0.02f + candidate.distanceSquared * 2.0f / (zNear * 65535.0f);
        const idVec3 lifted = candidate.origin + candidate.normal * lift;
        const u32 transform = guis->viewCount++;
        guis->viewRecords[transform] = candidate.record;
        const idVec3 & x = candidate.x;
        const idVec3 & y = candidate.y;
        const idVec3 & normal = candidate.normal;
        guis->transforms[transform] = {{ { x.x, x.y, x.z, 0.0f }, { y.x, y.y, y.z, 0.0f }, { normal.x, normal.y, normal.z, 0.0f },
                                    { lifted.x, lifted.y, lifted.z, 1.0f } }};

        packer.view = static_cast<u8>(transform);
        packer.minTextHeight = kMinTextPixels * idMath::Sqrt(candidate.distanceSquared) / (x.Length() * pixelsPerUnit);
        packer.material = kNoMaterial;
        packer.vertexCount = packer.entryCount = 0;

        u32 dropped = 0;
        ui::BeginWorldGui();
        candidate.gui->Redraw(view.renderView.time[0]);
        ui::EndWorldGui(PackDraw, &packer, dropped);
        CloseRun(packer);
        guis->dropped += dropped;
        ++guis->drawn;
    }

    // The DMA reads the packets: written back from the data cache.
    if (guis->packetBytes != start)
    {
        u8 * const buffer = guis->packets + context * kGuiPacketBytes;
        SyncDCache(buffer + start, buffer + guis->packetBytes);
    }

    guis->peakPacketBytes = guis->packetBytes > guis->peakPacketBytes ? guis->packetBytes : guis->peakPacketBytes;
    guis->fullPasses += packer.full ? 1U : 0U;
}

PS2_COLD_FUNC void LogGuiPlaces(const Level & level, const idRenderWorld & world)
{
    const GameGuis * const guis = level.guis;

    if (guis == nullptr)
    {
        return;
    }

    const Sections & sections = level.sections;
    const idRenderWorldLocal & local = static_cast<const idRenderWorldLocal &>(world);

    for (int index = 0; index < local.entityDefs.Num(); ++index)
    {
        const idRenderEntityLocal * const def = local.entityDefs[index];

        if (def == nullptr)
        {
            continue;
        }

        const renderEntity_t & parms = def->parms;
        const GuiBinding * const binding = FindBinding(*guis, parms.entityNum);

        for (u32 entry = 0; binding != nullptr && entry < binding->count; ++entry)
        {
            const GuiRecord & record = sections.guis[guis->byName[binding->first + entry]];

            if (parms.gui[record.gui - 1U] == nullptr)
            {
                continue;
            }

            // As CollectGuis places it: the record's rows to the model, the entity's pose to the world.
            const idVec3 x = idVec3(record.rows[0][0], record.rows[0][1], record.rows[0][2]) * parms.axis;
            const idVec3 y = idVec3(record.rows[1][0], record.rows[1][1], record.rows[1][2]) * parms.axis;
            idVec3 normal = idVec3(record.rows[2][0], record.rows[2][1], record.rows[2][2]) * parms.axis;
            const idVec3 centre = idVec3(record.rows[3][0], record.rows[3][1], record.rows[3][2]) * parms.axis + parms.origin + x * 320.0f + y * 240.0f;
            normal.Normalize();

            // The areas the entity is referenced in (a view reaches an entity only through them).
            idStr areas;

            for (const areaReference_t * ref = def->entityRefs; ref != nullptr; ref = ref->ownerNext)
            {
                areas += va(areas.IsEmpty() ? "%d" : ",%d", ref->area->areaNum);
            }

            const idBounds & bounds = def->globalReferenceBounds;
            Log(LogLevel::Info, "[D3BFG] GUIPLACE entity=%s/%u centre=%.2f,%.2f,%.2f normal=%.4f,%.4f,%.4f width=%.2f model=%s default=%d "
                "bounds=%.1f,%.1f,%.1f,%.1f,%.1f,%.1f areas=%s\n",
                sections.guiNames + record.nameOffset, static_cast<u32>(record.gui), static_cast<double>(centre.x), static_cast<double>(centre.y),
                static_cast<double>(centre.z), static_cast<double>(normal.x), static_cast<double>(normal.y), static_cast<double>(normal.z),
                static_cast<double>(x.Length() * 640.0f), parms.hModel != nullptr ? parms.hModel->Name() : "-",
                parms.hModel != nullptr && parms.hModel->IsDefaultModel() ? 1 : 0, static_cast<double>(bounds[0].x),
                static_cast<double>(bounds[0].y), static_cast<double>(bounds[0].z), static_cast<double>(bounds[1].x),
                static_cast<double>(bounds[1].y), static_cast<double>(bounds[1].z), areas.IsEmpty() ? "-" : areas.c_str());
        }
    }
}

} // namespace ps2::renderer::world

// ================================================================================================
// File: world_batch.h
// Brief: World batch packets built on the EE each frame (the in-world GUIs, the md5 models): a batch
// staged as float positions and UVs, RGBA bytes and a list of stream entries becomes a packet of the
// cooked format world_lm reads (assets/world.cpp), which the world pass draws like a cooked one.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/renderer/world_format.h"

#include <tamtypes.h>

namespace ps2::renderer::world
{

// The words of a list batch's packet of 'vertices' and 'entries' at most: STCYCL and the header's
// unpack with its 8 words, the entries' unpack, STCYCL, three vertex unpacks (V4-16, V4-16, V4-8) with
// their words, ITOP, and the padding to a qword.
constexpr u32 ListPacketWords(u32 vertices, u32 entries)
{
    return 10U + 1U + (entries + 3U) / 4U * 2U + 2U + 2U * vertices + 1U + 2U * vertices + 1U + vertices + 1U + 3U;
}

// A batch staged on the EE. Positions are quantized to s16 as (position - offset) x positionUnits;
// UVs to s16 in 1/2048 units, or coarser when they reach past 16. Entries are vertex indices with
// kEntryAdc on the two corners that open a triangle.
struct ListBatch
{
    u32 vertexCount;
    u32 entryCount;
    const float (*positions)[3];
    const float (*uvs)[2];
    const u8 (*colors)[4];
    const u16 * entries;
    float offset[3];
    float positionUnits;
};

// Writes 'batch''s packet at 'out' (ListPacketWords room, 16-byte aligned) and returns its qwords.
// The batch must fit the input half (kBatchQwords) and hold at least one entry.
u32 WriteListPacket(u32 * out, const ListBatch & batch);

// A value rounded to s16, saturated.
s16 ToS16(float value);

} // namespace ps2::renderer::world

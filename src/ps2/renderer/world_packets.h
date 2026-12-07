// ================================================================================================
// File: world_packets.h
// Brief: A cooked world's batch packets, resident an area at a time: each area's packets (one range
// of the D3WD's last section) are read by the background loader into a copy of their own when a pass
// draws the area, or ahead of it when the area lies near those drawn, validated as they land, and freed
// least recently wanted first once over a budget and no chain still REFs them. A pass never draws an
// area without its geometry: it waits for the planned areas still missing. A world file read whole
// (the core test's) holds every area's packets in place instead.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/renderer/world_format.h"
#include "ps2/system/heap.h"
#include <tamtypes.h>

namespace ps2::renderer::world
{

struct Packets;

// What the streamed copies (packets read ahead, textures) leave of the heap's large headroom
// (system::heap::LargeHeadroom) for every other allocation: within their budgets they would otherwise
// take the last free byte of a debug heap. A planned area's packets ignore it (geometry has no
// fallback); a texture missing draws its VRAM fallback.
static constexpr u32 kStreamHeapReserveBytes = 256U * 1024U;

// Whether a streamed copy of 'bytes' leaves the reserve.
inline bool StreamCopyFits(u32 bytes)
{
    return system::heap::LargeHeadroom() >= static_cast<size_t>(bytes) + kStreamHeapReserveBytes;
}

// A streamed copy of 'bytes' (TAG_RENDER, 64-byte aligned), or null. The headroom counts free blocks
// fragmentation can leave too small for anything else, so a copy that is not a 'must' and took the
// gap between the heap's tiers below the reserve goes back: the reserve then stays one block.
void * TryAllocStreamCopy(u32 bytes, bool must);

// Every area's packets of a world read whole: 'packets' is its packet section (Validate), never
// freed here.
PS2_COLD_FUNC Packets * HoldPackets(const Sections & sections, const u8 * packets, const char * name);

// Streams the packets of the world file open as 'fd' (ValidateResident's 'sections'), which the
// result owns from here on (FreePackets closes it); null (logged, the descriptor closed) without memory.
PS2_COLD_FUNC Packets * OpenPackets(int fd, const Sections & sections, const char * name);

// Cancels the reads in flight and frees the copies. No chain may still REF them.
PS2_COLD_FUNC void FreePackets(Packets * packets);

// Plans the next pass: BeginPlanPackets, then each area the pass draws, once each.
void BeginPlanPackets(Packets * packets);
void PlanAreaPackets(Packets * packets, u32 area);

// Before the pass draws anything: lands the reads that finished, reads the planned areas' packets
// still missing and waits for them (refused ones are left out), then reads ahead the areas nearest
// the planned ones and 'viewArea' (the area the eye is in, -1 for none), a portal further at a time,
// as many as the budget holds: an area becomes visible only through a portal of one already drawn.
// The planned areas' copies are then the open chain's (dma::OpenChain) until it has run. False when
// a planned area is not resident (its batches must be left out).
bool StreamPackets(Packets * packets, const Sections & sections, int viewArea);

// The packet of 'batch' (16-byte aligned, REF'd in place), or null when its area is not resident.
const u8 * BatchPacket(const Packets * packets, const BatchRecord & batch);

struct PacketStats
{
    // Areas resident now (with batches), their copies' bytes and the most they held.
    u32 areas;
    u32 residentBytes;
    u32 peakBytes;
    // Areas read in and their bytes, those read ahead of a pass that drew them, and the reads refused
    // (a read error or packets that failed validation: never read again).
    u32 loads;
    u32 loadBytes;
    u32 readAheads;
    u32 failures;
    // Planned areas a pass drew without (refused, or no memory for their copy), and the passes that
    // waited for planned areas' packets, with the time they waited.
    u32 misses;
    u32 waits;
    u32 waitMs;
};

const PacketStats & GetPacketStats(const Packets * packets);

} // namespace ps2::renderer::world

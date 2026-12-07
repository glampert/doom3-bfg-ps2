// ================================================================================================
// File: world_packets.cpp
// Brief: A cooked world's batch packets, resident an area at a time. The D3WD keeps them in its last
// section, each area's batches' packets together, so an area reads in one request into a copy of its
// own, validated against the area's checksum and its batch headers as it lands. A pass waits for the
// areas it draws (no area draws without its geometry), then reads ahead the areas a few portals from
// those, within a budget; copies the pass does not want leave least recently wanted first, once no
// chain REFs them.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/world_packets.h"
#include "ps2/renderer/dma.h"
#include "ps2/renderer/pipeline_wait.h"
#include "ps2/system/aio.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"

#include <fcntl.h>
#include <kernel.h>
#include <unistd.h>

#include <idlib/precompiled.h> // TAG_RENDER

namespace ps2::renderer::world
{
namespace
{

// EE memory for the copies: the areas a pass draws (kept whatever this says), then the areas nearest
// them, read ahead. mars_city1's areas hold 22 KB of packets at the median and 411 KB at most; with
// those one portal away 170 KB and 731 KB, two away 349 KB and 1.46 MB.
static constexpr u32 kBudgetBytes = 1536U * 1024U;

// A read-ahead never frees a copy wanted in this many passes (about two seconds at 30 fps): only an area
// a pass draws may take it. A view that turns back and forth would otherwise read its large areas again
// and again (mars_city1's tour, without it, read 24.8 MB for 3.8 MB of packets).
static constexpr u32 kKeepPasses = 60;

// The read-ahead reaches at most this many portals past the areas a pass draws. An area becomes
// visible only through a portal of one already drawn, so the nearest of those come first: mars_city1's
// tour, read ahead two portals around the view's area alone, waited mostly for areas seen three to
// five portals away.
static constexpr u32 kReadAheadHops = 3;

// Reads queued at once, of the loader's 32 slots (the textures queue up to 16).
static constexpr u32 kMaxPendingReads = 8;

// COP0 Count runs at the EE clock: cycles per millisecond.
static constexpr u32 kCyclesPerMs = 294912;

struct Area
{
    // The copy: 64-byte aligned, RoundUp64(bytes); inside the file's storage when held.
    u8 * copy;
    // AreaPacketRange: where the area's packets lie in the packet section.
    u32 start;
    u32 bytes;
    // The last pass that drew it or read it ahead (never freed during it), and the chain whose
    // batches last REF'd it (dma::OpenChain).
    u32 wantedFrame;
    u32 chain;
    // The last read-ahead walk that reached it.
    u32 aheadFrame;
    system::aio::Ticket ticket;
    bool pending;
    bool loaded;
    bool broken;
    // Read ahead and not drawn since: the first pass to draw it counts a read-ahead hit.
    bool ahead;
};

} // namespace

struct Packets
{
    Area * areas;
    u32 areaCount;
    // The world file and where its packet section starts; -1 for packets held in memory.
    int fd;
    u32 fileOffset;
    // The areas the coming pass draws (PlanAreaPackets).
    u16 * planned;
    u32 plannedCount;
    // Each area's portal neighbours, as [first[area], first[area + 1]) ranges, and the read-ahead
    // walk's queue.
    u16 * neighbours;
    u32 * neighbourFirst;
    u16 * queue;
    u32 pendingReads;
    u32 frame;
    PacketStats stats;
    char name[64];
};

void * TryAllocStreamCopy(u32 bytes, bool must)
{
    const size_t gap = system::heap::LargeGap();
    void * const copy = system::heap::TryAlloc(bytes, TAG_RENDER, 64);

    // Freeing the large tier's top block gives it back to the gap, so the refusal leaves it as it was.
    if (copy != nullptr && !must && system::heap::LargeGap() < gap && system::heap::LargeGap() < kStreamHeapReserveBytes)
    {
        system::heap::Free(copy);
        return nullptr;
    }

    return copy;
}

namespace
{

static u32 CopyBytes(const Area & area)
{
    return system::aio::RoundUp64(area.bytes);
}

static void FreeCopy(Packets & packets, Area & area)
{
    PS2_AssertMsg(packets.fd >= 0 && area.copy != nullptr && !area.pending && dma::ChainDone(area.chain), "an area's packets freed while in use");

    system::heap::Free(area.copy);
    packets.stats.residentBytes -= CopyBytes(area);
    packets.stats.areas -= area.loaded ? 1U : 0U;
    area.copy = nullptr;
    area.loaded = false;
}

// A read that ended with 'result' (bytes delivered, or a loader code): the packets are validated and
// kept, or refused for good.
static void Land(Packets & packets, const Sections & sections, u32 index, int result)
{
    Area & area = packets.areas[index];
    PS2_AssertMsg(area.pending && area.copy != nullptr && packets.pendingReads > 0, "an area's read landed with no copy");
    area.pending = false;
    --packets.pendingReads;

    const char * error = result != static_cast<int>(area.bytes) ? "its read failed" : ValidateAreaPackets(sections, index, area.copy);

    if (error != nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "area %u packets of %s refused: %s\n", index, packets.name, error);
        FreeCopy(packets, area);
        area.broken = true;
        ++packets.stats.failures;
        return;
    }

    // The DMA reads the packets from memory: no line of the copy may stay in the data cache.
    SyncDCache(area.copy, area.copy + CopyBytes(area));
    area.loaded = true;
    ++packets.stats.areas;
    ++packets.stats.loads;
    packets.stats.loadBytes += area.bytes;
}

// Lands every read the loader finished.
static void Harvest(Packets & packets, const Sections & sections)
{
    for (u32 index = 0; index < packets.areaCount && packets.pendingReads != 0; ++index)
    {
        Area & area = packets.areas[index];

        if (!area.pending)
        {
            continue;
        }

        const system::aio::State state = system::aio::Poll(area.ticket);

        if (state == system::aio::State::Done || state == system::aio::State::Failed)
        {
            const int result = system::aio::Result(area.ticket);
            system::aio::Release(area.ticket);
            Land(packets, sections, index, result);
        }
    }
}

// Frees copies until 'bytes' more fit the budget, or as many as can go when 'all': the least recently
// wanted first, never one wanted since pass 'kept' (at the latest this one), one being read, or one a
// chain not yet done REFs.
static void MakeRoom(Packets & packets, u32 bytes, bool all, u32 kept)
{
    while (all || packets.stats.residentBytes + bytes > kBudgetBytes)
    {
        Area * victim = nullptr;

        for (u32 index = 0; index < packets.areaCount; ++index)
        {
            Area & area = packets.areas[index];

            if (!area.loaded || area.wantedFrame >= kept || !dma::ChainDone(area.chain))
            {
                continue;
            }

            if (victim == nullptr || area.wantedFrame < victim->wantedFrame)
            {
                victim = &area;
            }
        }

        if (victim == nullptr)
        {
            return;
        }

        FreeCopy(packets, *victim);
    }
}

// Queues area 'index''s read into a new copy: within the budget for a read-ahead, whatever it takes
// for a planned area ('must'). False when no copy or loader slot was free.
static bool Submit(Packets & packets, const Sections & sections, u32 index, system::aio::Priority priority, bool must)
{
    Area & area = packets.areas[index];
    const u32 bytes = CopyBytes(area);
    const u32 kept = must ? packets.frame : packets.frame > kKeepPasses ? packets.frame - kKeepPasses : 0U;
    MakeRoom(packets, bytes, false, kept);

    if (!must && packets.stats.residentBytes + bytes > kBudgetBytes)
    {
        return false;
    }

    // A read-ahead leaves the heap's reserve, if need be after the copies a pass no longer keeps.
    if (!must && !StreamCopyFits(bytes))
    {
        MakeRoom(packets, bytes, true, kept);

        if (!StreamCopyFits(bytes))
        {
            return false;
        }
    }

    void * copy = TryAllocStreamCopy(bytes, must);

    if (copy == nullptr)
    {
        MakeRoom(packets, bytes, true, kept);
        copy = TryAllocStreamCopy(bytes, must);
    }

    if (copy == nullptr)
    {
        return false;
    }

    system::aio::Request request;
    request.priority = priority;
    request.fd = packets.fd;
    request.offset = packets.fileOffset + area.start;
    request.bytes = area.bytes;
    request.dest = copy;
    request.destBytes = bytes;
    const system::aio::Ticket ticket = system::aio::Submit(request);

    if (!ticket.IsValid() && system::aio::Enabled())
    {
        // No loader slot free: the area queues on a later pass.
        system::heap::Free(copy);
        return false;
    }

    area.copy = static_cast<u8 *>(copy);
    area.ticket = ticket;
    area.pending = true;
    ++packets.pendingReads;
    packets.stats.residentBytes += bytes;
    packets.stats.peakBytes = packets.stats.residentBytes > packets.stats.peakBytes ? packets.stats.residentBytes : packets.stats.peakBytes;

    // Without the loader thread the read happens now.
    if (!ticket.IsValid())
    {
        Land(packets, sections, index, system::aio::ReadNow(request));
    }

    return true;
}

// Whether area 'index' could take a read: not resident, not refused, none pending, and packets to read.
static bool Readable(const Area & area)
{
    return !area.loaded && !area.broken && !area.pending && area.bytes != 0;
}

// The areas a pass draws and the view's first, then those one portal further, and so on to
// kReadAheadHops, while their copies fit the budget (the drawn ones always), into packets.queue in
// that order: each marked wanted this pass, so making room never frees one. Returns how many.
static u32 WalkAhead(Packets & packets, int view)
{
    u32 count = 0;
    u32 bytes = 0;

    const auto Visit = [&packets, &count, &bytes](u32 index)
    {
        Area & area = packets.areas[index];
        area.aheadFrame = packets.frame;
        area.wantedFrame = packets.frame;
        packets.queue[count++] = static_cast<u16>(index);
        bytes += CopyBytes(area);
    };

    for (u32 entry = 0; entry < packets.plannedCount; ++entry)
    {
        Visit(packets.planned[entry]);
    }

    if (view >= 0 && static_cast<u32>(view) < packets.areaCount && packets.areas[view].aheadFrame != packets.frame)
    {
        Visit(static_cast<u32>(view));
    }

    u32 next = 0;

    for (u32 hop = 0; hop < kReadAheadHops; ++hop)
    {
        const u32 end = count;

        for (; next < end; ++next)
        {
            const u32 from = packets.queue[next];

            for (u32 entry = packets.neighbourFirst[from]; entry < packets.neighbourFirst[from + 1U]; ++entry)
            {
                const u32 index = packets.neighbours[entry];
                Area & area = packets.areas[index];

                // Areas too large for what is left are passed over; a smaller one further on may fit.
                if (area.aheadFrame != packets.frame && bytes + CopyBytes(area) <= kBudgetBytes)
                {
                    Visit(index);
                }
            }
        }
    }

    return count;
}

PS2_COLD_FUNC static Packets * NewPackets(const Sections & sections, const char * name)
{
    auto * packets = static_cast<Packets *>(system::heap::TryAlloc(sizeof(Packets), TAG_RENDER));

    if (packets == nullptr) [[unlikely]]
    {
        return nullptr;
    }

    *packets = {};
    packets->fd = -1;
    packets->areaCount = sections.areaCount;
    packets->areas = static_cast<Area *>(system::heap::TryAlloc(sizeof(Area) * (sections.areaCount + 1U), TAG_RENDER));
    packets->planned = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (sections.areaCount + 1U), TAG_RENDER));

    if (packets->areas == nullptr || packets->planned == nullptr) [[unlikely]]
    {
        FreePackets(packets);
        return nullptr;
    }

    for (u32 index = 0; index < sections.areaCount; ++index)
    {
        const PacketRange range = AreaPacketRange(sections, index);
        packets->areas[index] = {};
        packets->areas[index].start = range.start;
        packets->areas[index].bytes = range.bytes;
    }

    idStr::Copynz(packets->name, name, static_cast<int>(sizeof(packets->name)));
    return packets;
}

} // namespace

PS2_COLD_FUNC Packets * HoldPackets(const Sections & sections, const u8 * packets, const char * name)
{
    Packets * held = NewPackets(sections, name);

    if (held == nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "world %s refused: no memory for its areas\n", name);
        return nullptr;
    }

    // The packets stay where the file lies; the display list only reads them.
    for (u32 index = 0; index < held->areaCount; ++index)
    {
        Area & area = held->areas[index];
        area.copy = const_cast<u8 *>(packets) + area.start;
        area.loaded = true;
        held->stats.areas += area.bytes != 0 ? 1U : 0U;
        held->stats.residentBytes += area.bytes;
    }

    held->stats.peakBytes = held->stats.residentBytes;
    return held;
}

PS2_COLD_FUNC Packets * OpenPackets(int fd, const Sections & sections, const char * name)
{
    Packets * packets = NewPackets(sections, name);

    // A portal joins two areas, each a neighbour of the other.
    const u32 links = 2U * sections.portalCount;

    if (packets != nullptr)
    {
        packets->fd = fd;
        packets->fileOffset = sections.packetsOffset;
        packets->neighbours = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (links + 1U), TAG_RENDER));
        packets->neighbourFirst = static_cast<u32 *>(system::heap::TryAlloc(sizeof(u32) * (sections.areaCount + 1U), TAG_RENDER));
        packets->queue = static_cast<u16 *>(system::heap::TryAlloc(sizeof(u16) * (sections.areaCount + 1U), TAG_RENDER));
    }

    if (packets == nullptr || packets->neighbours == nullptr || packets->neighbourFirst == nullptr || packets->queue == nullptr) [[unlikely]]
    {
        Log(LogLevel::Error, "world %s refused: no memory for its areas\n", name);

        if (packets != nullptr)
        {
            FreePackets(packets);
        }
        else
        {
            close(fd);
        }

        return nullptr;
    }

    // A portal joins two areas both ways; areas fit u16 (every batch record names its area in one).
    u32 count = 0;

    for (u32 area = 0; area < sections.areaCount; ++area)
    {
        packets->neighbourFirst[area] = count;

        for (u32 portal = 0; portal < sections.portalCount; ++portal)
        {
            const PortalRecord & record = sections.portals[portal];

            if (record.areas[0] == area || record.areas[1] == area)
            {
                packets->neighbours[count++] = static_cast<u16>(record.areas[0] == area ? record.areas[1] : record.areas[0]);
            }
        }
    }

    packets->neighbourFirst[sections.areaCount] = count;

    Log(LogLevel::Info, "[D3BFG] world packets %s: areas=%u bytes=%u budget=%u read_ahead_hops=%u streamed\n", name,
        static_cast<u32>(sections.areaCount), static_cast<u32>(sections.packetBytes), kBudgetBytes, kReadAheadHops);
    return packets;
}

PS2_COLD_FUNC void FreePackets(Packets * packets)
{
    if (packets == nullptr)
    {
        return;
    }

    for (u32 index = 0; packets->areas != nullptr && index < packets->areaCount; ++index)
    {
        Area & area = packets->areas[index];

        if (area.pending)
        {
            system::aio::Cancel(area.ticket);
            area.pending = false;
            --packets->pendingReads;
        }

        if (packets->fd >= 0 && area.copy != nullptr)
        {
            FreeCopy(*packets, area);
        }
    }

    if (packets->fd >= 0)
    {
        system::aio::ForgetDescriptor(packets->fd);
        close(packets->fd);
    }

    system::heap::Free(packets->queue);
    system::heap::Free(packets->neighbourFirst);
    system::heap::Free(packets->neighbours);
    system::heap::Free(packets->planned);
    system::heap::Free(packets->areas);
    system::heap::Free(packets);
}

void BeginPlanPackets(Packets * packets)
{
    packets->plannedCount = 0;
}

void PlanAreaPackets(Packets * packets, u32 area)
{
    PS2_AssertMsg(area < packets->areaCount && packets->plannedCount < packets->areaCount, "an area planned twice, or outside the world");
    packets->planned[packets->plannedCount++] = static_cast<u16>(area);
}

bool StreamPackets(Packets * packets, const Sections & sections, int viewArea)
{
    // Held packets are all resident.
    if (packets->fd < 0)
    {
        return true;
    }

    Packets & stream = *packets;
    ++stream.frame;
    Harvest(stream, sections);

    // Wanted this pass first, so making room for a planned area never frees one about to be drawn or
    // read ahead.
    const u32 ahead = WalkAhead(stream, viewArea);

    // The planned areas missing, at high priority, waiting for them as long as any read is pending:
    // when read-aheads hold every slot, for one of those, then the planned area queues. One refused,
    // or with no copy, is drawn without.
    const u32 start = gs::ReadCycles();
    bool waited = false;

    for (;;)
    {
        bool missing = false;

        for (u32 entry = 0; entry < stream.plannedCount; ++entry)
        {
            const u32 index = stream.planned[entry];
            Area & area = stream.areas[index];

            if (Readable(area) && stream.pendingReads < kMaxPendingReads)
            {
                (void)Submit(stream, sections, index, system::aio::Priority::High, true);
            }

            missing = missing || (!area.loaded && !area.broken && area.bytes != 0);
        }

        if (!missing || stream.pendingReads == 0)
        {
            break;
        }

        waited = true;
        bool waitedOn = false;

        for (u32 entry = 0; entry < stream.plannedCount; ++entry)
        {
            const Area & area = stream.areas[stream.planned[entry]];

            if (area.pending)
            {
                system::aio::Wait(area.ticket);
                waitedOn = true;
            }
        }

        for (u32 index = 0; !waitedOn && index < stream.areaCount; ++index)
        {
            if (stream.areas[index].pending)
            {
                system::aio::Wait(stream.areas[index].ticket);
                waitedOn = true;
            }
        }

        Harvest(stream, sections);
    }

    if (waited)
    {
        ++stream.stats.waits;
        stream.stats.waitMs += (gs::ReadCycles() - start) / kCyclesPerMs;
    }

    // The planned areas' copies belong to the chain this pass builds until it has run.
    const u32 chain = dma::OpenChain();
    const u32 misses = stream.stats.misses;

    for (u32 entry = 0; entry < stream.plannedCount; ++entry)
    {
        Area & area = stream.areas[stream.planned[entry]];

        if (area.bytes == 0)
        {
            continue;
        }

        if (!area.loaded)
        {
            ++stream.stats.misses;
            continue;
        }

        area.chain = chain;
        stream.stats.readAheads += area.ahead ? 1U : 0U;
        area.ahead = false;
    }

    // Then the areas around them, nearest first, while the loader takes them.
    for (u32 entry = stream.plannedCount; entry < ahead && stream.pendingReads < kMaxPendingReads; ++entry)
    {
        const u32 index = stream.queue[entry];
        Area & area = stream.areas[index];

        if (Readable(area) && Submit(stream, sections, index, system::aio::Priority::Low, false))
        {
            area.ahead = true;
        }
    }

    return stream.stats.misses == misses;
}

const u8 * BatchPacket(const Packets * packets, const BatchRecord & batch)
{
    const Area & area = packets->areas[batch.area];
    return area.loaded ? area.copy + (batch.packetOffset - area.start) : nullptr;
}

const PacketStats & GetPacketStats(const Packets * packets)
{
    return packets->stats;
}

} // namespace ps2::renderer::world

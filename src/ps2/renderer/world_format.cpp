// ================================================================================================
// File: world_format.cpp
// Brief: Validate a cooked D3WD world file in place: header, directory, checksums, record ranges,
// cross references and every batch packet's VIFcodes; for a streamed world, the part before the
// packets at load and each area's packets as they arrive.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/world_format.h"
#include "ps2/fnv.h"
#include "ps2/renderer/vif.h"

#include <bit> // not ps2/math: the host world tests compile this file too

namespace ps2::renderer::world
{
namespace
{

static constexpr std::uint32_t kRecordBytes[kSectionCount] = { 0, 8, 64, 64, 16, 12, 24, 64, 6, 2, 0, 0, 0, 0 };
static constexpr std::uint32_t kPacketsSection = static_cast<std::uint32_t>(Section::Packets);

static_assert(kPacketsSection == kSectionCount - 1U, "the packets are the file's last section");

static std::uint32_t Word(const std::uint8_t * bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
}

static std::uint32_t Half(const std::uint8_t * bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8);
}

static bool Zero(const std::uint8_t * bytes, std::uint32_t count)
{
    for (std::uint32_t index = 0; index < count; ++index)
    {
        if (bytes[index] != 0)
        {
            return false;
        }
    }

    return true;
}

static std::uint32_t Align(std::uint32_t value, std::uint32_t alignment)
{
    return (value + alignment - 1U) / alignment * alignment;
}

static bool Finite(float value)
{
    // No Inf/NaN on the EE FPU, but a file can still carry their bit patterns.
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
    return (bits & 0x7F800000U) != 0x7F800000U;
}

// Every unpack of a batch is relative to TOPS: VIF1 alternates the two input halves.
static constexpr std::uint32_t Unpack(dma::UnpackFormat format, std::uint32_t count, std::uint32_t address, bool unsignedExtend)
{
    return dma::VifUnpack(format, count, address, true, unsignedExtend);
}

template<typename T>
static const T * Records(const std::uint8_t * bytes)
{
    return static_cast<const T *>(static_cast<const void *>(bytes));
}

// The packet the cook writes for this header, VIFcode for VIFcode (src/tools/assets/world.h).
static const char * CheckPacket(const std::uint8_t * packet, std::uint32_t qwords, const BatchRecord & batch)
{
    const std::uint32_t words = qwords * 4U;
    const bool indexed = (batch.flags & kFlagIndexedStrips) != 0;
    const std::uint32_t count = batch.vertexCount;
    const std::uint32_t indexCount = batch.indexCount;
    const std::uint32_t indexQwords = (indexCount + 3U) / 4U;
    const std::uint32_t base = kHeaderQwords + indexQwords;

    if (indexed != (indexCount != 0) || count == 0 || (indexed && count > kMaxIndexedVertices) || base + kVertexQwords * count > kBatchQwords) [[unlikely]]
    {
        return "batch exceeds the VU1 input half";
    }

    std::uint32_t at = 0;
    const auto take = [packet, words, &at](std::uint32_t expected)
    {
        return at < words && Word(packet + 4U * at++) == expected;
    };

    if (!take(dma::VifStcycl(1U, 1U)) || !take(Unpack(dma::UnpackFormat::V4_32, 2, 0, false)) || at + 8U > words) [[unlikely]]
    {
        return "bad batch header unpack";
    }

    const std::uint8_t * header = packet + 4U * at;

    if (Word(header) != std::bit_cast<std::uint32_t>(batch.positionOffset[0]) ||
        Word(header + 4) != std::bit_cast<std::uint32_t>(batch.positionOffset[1]) ||
        Word(header + 8) != std::bit_cast<std::uint32_t>(batch.positionOffset[2]) || Word(header + 12) != indexQwords ||
        Word(header + 16) != std::bit_cast<std::uint32_t>(batch.positionScale)) [[unlikely]]
    {
        return "VU header disagrees with the batch header";
    }

    at += 8U;

    if (indexed)
    {
        if (!take(Unpack(dma::UnpackFormat::V4_16, indexQwords, 2, true)) || at + 2U * indexQwords > words) [[unlikely]]
        {
            return "bad index unpack";
        }

        std::uint32_t run = 0;

        for (std::uint32_t index = 0; index < indexQwords * 4U; ++index)
        {
            const std::uint32_t entry = Half(packet + 4U * at + 2U * index);
            const std::uint32_t offset = entry & ~kEntryAdc;

            if (index >= indexCount)
            {
                if (entry != (kEntryAdc | base)) [[unlikely]]
                {
                    return "bad index padding";
                }

                continue;
            }

            if (offset < base || (offset - base) % kVertexQwords != 0 || (offset - base) / kVertexQwords >= count) [[unlikely]]
            {
                return "strip index out of range";
            }

            // Two ADC entries open a strip, which then closes at least one triangle.
            const bool adc = (entry & kEntryAdc) != 0;

            if ((adc && run == 2) || (!adc && run < 2)) [[unlikely]]
            {
                return "malformed strip";
            }

            run = adc ? (run == 1 ? 2U : 1U) : run + 1U;
        }

        if (run < 3) [[unlikely]]
        {
            return "unfinished strip";
        }

        at += 2U * indexQwords;
    }

    if (!take(dma::VifStcycl(kVertexQwords, 1U)) || !take(Unpack(dma::UnpackFormat::V4_16, count, base, false)) || at + 2U * count > words) [[unlikely]]
    {
        return "bad position unpack";
    }

    for (std::uint32_t vertex = 0; vertex < count; ++vertex)
    {
        const std::uint32_t w = Word(packet + 4U * (at + 2U * vertex + 1U)) >> 16;

        if (indexed ? w != 0 : (w != 0 && w != kEntryAdc)) [[unlikely]]
        {
            return "bad position flag";
        }
    }

    at += 2U * count;

    if (!take(Unpack(dma::UnpackFormat::V4_16, count, base + 1U, false)) || at + 2U * count > words) [[unlikely]]
    {
        return "bad UV unpack";
    }

    at += 2U * count;

    if (!take(Unpack(dma::UnpackFormat::V4_8, count, base + 2U, true)) || at + count > words) [[unlikely]]
    {
        return "bad colour unpack";
    }

    at += count;

    if (!take(dma::VifItop(count))) [[unlikely]]
    {
        return "bad packet tail";
    }

    while (at < words)
    {
        if (!take(dma::kVifNop)) [[unlikely]]
        {
            return "bad packet padding";
        }
    }

    return nullptr;
}

static const char * CheckRecords(Sections & s)
{
    std::uint32_t nextSurface = 0;
    std::uint32_t nextBatch = 0;

    for (std::uint32_t index = 0; index < s.areaCount; ++index)
    {
        const AreaRecord & area = s.areas[index];

        if (area.layerBatchCount > area.batchCount || area.firstSurface != nextSurface || area.surfaceCount > s.surfaceCount - nextSurface ||
            area.firstBatch != nextBatch || area.batchCount > s.batchCount - nextBatch || !(area.mirrorScale > 0.0f) || !Finite(area.mirrorScale)) [[unlikely]]
        {
            return "bad area record";
        }

        nextSurface += area.surfaceCount;
        nextBatch += area.batchCount;
    }

    if (nextSurface != s.surfaceCount || nextBatch != s.batchCount) [[unlikely]]
    {
        return "areas do not cover the surfaces and batches";
    }

    // Each area's surfaces cover its batches in order, unless it keeps none (a section's world keeps
    // the surfaces and mirror of the areas it plays in only); the mirror runs through every surface.
    std::uint32_t nextVertex = 0;
    std::uint32_t nextIndex = 0;
    nextBatch = 0;

    for (std::uint32_t index = 0; index < s.surfaceCount; ++index)
    {
        const SurfaceRecord & surface = s.surfaces[index];
        const bool inArea = surface.area < s.areaCount && index >= s.areas[surface.area].firstSurface &&
                            index - s.areas[surface.area].firstSurface < s.areas[surface.area].surfaceCount;

        if (inArea && index == s.areas[surface.area].firstSurface)
        {
            nextBatch = s.areas[surface.area].firstBatch;
        }

        if (surface.reserved[0] != 0 || surface.reserved[1] != 0 || !inArea || surface.material >= s.materialCount || surface.firstBatch != nextBatch ||
            surface.batchCount > s.batchCount - nextBatch || surface.firstVertex != nextVertex || surface.vertexCount > s.mirrorVertexCount - nextVertex ||
            surface.vertexCount > 65536U || surface.firstIndex != nextIndex || surface.indexCount > s.mirrorIndexCount - nextIndex ||
            surface.indexCount % 3U != 0) [[unlikely]]
        {
            return "bad surface record";
        }

        for (std::uint32_t corner = 0; corner < surface.indexCount; ++corner)
        {
            if (s.mirrorIndices[surface.firstIndex + corner] >= surface.vertexCount) [[unlikely]]
            {
                return "mirror index out of range";
            }
        }

        for (std::uint32_t batch = surface.firstBatch; batch < surface.firstBatch + surface.batchCount; ++batch)
        {
            if (s.batches[batch].material != surface.material) [[unlikely]]
            {
                return "batch material differs from its surface";
            }
        }

        nextBatch += surface.batchCount;
        nextVertex += surface.vertexCount;
        nextIndex += surface.indexCount;
        const AreaRecord & area = s.areas[surface.area];

        if (index + 1U == area.firstSurface + area.surfaceCount && nextBatch != area.firstBatch + area.batchCount - area.layerBatchCount) [[unlikely]]
        {
            return "an area's surfaces do not cover its batches";
        }
    }

    if (nextVertex != s.mirrorVertexCount || nextIndex != s.mirrorIndexCount) [[unlikely]]
    {
        return "surfaces do not cover the mirror";
    }

    std::uint32_t nextPoint = 0;

    for (std::uint32_t index = 0; index < s.portalCount; ++index)
    {
        const PortalRecord & portal = s.portals[index];

        if (portal.firstPoint != nextPoint || portal.pointCount < 3 || portal.pointCount > s.portalPointCount - nextPoint ||
            portal.areas[0] >= s.areaCount || portal.areas[1] >= s.areaCount || portal.areas[0] == portal.areas[1]) [[unlikely]]
        {
            return "bad portal record";
        }

        nextPoint += portal.pointCount;
    }

    if (nextPoint != s.portalPointCount) [[unlikely]]
    {
        return "unused portal points";
    }

    if (s.nodeCount == 0) [[unlikely]]
    {
        return "no area nodes";
    }

    // Children follow their node, as dmap numbers them, so id's recursive walks end.
    for (std::uint32_t index = 0; index < s.nodeCount; ++index)
    {
        for (const std::int32_t child : s.nodes[index].children)
        {
            if ((child > 0 && (static_cast<std::uint32_t>(child) >= s.nodeCount || static_cast<std::uint32_t>(child) <= index)) ||
                (child < 0 && static_cast<std::uint32_t>(-1 - child) >= s.areaCount)) [[unlikely]]
            {
                return "bad node child";
            }
        }
    }

    std::uint32_t nextPacket = 0;
    std::uint32_t batchArea = 0;
    s.indexedStrips = s.batchCount != 0 && (s.batches[0].flags & kFlagIndexedStrips) != 0;

    for (std::uint32_t index = 0; index < s.batchCount; ++index)
    {
        const BatchRecord & batch = s.batches[index];

        // The area whose batch range holds this batch (the areas cover the batches in order).
        while (batchArea < s.areaCount && index - s.areas[batchArea].firstBatch >= s.areas[batchArea].batchCount)
        {
            ++batchArea;
        }

        // One program draws the whole pass.
        if (((batch.flags & kFlagIndexedStrips) != 0) != s.indexedStrips) [[unlikely]]
        {
            return "batches mix topologies";
        }

        // A layer batch: one of its area's last ones, of a layer the file has.
        const AreaRecord & area = s.areas[batchArea < s.areaCount ? batchArea : 0U];
        const bool layer = (batch.flags & kFlagLayer) != 0;
        const bool layerPlace = index - area.firstBatch >= area.batchCount - area.layerBatchCount;

        if (batchArea >= s.areaCount || layer != layerPlace || (layer ? (batch.flags >> kLayerShift) >= s.layerCount : (batch.flags >> kLayerShift) != 0))
            [[unlikely]]
        {
            return "bad layer batch";
        }

        if (batch.area != batchArea || (batch.flags & ~(kLayoutMask | kFlagIndexedStrips | kFlagLayer | (0xFFFFU << kLayerShift))) != 0 ||
            (batch.flags & kLayoutMask) != kLayoutWorldLightmapped ||
            batch.material >= s.materialCount || (batch.lightmapPage != kNoLightmap && batch.lightmapPage >= s.lightmapPages) ||
            batch.packetOffset != nextPacket || batch.packetQwords == 0 ||
            batch.packetQwords > (s.packetBytes - nextPacket) / 16U || !(batch.positionScale > 0.0f) || !Finite(batch.positionScale)) [[unlikely]]
        {
            return "bad batch record";
        }

        nextPacket += batch.packetQwords * 16U;
    }

    return nextPacket == s.packetBytes ? nullptr : "unused packet bytes";
}

} // namespace

PacketRange AreaPacketRange(const Sections & sections, std::uint32_t area)
{
    const AreaRecord & record = sections.areas[area];

    if (record.batchCount == 0)
    {
        return PacketRange{ 0, 0 };
    }

    const BatchRecord & first = sections.batches[record.firstBatch];
    const BatchRecord & last = sections.batches[record.firstBatch + record.batchCount - 1U];
    return PacketRange{ first.packetOffset, last.packetOffset + last.packetQwords * 16U - first.packetOffset };
}

PS2_COLD_FUNC std::uint32_t ResidentBytes(const std::uint8_t * directory, std::uint32_t fileBytes)
{
    // The packet section's directory record: its offset, which ValidateResident checks in full.
    const std::uint32_t offset = Word(directory + kHeaderBytes + kPacketsSection * 16U);
    return offset >= kDirectoryBytes && offset <= fileBytes ? offset : 0U;
}

PS2_COLD_FUNC const char * Validate(const std::uint8_t * file, std::uint32_t bytes, Sections & output)
{
    output = {};

    if (bytes < kDirectoryBytes || (reinterpret_cast<std::uintptr_t>(file) & 15U) != 0) [[unlikely]]
    {
        return "truncated or misaligned world file";
    }

    const std::uint32_t resident = ResidentBytes(file, bytes);

    if (const char * error = ValidateResident(file, resident != 0 ? resident : bytes, bytes, output)) [[unlikely]]
    {
        return error;
    }

    // The packet section: its checksum, the zero bytes after it, then each area's packets.
    const std::uint8_t * const packets = file + output.packetsOffset;
    const std::uint32_t end = output.packetsOffset + output.packetBytes;

    if (Fnv1a32(packets, output.packetBytes) != Word(file + kHeaderBytes + kPacketsSection * 16U + 12U)) [[unlikely]]
    {
        output = {};
        return "world section checksum mismatch";
    }

    if (!Zero(file + end, bytes - end)) [[unlikely]]
    {
        output = {};
        return "trailing world bytes";
    }

    for (std::uint32_t area = 0; area < output.areaCount; ++area)
    {
        if (const char * error = ValidateAreaPackets(output, area, packets + AreaPacketRange(output, area).start)) [[unlikely]]
        {
            output = {};
            return error;
        }
    }

    output.packets = packets;
    return nullptr;
}

PS2_COLD_FUNC const char * ValidateAreaPackets(const Sections & sections, std::uint32_t area, const std::uint8_t * packets)
{
    const PacketRange range = AreaPacketRange(sections, area);

    if (Fnv1a32(packets, range.bytes) != sections.areas[area].packetChecksum) [[unlikely]]
    {
        return "area packet checksum mismatch";
    }

    const AreaRecord & record = sections.areas[area];

    for (std::uint32_t index = record.firstBatch; index < record.firstBatch + record.batchCount; ++index)
    {
        const BatchRecord & batch = sections.batches[index];

        if (const char * error = CheckPacket(packets + (batch.packetOffset - range.start), batch.packetQwords, batch)) [[unlikely]]
        {
            return error;
        }
    }

    return nullptr;
}

PS2_COLD_FUNC const char * ValidateResident(const std::uint8_t * file, std::uint32_t residentBytes, std::uint32_t bytes, Sections & output)
{
    output = {};

    if (residentBytes < kDirectoryBytes || residentBytes > bytes || bytes > kMaxFileBytes || (reinterpret_cast<std::uintptr_t>(file) & 15U) != 0)
        [[unlikely]]
    {
        return "truncated or misaligned world file";
    }

    if (Word(file) != kMagic || Half(file + 4) != kVersion || Half(file + 6) != kHeaderBytes || Half(file + 8) != kSectionCount ||
        Half(file + 10) != 0 || Word(file + 20) != kConverterVersion || Word(file + 24) > kMaxLightmapPages || !Zero(file + 28, 4)) [[unlikely]]
    {
        return "unsupported world header";
    }

    output.lightmapPages = Word(file + 24);

    if (Word(file + 12) != bytes || bytes % 16U != 0) [[unlikely]]
    {
        return "world file size mismatch";
    }

    // FNV-1a over the header and directory with the checksum field (bytes 16..19) read as zero.
    static constexpr std::uint8_t kZero[4] = {};
    const std::uint32_t checksum = Fnv1a32(file + 20, kDirectoryBytes - 20U, Fnv1a32(kZero, 4, Fnv1a32(file, 16)));

    if (checksum != Word(file + 16)) [[unlikely]]
    {
        return "world header checksum mismatch";
    }

    const std::uint8_t * sections[kSectionCount] = {};
    std::uint32_t sizes[kSectionCount] = {};
    std::uint32_t counts[kSectionCount] = {};
    std::uint32_t expected = kDirectoryBytes;

    // Every section but the packets lies in the resident part; the packets start where it ends.
    for (std::uint32_t section = 0; section < kSectionCount; ++section)
    {
        const std::uint8_t * record = file + kHeaderBytes + section * 16U;
        const std::uint32_t offset = Word(record);
        const std::uint32_t size = Word(record + 4);
        const std::uint32_t previousEnd = expected;
        const bool packets = section == kPacketsSection;
        const std::uint32_t limit = packets ? bytes : residentBytes;
        expected = Align(expected, packets ? kPacketAlignment : 16U);

        if (offset != expected || offset > limit || size > limit - offset || (packets && offset != residentBytes) ||
            !Zero(file + previousEnd, offset - previousEnd)) [[unlikely]]
        {
            return "world section out of place";
        }

        if (!packets && Fnv1a32(file + offset, size) != Word(record + 12)) [[unlikely]]
        {
            return "world section checksum mismatch";
        }

        counts[section] = Word(record + 8);

        if (kRecordBytes[section] != 0 && counts[section] * kRecordBytes[section] != size) [[unlikely]]
        {
            return "world section size mismatch";
        }

        sections[section] = packets ? nullptr : file + offset;
        sizes[section] = size;
        expected = offset + size;
    }

    // The bytes after the packets are zero padding to 16 (Validate checks them).
    if (Align(expected, 16U) != bytes) [[unlikely]]
    {
        return "trailing world bytes";
    }

    output.packetsOffset = residentBytes;

    const auto at = [](Section section)
    {
        return static_cast<std::uint32_t>(section);
    };

    output.strings = static_cast<const char *>(static_cast<const void *>(sections[at(Section::Strings)]));
    output.materials = Records<MaterialRecord>(sections[at(Section::Materials)]);
    output.areas = Records<AreaRecord>(sections[at(Section::Areas)]);
    output.surfaces = Records<SurfaceRecord>(sections[at(Section::Surfaces)]);
    output.portals = Records<PortalRecord>(sections[at(Section::Portals)]);
    output.portalPoints = Records<float>(sections[at(Section::PortalPoints)]);
    output.nodes = Records<NodeRecord>(sections[at(Section::Nodes)]);
    output.batches = Records<BatchRecord>(sections[at(Section::Batches)]);
    output.mirrorPositions = Records<std::int16_t>(sections[at(Section::MirrorPositions)]);
    output.mirrorIndices = Records<std::uint16_t>(sections[at(Section::MirrorIndices)]);
    output.materialCount = counts[at(Section::Materials)];
    output.areaCount = counts[at(Section::Areas)];
    output.surfaceCount = counts[at(Section::Surfaces)];
    output.portalCount = counts[at(Section::Portals)];
    output.portalPointCount = counts[at(Section::PortalPoints)];
    output.nodeCount = counts[at(Section::Nodes)];
    output.batchCount = counts[at(Section::Batches)];
    output.mirrorVertexCount = counts[at(Section::MirrorPositions)];
    output.mirrorIndexCount = counts[at(Section::MirrorIndices)];
    output.packetBytes = sizes[at(Section::Packets)];

    if (output.packetBytes != counts[at(Section::Packets)] * 16U || counts[at(Section::Strings)] != output.materialCount) [[unlikely]]
    {
        output = {};
        return "bad string or packet count";
    }

    // Canonical names: packed in order, each NUL-terminated, nothing left over.
    std::uint32_t stringEnd = 0;
    const std::uint32_t stringBytes = sizes[at(Section::Strings)];

    for (std::uint32_t index = 0; index < output.materialCount; ++index)
    {
        const MaterialRecord & material = output.materials[index];

        if (material.nameOffset != stringEnd || material.nameBytes == 0 || material.nameBytes >= stringBytes - stringEnd ||
            output.strings[stringEnd + material.nameBytes] != '\0') [[unlikely]]
        {
            output = {};
            return "bad material name";
        }

        for (std::uint32_t character = 0; character < material.nameBytes; ++character)
        {
            if (output.strings[stringEnd + character] == '\0') [[unlikely]]
            {
                output = {};
                return "bad material name";
            }
        }

        stringEnd += material.nameBytes + 1U;
    }

    if (stringEnd != stringBytes) [[unlikely]]
    {
        output = {};
        return "unused string bytes";
    }

    // The light layers before the records, whose layer batches name them: their records, their
    // lights' records, then the names packed in order.
    const std::uint8_t * const layers = sections[at(Section::Layers)];
    const std::uint32_t layerBytes = sizes[at(Section::Layers)];
    output.layerCount = counts[at(Section::Layers)];

    if (output.layerCount > 0xFFFFU || output.layerCount > layerBytes / sizeof(LayerRecord)) [[unlikely]]
    {
        output = {};
        return "bad world layer count";
    }

    output.layers = Records<LayerRecord>(layers);
    output.layerNames = static_cast<const char *>(static_cast<const void *>(layers));

    for (std::uint32_t index = 0; index < output.layerCount; ++index)
    {
        const LayerRecord & layer = output.layers[index];

        if (layer.firstLight != output.layerLightCount || layer.lightCount == 0 || layer.lightCount > 4096U || layer.lightClass < 1U ||
            layer.lightClass > 3U || layer.reserved != 0) [[unlikely]]
        {
            output = {};
            return "bad world layer record";
        }

        output.layerLightCount += layer.lightCount;
    }

    const std::uint32_t lightsAt = output.layerCount * static_cast<std::uint32_t>(sizeof(LayerRecord));

    if (output.layerLightCount > (layerBytes - lightsAt) / sizeof(LayerLightRecord)) [[unlikely]]
    {
        output = {};
        return "bad world layer light count";
    }

    output.layerLights = Records<LayerLightRecord>(layers + lightsAt);
    std::uint32_t layerNameEnd = lightsAt + output.layerLightCount * static_cast<std::uint32_t>(sizeof(LayerLightRecord));

    for (std::uint32_t index = 0; index < output.layerLightCount; ++index)
    {
        const LayerLightRecord & light = output.layerLights[index];
        std::uint32_t end = light.nameOffset;

        while (end < layerBytes && layers[end] != 0)
        {
            ++end;
        }

        if (light.nameOffset != layerNameEnd || end == light.nameOffset || end >= layerBytes || !Finite(light.color[0]) || !Finite(light.color[1]) ||
            !Finite(light.color[2])) [[unlikely]]
        {
            output = {};
            return "bad world layer light record";
        }

        layerNameEnd = end + 1U;
    }

    if (layerNameEnd != layerBytes) [[unlikely]]
    {
        output = {};
        return "unused world layer bytes";
    }

    if (const char * error = CheckRecords(output)) [[unlikely]]
    {
        output = {};
        return error;
    }

    // The entity GUIs' surfaces: records, then their entities' names packed in record order.
    const std::uint8_t * const guis = sections[at(Section::Guis)];
    const std::uint32_t guiBytes = sizes[at(Section::Guis)];
    output.guiCount = counts[at(Section::Guis)];

    if (output.guiCount > guiBytes / sizeof(GuiRecord)) [[unlikely]]
    {
        output = {};
        return "bad world GUI count";
    }

    output.guis = Records<GuiRecord>(guis);
    output.guiNames = static_cast<const char *>(static_cast<const void *>(guis));
    std::uint32_t guiNameEnd = output.guiCount * static_cast<std::uint32_t>(sizeof(GuiRecord));

    for (std::uint32_t index = 0; index < output.guiCount; ++index)
    {
        const GuiRecord & gui = output.guis[index];
        std::uint32_t end = gui.nameOffset;
        bool finite = true;

        for (std::uint32_t row = 0; row < 4; ++row)
        {
            finite = finite && Finite(gui.rows[row][0]) && Finite(gui.rows[row][1]) && Finite(gui.rows[row][2]);
        }

        while (end < guiBytes && guis[end] != 0)
        {
            ++end;
        }

        if (gui.nameOffset != guiNameEnd || end == gui.nameOffset || end >= guiBytes || gui.gui < 1U || gui.gui > 3U || !finite ||
            gui.reserved[0] != 0 || gui.reserved[1] != 0) [[unlikely]]
        {
            output = {};
            return "bad world GUI record";
        }

        guiNameEnd = end + 1U;
    }

    if (guiNameEnd != guiBytes) [[unlikely]]
    {
        output = {};
        return "unused world GUI bytes";
    }

    // The probes: the head (grids, probes, shares), a grid per area, the probes, their shares.
    const std::uint8_t * const probes = sections[at(Section::Probes)];
    const std::uint32_t probeBytes = sizes[at(Section::Probes)];

    if (probeBytes < 16U) [[unlikely]]
    {
        output = {};
        return "truncated world probes";
    }

    const std::uint32_t gridCount = Word(probes);
    output.probeCount = Word(probes + 4);
    output.probeShareCount = Word(probes + 8);

    if ((gridCount != 0 && gridCount != output.areaCount) || output.probeCount != counts[at(Section::Probes)] || Word(probes + 12) != 0 ||
        output.probeCount > probeBytes / sizeof(ProbeRecord) || output.probeShareCount > probeBytes / sizeof(ProbeShareRecord) ||
        probeBytes != 16U + gridCount * sizeof(ProbeGridRecord) + output.probeCount * sizeof(ProbeRecord) + output.probeShareCount * sizeof(ProbeShareRecord))
        [[unlikely]]
    {
        output = {};
        return "bad world probe counts";
    }

    const std::uint32_t probesAt = 16U + gridCount * static_cast<std::uint32_t>(sizeof(ProbeGridRecord));
    output.probeGrids = gridCount != 0 ? Records<ProbeGridRecord>(probes + 16) : nullptr;
    output.probes = Records<ProbeRecord>(probes + probesAt);
    output.probeShares = Records<ProbeShareRecord>(probes + probesAt + output.probeCount * static_cast<std::uint32_t>(sizeof(ProbeRecord)));
    std::uint32_t nextProbe = 0;
    std::uint32_t nextShare = 0;

    for (std::uint32_t index = 0; index < gridCount; ++index)
    {
        const ProbeGridRecord & grid = output.probeGrids[index];

        if (grid.firstProbe != nextProbe || grid.probeCount > output.probeCount - nextProbe || !Finite(grid.spacing) || !(grid.spacing > 0.0f) ||
            !Finite(grid.origin[0]) || !Finite(grid.origin[1]) || !Finite(grid.origin[2]) || grid.reserved[0] != 0 || grid.reserved[1] != 0 ||
            grid.reserved[2] != 0 || grid.reserved[3] != 0 || grid.reserved[4] != 0) [[unlikely]]
        {
            output = {};
            return "bad world probe grid";
        }

        for (std::uint32_t probe = grid.firstProbe; probe < grid.firstProbe + grid.probeCount; ++probe)
        {
            const ProbeRecord & record = output.probes[probe];

            if ((probe != grid.firstProbe && record.cell <= output.probes[probe - 1U].cell) || record.firstShare != nextShare ||
                record.shareCount > output.probeShareCount - nextShare) [[unlikely]]
            {
                output = {};
                return "bad world probe";
            }

            nextShare += record.shareCount;
        }

        nextProbe += grid.probeCount;
    }

    if (nextProbe != output.probeCount || nextShare != output.probeShareCount) [[unlikely]]
    {
        output = {};
        return "unused world probes";
    }

    for (std::uint32_t index = 0; index < output.probeShareCount; ++index)
    {
        const ProbeShareRecord & share = output.probeShares[index];

        if (share.layer >= output.layerCount || share.reserved[0] != 0 || share.reserved[1] != 0 || share.reserved[2] != 0) [[unlikely]]
        {
            output = {};
            return "bad world probe share";
        }
    }

    // The merged entities: records, then their names packed in record order, name before model.
    const std::uint8_t * const entities = sections[at(Section::Entities)];
    const std::uint32_t entityBytes = sizes[at(Section::Entities)];
    const std::uint32_t entityCount = counts[at(Section::Entities)];

    if (entityCount > entityBytes / sizeof(EntityRecord)) [[unlikely]]
    {
        output = {};
        return "bad world entity count";
    }

    output.entities = Records<EntityRecord>(entities);
    output.entityNames = static_cast<const char *>(static_cast<const void *>(entities));
    output.entityCount = entityCount;
    std::uint32_t nameEnd = entityCount * static_cast<std::uint32_t>(sizeof(EntityRecord));

    // A name starting where the last one ended, not empty, NUL-terminated inside the section.
    const auto Name = [&](std::uint32_t offset)
    {
        std::uint32_t end = offset;

        while (end < entityBytes && entities[end] != 0)
        {
            ++end;
        }

        const bool valid = offset == nameEnd && end > offset && end < entityBytes;
        nameEnd = end + 1U;
        return valid;
    };

    for (std::uint32_t index = 0; index < entityCount; ++index)
    {
        const EntityRecord & entity = output.entities[index];
        bool finite = true;

        for (std::uint32_t component = 0; component < 3; ++component)
        {
            finite = finite && Finite(entity.origin[component]) && Finite(entity.axis[component][0]) && Finite(entity.axis[component][1]) &&
                     Finite(entity.axis[component][2]);
        }

        // A drawn entity's surfaces lie in its area; a merged one names none.
        const bool drawn = (entity.flags & kEntityDrawn) != 0;
        const AreaRecord * area = drawn && entity.area < output.areaCount ? &output.areas[entity.area] : nullptr;
        const bool range = drawn ? area != nullptr && entity.surfaceCount != 0 && (entity.flags & kEntityPartial) == 0 &&
                                       entity.firstSurface >= area->firstSurface && entity.surfaceCount <= area->surfaceCount &&
                                       entity.firstSurface - area->firstSurface <= area->surfaceCount - entity.surfaceCount
                                 : entity.area == 0 && entity.firstSurface == 0 && entity.surfaceCount == 0;

        // Only a whole merge folds.
        const bool fold = (entity.flags & kEntityFolded) == 0 || (entity.flags & (kEntityPartial | kEntityDrawn)) == 0;

        if ((entity.flags & ~(kEntityPartial | kEntityDrawn | kEntityFolded)) != 0 || entity.surfaces == 0 || entity.reserved != 0 || !range ||
            !fold || !finite || !Name(entity.nameOffset) || !Name(entity.modelOffset)) [[unlikely]]
        {
            output = {};
            return "bad world entity record";
        }
    }

    if (nameEnd != entityBytes) [[unlikely]]
    {
        output = {};
        return "unused world entity bytes";
    }

    return nullptr;
}

} // namespace ps2::renderer::world

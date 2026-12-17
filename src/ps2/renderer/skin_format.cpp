// ================================================================================================
// File: skin_format.cpp
// Brief: Validate a cooked D3SK skinned mesh in place: header, directory, checksums, records and every
// batch packet's VIFcodes (see skin_format.h).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/skin_format.h"

#include "ps2/fnv.h"
#include "ps2/renderer/vif.h"

#include <bit> // not ps2/math: the host skin tests compile this file too

namespace ps2::renderer::skin
{
namespace
{

static constexpr std::uint32_t kRecordBytes[kSectionCount] = { 0, sizeof(SurfaceRecord), sizeof(BatchRecord), 1, 0, 2, sizeof(BumpSurfaceRecord),
                                                                sizeof(BumpFitRecord), kBumpPaletteEntries * sizeof(BumpEntry) };
static constexpr std::uint32_t kPacketsSection = static_cast<std::uint32_t>(Section::Packets);

std::uint32_t Word(const std::uint8_t * bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) | (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

std::uint32_t Half(const std::uint8_t * bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8);
}

std::int32_t SignedHalf(const std::uint8_t * bytes)
{
    return static_cast<std::int16_t>(Half(bytes));
}

bool Finite(float value)
{
    return value == value && value - value == 0.0f;
}

// Every unpack of a batch is relative to TOPS: VIF1 alternates the two input halves.
constexpr std::uint32_t Unpack(dma::UnpackFormat format, std::uint32_t count, std::uint32_t address, bool unsignedExtend)
{
    return dma::VifUnpack(format, count, address, true, unsignedExtend);
}

template<typename T>
const T * Records(const std::uint8_t * bytes)
{
    return static_cast<const T *>(static_cast<const void *>(bytes));
}

// The packet the cook writes for this record, VIFcode for VIFcode (src/tools/assets/skin.cpp).
const char * CheckPacket(const std::uint8_t * packet, const BatchRecord & batch)
{
    const std::uint32_t words = 4U * batch.packetQwords;
    const std::uint32_t count = batch.vertexCount;
    const std::uint32_t entries = batch.entryCount;
    const std::uint32_t entryQwords = (entries + 3U) / 4U;
    const std::uint32_t base = kHeaderQwords + entryQwords;

    if (count == 0 || count > kMaxBatchVertices || batch.paletteCount == 0 || batch.paletteCount > kMaxPaletteJoints || entries == 0 ||
        entries % 3U != 0 || PaletteBase(batch) + kPaletteJointQwords * batch.paletteCount > kBatchQwords) [[unlikely]]
    {
        return "batch exceeds the VU1 input half";
    }

    if (!Finite(batch.positionOffset[0]) || !Finite(batch.positionOffset[1]) || !Finite(batch.positionOffset[2]) || !Finite(batch.uvOffset[0]) ||
        !Finite(batch.uvOffset[1]) || !(batch.positionScale > 0.0f) || !Finite(batch.positionScale) || !(batch.uvScale > 0.0f) ||
        !Finite(batch.uvScale)) [[unlikely]]
    {
        return "bad batch dequantisation";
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

    if (Word(header) != std::bit_cast<std::uint32_t>(batch.positionOffset[0]) || Word(header + 4) != std::bit_cast<std::uint32_t>(batch.positionOffset[1]) ||
        Word(header + 8) != std::bit_cast<std::uint32_t>(batch.positionOffset[2]) || Word(header + 12) != entryQwords ||
        Word(header + 16) != std::bit_cast<std::uint32_t>(batch.positionScale) || Word(header + 20) != std::bit_cast<std::uint32_t>(batch.uvScale) ||
        Word(header + 24) != std::bit_cast<std::uint32_t>(batch.uvOffset[0]) || Word(header + 28) != std::bit_cast<std::uint32_t>(batch.uvOffset[1])) [[unlikely]]
    {
        return "VU header disagrees with the batch record";
    }

    at += 8U;

    if (!take(Unpack(dma::UnpackFormat::V4_16, entryQwords, kHeaderQwords, true)) || at + 2U * entryQwords > words) [[unlikely]]
    {
        return "bad entry unpack";
    }

    for (std::uint32_t index = 0; index < entryQwords * 4U; ++index)
    {
        const std::uint32_t entry = Half(packet + 4U * at + 2U * index);
        const std::uint32_t offset = entry & ~kEntryAdc;
        const bool adc = (entry & kEntryAdc) != 0;

        if (index >= entries)
        {
            if (entry != (kEntryAdc | base)) [[unlikely]]
            {
                return "bad entry padding";
            }

            continue;
        }

        if (offset < base || (offset - base) % kVertexQwords != 0 || (offset - base) / kVertexQwords >= count) [[unlikely]]
        {
            return "entry out of range";
        }

        // A list: the first two corners of every triangle carry ADC, the third closes it.
        if (adc != (index % 3U != 2U)) [[unlikely]]
        {
            return "malformed triangle list";
        }
    }

    at += 2U * entryQwords;

    if (!take(dma::VifStcycl(kVertexQwords, 1U)) || !take(Unpack(dma::UnpackFormat::V4_16, count, base, false)) || at + 2U * count > words) [[unlikely]]
    {
        return "bad position unpack";
    }

    const std::uint8_t * const positions = packet + 4U * at;
    at += 2U * count;

    if (!take(Unpack(dma::UnpackFormat::V4_16, count, base + 1U, false)) || at + 2U * count > words) [[unlikely]]
    {
        return "bad UV unpack";
    }

    const std::uint8_t * const uvs = packet + 4U * at;
    at += 2U * count;

    if (!take(Unpack(dma::UnpackFormat::V4_8, count, base + 2U, true)) || at + count > words) [[unlikely]]
    {
        return "bad joint unpack";
    }

    const std::uint8_t * const joints = packet + 4U * at;
    at += count;

    if (joints != packet + 4U * PacketJointWords(batch)) [[unlikely]]
    {
        return "joint bytes away from their place";
    }

    for (std::uint32_t vertex = 0; vertex < count; ++vertex)
    {
        // Weights 0..kWeightOne, the fourth (1 less the others) too.
        const std::int32_t w0 = SignedHalf(positions + 8U * vertex + 6U);
        const std::int32_t w1 = SignedHalf(uvs + 8U * vertex + 4U);
        const std::int32_t w2 = SignedHalf(uvs + 8U * vertex + 6U);
        const std::int32_t sum = w0 + w1 + w2;

        if (w0 < 0 || w1 < 0 || w2 < 0 || sum > static_cast<std::int32_t>(kWeightOne)) [[unlikely]]
        {
            return "bad vertex weights";
        }

        for (std::uint32_t slot = 0; slot < 4; ++slot)
        {
            const std::uint32_t offset = joints[4U * vertex + slot];

            if (offset % kPaletteJointQwords != 0 || offset / kPaletteJointQwords >= batch.paletteCount) [[unlikely]]
            {
                return "vertex joint outside the palette";
            }
        }
    }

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

const char * CheckRecords(Sections & s)
{
    if (s.stringBytes == 0 || s.strings[s.stringBytes - 1U] != '\0') [[unlikely]]
    {
        return "unterminated strings";
    }

    for (std::uint32_t index = 0; index < s.paletteCount; ++index)
    {
        if (s.palette[index] >= s.jointCount) [[unlikely]]
        {
            return "palette joint out of range";
        }
    }

    std::uint32_t nextBatch = 0;

    for (std::uint32_t index = 0; index < s.surfaceCount; ++index)
    {
        const SurfaceRecord & surface = s.surfaces[index];

        if (surface.materialOffset >= s.stringBytes || (surface.flags & ~(kSurfaceEyeball | kSurfaceBumped)) != 0 || surface.firstBatch != nextBatch ||
            surface.batchCount == 0 || surface.batchCount > s.batchCount - surface.firstBatch) [[unlikely]]
        {
            return "surface batches out of order";
        }

        nextBatch += surface.batchCount;
    }

    if (nextBatch != s.batchCount) [[unlikely]]
    {
        return "batches no surface holds";
    }

    // The bump records: one per bumped surface, ascending, each with a fit per batch in order.
    std::uint32_t nextFit = 0;
    std::uint32_t bumpIndex = 0;

    for (std::uint32_t index = 0; index < s.surfaceCount; ++index)
    {
        const SurfaceRecord & surface = s.surfaces[index];

        if ((surface.flags & kSurfaceBumped) == 0)
        {
            continue;
        }

        const BumpSurfaceRecord * bump = bumpIndex < s.bumpSurfaceCount ? &s.bumpSurfaces[bumpIndex] : nullptr;

        if (bump == nullptr || bump->surface != index || bump->firstFit != nextFit || bump->layers == 0 || bump->layers > kMaxBumpLayers ||
            bump->width == 0 || bump->width > kMaxBumpExtent || bump->height == 0 || bump->height > kMaxBumpExtent || bump->pad != 0 ||
            surface.batchCount > s.bumpFitCount - nextFit) [[unlikely]]
        {
            return "bump surface record out of range";
        }

        for (std::uint32_t fit = nextFit; fit < nextFit + surface.batchCount; ++fit)
        {
            const BumpFitRecord & record = s.bumpFits[fit];
            bool valid = record.layer < bump->layers;

            for (std::uint32_t entry = 0; entry < 9U; ++entry)
            {
                valid = valid && Finite(record.matrix[entry]) && record.matrix[entry] >= -1.01f && record.matrix[entry] <= 1.01f;
            }

            if (!valid) [[unlikely]]
            {
                return "bump fit out of range";
            }
        }

        const BumpEntry * palette = s.bumpPalettes + kBumpPaletteEntries * bumpIndex;

        for (std::uint32_t entry = 0; entry < kBumpPaletteEntries; ++entry)
        {
            if (palette[entry].pad != 0) [[unlikely]]
            {
                return "bump palette entry out of range";
            }
        }

        nextFit += surface.batchCount;
        ++bumpIndex;
    }

    if (bumpIndex != s.bumpSurfaceCount || nextFit != s.bumpFitCount) [[unlikely]]
    {
        return "bump records no surface holds";
    }

    std::uint32_t nextPacket = 0;
    std::uint32_t nextVertex = 0;
    std::uint32_t surfaceIndex = 0;

    for (std::uint32_t index = 0; index < s.batchCount; ++index)
    {
        const BatchRecord & batch = s.batches[index];

        while (index >= s.surfaces[surfaceIndex].firstBatch + s.surfaces[surfaceIndex].batchCount)
        {
            ++surfaceIndex;
        }

        // A bumped surface's batch names its light slot; any other has no bump bits.
        const bool bumped = (s.surfaces[surfaceIndex].flags & kSurfaceBumped) != 0;
        const bool padValid = bumped ? (batch.pad & ~(kBatchBumped | kBatchLightSlotMask)) == 0 && (batch.pad & kBatchBumped) != 0 &&
                                           (batch.pad & kBatchLightSlotMask) < batch.paletteCount
                                     : batch.pad == 0;

        if (batch.packetOffset != nextPacket || batch.packetQwords == 0 || 16U * batch.packetQwords > s.packetBytes - batch.packetOffset ||
            batch.firstPalette > s.paletteCount || batch.paletteCount > s.paletteCount - batch.firstPalette || !padValid ||
            batch.firstVertex != nextVertex || batch.vertexCount > s.vertexNumberCount - batch.firstVertex) [[unlikely]]
        {
            return "batch record out of range";
        }

        nextVertex += batch.vertexCount;

        if (const char * error = CheckPacket(s.packets + batch.packetOffset, batch)) [[unlikely]]
        {
            return error;
        }

        nextPacket += 16U * batch.packetQwords;
    }

    if (nextPacket != s.packetBytes || nextVertex != s.vertexNumberCount) [[unlikely]]
    {
        return "packet bytes or vertex numbers no batch holds";
    }

    return nullptr;
}

} // namespace

PS2_COLD_FUNC const char * Validate(const std::uint8_t * file, std::uint32_t bytes, Sections & output)
{
    output = {};

    if (bytes < kDirectoryBytes || bytes > kMaxFileBytes || (reinterpret_cast<std::uintptr_t>(file) & 15U) != 0) [[unlikely]]
    {
        return "truncated, oversized or misaligned skin file";
    }

    if (Word(file) != kMagic || Word(file + 4) != kVersion || Word(file + 8) != kConverterVersion || Word(file + 12) != bytes) [[unlikely]]
    {
        return "not a version 4 skin file of this size";
    }

    Sections s;
    s.jointCount = Word(file + 16);
    s.surfaceCount = Word(file + 20);
    s.batchCount = Word(file + 24);
    s.paletteCount = Word(file + 28);

    if (s.jointCount == 0 || s.jointCount > kMaxJoints || s.surfaceCount == 0 || s.batchCount == 0) [[unlikely]]
    {
        return "bad skin counts";
    }

    const std::uint8_t * sections[kSectionCount] = {};
    std::uint32_t sizes[kSectionCount] = {};
    std::uint32_t end = kDirectoryBytes;

    for (std::uint32_t index = 0; index < kSectionCount; ++index)
    {
        const std::uint8_t * entry = file + kHeaderBytes + 16U * index;
        const std::uint32_t offset = Word(entry);
        const std::uint32_t size = Word(entry + 4);
        const std::uint32_t count = Word(entry + 8);
        const std::uint32_t alignment = index == kPacketsSection ? kPacketAlignment : 16U;

        if (offset < end || offset % alignment != 0 || offset > bytes || size > bytes - offset) [[unlikely]]
        {
            return "skin section out of range";
        }

        // The bump sections' counts are their own (the palettes', the bump surfaces': checked below).
        const std::uint32_t expected[kSectionCount] = { size, s.surfaceCount, s.batchCount, s.paletteCount, size / 16U, size / 2U, count, count, count };

        if (count != expected[index] || (kRecordBytes[index] != 0 && size != count * kRecordBytes[index]) ||
            (index == kPacketsSection && size % 16U != 0)) [[unlikely]]
        {
            return "skin section size disagrees with its count";
        }

        if (Fnv1a32(file + offset, size) != Word(entry + 12)) [[unlikely]]
        {
            return "skin section checksum mismatch";
        }

        for (std::uint32_t pad = end; pad < offset; ++pad)
        {
            if (file[pad] != 0) [[unlikely]]
            {
                return "bad skin padding";
            }
        }

        sections[index] = file + offset;
        sizes[index] = size;
        end = offset + size;
    }

    for (std::uint32_t pad = end; pad < bytes; ++pad)
    {
        if (file[pad] != 0) [[unlikely]]
        {
            return "trailing skin bytes";
        }
    }

    s.strings = static_cast<const char *>(static_cast<const void *>(sections[0]));
    s.stringBytes = sizes[0];
    s.surfaces = Records<SurfaceRecord>(sections[1]);
    s.batches = Records<BatchRecord>(sections[2]);
    s.palette = sections[3];
    s.packets = sections[4];
    s.packetBytes = sizes[4];
    s.vertexNumbers = Records<std::uint16_t>(sections[5]);
    s.vertexNumberCount = sizes[5] / 2U;
    s.bumpSurfaces = Records<BumpSurfaceRecord>(sections[6]);
    s.bumpSurfaceCount = sizes[6] / sizeof(BumpSurfaceRecord);
    s.bumpFits = Records<BumpFitRecord>(sections[7]);
    s.bumpFitCount = sizes[7] / sizeof(BumpFitRecord);
    s.bumpPalettes = Records<BumpEntry>(sections[8]);

    if (sizes[8] != s.bumpSurfaceCount * kBumpPaletteEntries * sizeof(BumpEntry)) [[unlikely]]
    {
        return "bump palettes disagree with the bump surfaces";
    }

    if (const char * error = CheckRecords(s)) [[unlikely]]
    {
        return error;
    }

    output = s;
    return nullptr;
}

} // namespace ps2::renderer::skin

// ================================================================================================
// File: capture.cpp
// Brief: Reverse the owned VIF1/GS bus only for bounded row transfers, restoring it on every failure.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/renderer/capture.h"
#include "ps2/renderer/pipeline_wait.h"
#include "ps2/renderer/render_system.h"
#include "ps2/system/heap.h"

#include <idlib/precompiled.h>
#include <cstdio>
#include <dma.h>
#include <gs_gp.h>
#include <gs_psm.h>
#include <kernel.h>
#include <vif_codes.h>

namespace ps2::renderer::gs
{
namespace
{

// The widest frame buffer (system::video) and the PSMCT16 rows of it a strip holds; narrower
// buffers and PSMCT32 pixels fill the same strip in other row counts (StripRows).
static constexpr int kMaxWidth = 640;
static constexpr int kStripRows = 25;
static constexpr u32 kDmaStart = 1U << 8;
static constexpr u32 kDmacSuspend = 1U << 16;
static constexpr u32 kVifDirection = 1U << 23;
static constexpr u32 kVifFifoCount = 0x1FU << 24;
static constexpr u32 kPath3VifMask = 1U << 1;
static constexpr u64 kFinish = 1U << 1;
static constexpr u64 kFinishMask = 1U << 9;
static constexpr u32 kTimeoutCycles = 294912000U;

// Strips live on the heap only while a capture runs: kStripRows PSMCT16 rows of the widest buffer
// (80 KiB with their BGR bytes), or fewer when no block that large is free (a heap near its edge, as a
// debug map walk's is), down to the two rows a 640-wide PSMCT32 row needs. The receive target starts the
// allocation and fills whole cache lines, and a stalled receive is stopped by RecoverPipeline before
// release.
static constexpr int kStripRowChoices[] = { kStripRows, 12, 6, 2 };

struct Strip
{
    u8 * pixels;
    u8 * bgr;
    u32 pixelBytes;
};

constexpr u32 StripPixelBytes(int rows)
{
    return static_cast<u32>(kMaxWidth * rows) * sizeof(u16);
}

static_assert(StripPixelBytes(kStripRows) % 64 == 0 && StripPixelBytes(2) % 64 == 0 && StripPixelBytes(12) % 64 == 0 && StripPixelBytes(6) % 64 == 0);

// PSMCT16 and PSMCT16S hold the same pixel bits; only their VRAM arrangement differs, which the
// transfer undoes.
ID_FORCE_INLINE bool Readable(const gs::FramebufferInfo & frame)
{
    return frame.pixelFormat == GS_PSM_16 || frame.pixelFormat == GS_PSM_16S || frame.pixelFormat == GS_PSM_32;
}

ID_FORCE_INLINE int PixelBytes(const gs::FramebufferInfo & frame)
{
    return frame.pixelFormat == GS_PSM_32 ? 4 : 2;
}

ID_FORCE_INLINE int StripRows(const Strip & strip, const gs::FramebufferInfo & frame)
{
    return static_cast<int>(strip.pixelBytes) / (frame.width * PixelBytes(frame));
}

alignas(64) static u64 s_request[16];
alignas(64) static u32 s_restorePath3[16];
static bool s_active = false;

#if PS2_D3BFG_TESTS
static bool s_injectReadbackTimeout = false;
#endif // PS2_D3BFG_TESTS

template<typename Ready>
bool TryWait(Ready ready, const char * name)
{
    const u32 start = gs::ReadCycles();
    while (!ready())
    {
        if (gs::ReadCycles() - start >= kTimeoutCycles)
        {
            Log(LogLevel::Error, "GS capture timeout: %s; D1_CHCR=%08x VIF1_STAT=%08x GIF_STAT=%08x CSR=%08llx",
                name, *R_EE_D1_CHCR, *R_EE_VIF1_STAT, *R_EE_GIF_STAT, *GS_REG_CSR);
            return false;
        }
    }
    return true;
}

struct SavedPipeline
{
    u64 imr;
    u64 busDirection;
    u32 vifDirection;
    u32 channelControl;
    u32 gifMode;
};

void RestoreDirection(const SavedPipeline & saved)
{
    *R_EE_VIF1_STAT = saved.vifDirection;
    *GS_REG_BUSDIR = saved.busDirection;
    EE_SYNCL();
}

PS2_COLD_FUNC void RecoverPipeline(const SavedPipeline & saved)
{
    // ps2sdk's MPEG path suspends the DMAC before clearing an active channel's STR.
    // Keep other channels' global suspend and interrupt state intact around that operation.
    const int interrupts = DIntr();
    const u32 enable = *R_EE_D_ENABLER;
    *R_EE_D_ENABLEW = enable | kDmacSuspend;
    EE_SYNCL();
    *R_EE_D1_CHCR &= ~kDmaStart;
    *R_EE_D1_QWC = 0;
    EE_SYNCL();
    *R_EE_D_ENABLEW = enable;
    if (interrupts != 0)
    {
        EIntr();
    }

    // No frame or PATH3 upload is in flight here. Discard incomplete capture commands
    // rather than let a delayed DIRECT turn the bus around after its caller returned.
    *R_EE_VIF1_FBRST = 1;
    *R_EE_VIF1_FBRST = 0;
    *R_EE_GIF_CTRL = 1;
    *R_EE_GIF_CTRL = 0;
    *R_EE_GIF_MODE = saved.gifMode;
    RestoreDirection(saved);
    *R_EE_D1_CHCR = saved.channelControl;
    *GS_REG_CSR = kFinish;
    GsPutIMR(saved.imr);
    EE_SYNCP();
}

PS2_COLD_FUNC bool ReadRows(Strip & strip, const gs::FramebufferInfo & frame, int y, int rows)
{
    PS2_Assert(y >= 0 && rows > 0 && rows <= StripRows(strip, frame) && y + rows <= frame.height);

    // Every supported width is a whole number of 64-pixel GS blocks, so neither the request nor
    // the target shares a cache line with unrelated data. Both DMA channels must already have drained.
    if (frame.width <= 0 || frame.width > kMaxWidth || frame.width % 64 != 0 || !Readable(frame) ||
        y < 0 || rows <= 0 ||
        rows > StripRows(strip, frame) || y > frame.height - rows ||
        (*R_EE_D1_CHCR & kDmaStart) != 0 || (*R_EE_D2_CHCR & kDmaStart) != 0 ||
        (*R_EE_VIF1_STAT & (kVifDirection | kVifFifoCount)) != 0 ||
        (*GS_REG_BUSDIR & 1U) != 0 || (*R_EE_GIF_STAT & kPath3VifMask) != 0)
    {
        Log(LogLevel::Error, "GS capture requires an idle forward, unmasked pipeline");
        return false;
    }

    const SavedPipeline saved = {
        GsGetIMR(), *GS_REG_BUSDIR & 1U, *R_EE_VIF1_STAT & kVifDirection,
        *R_EE_D1_CHCR, *R_EE_GIF_MODE
    };

    const int bytes = frame.width * rows * PixelBytes(frame);
    u32 * const codes = static_cast<u32 *>(static_cast<void *>(s_request));

    codes[0] = VIF_CODE(0, 0, VIF_CMD_NOP, 0);
    codes[1] = VIF_CODE(0x8000, 0, VIF_CMD_MSKPATH3, 0);
    codes[2] = VIF_CODE(0, 0, VIF_CMD_FLUSHA, 0);
    codes[3] = VIF_CODE(6, 0, VIF_CMD_DIRECT, 0);
    s_request[2] = GIF_SET_TAG(5, 1, 0, 0, GIF_FLG_PACKED, 1);
    s_request[3] = GIF_REG_AD;
    s_request[4] = GS_SET_BITBLTBUF(frame.address >> 6, frame.width >> 6, frame.pixelFormat, 0, 0, frame.pixelFormat);
    s_request[5] = GS_REG_BITBLTBUF;
    s_request[6] = GS_SET_TRXPOS(0, y, 0, 0, 0);
    s_request[7] = GS_REG_TRXPOS;
    s_request[8] = GS_SET_TRXREG(frame.width, rows);
    s_request[9] = GS_REG_TRXREG;
    s_request[10] = 0;
    s_request[11] = GS_REG_FINISH;
    s_request[12] = GS_SET_TRXDIR(1);
    s_request[13] = GS_REG_TRXDIR;
    s_restorePath3[0] = VIF_CODE(0, 0, VIF_CMD_MSKPATH3, 0);
    s_restorePath3[1] = s_restorePath3[2] = s_restorePath3[3] = VIF_CODE(0, 0, VIF_CMD_NOP, 0);

    GsPutIMR(saved.imr | kFinishMask);
    *GS_REG_CSR = kFinish;
    const bool requested = dma_channel_send_normal(DMA_CHANNEL_VIF1, s_request, 7, 0, 0) == 0 &&
                           TryWait([] { return (*R_EE_D1_CHCR & kDmaStart) == 0; }, "request DMA") &&
                           TryWait([] { return (*GS_REG_CSR & kFinish) != 0; }, "request FINISH") &&
                           TryWait([] { return (*R_EE_VIF1_STAT & kVifFifoCount) == 0; }, "request FIFO");
    if (!requested)
    {
        RecoverPipeline(saved);
        return false;
    }

    *R_EE_VIF1_STAT = kVifDirection;
    *GS_REG_BUSDIR = GS_SET_BUSDIR(1);
    EE_SYNCL();
    void * const end = static_cast<u8 *>(static_cast<void *>(strip.pixels)) + bytes;
    SyncDCache(strip.pixels, end);
    bool injected = false;

#if PS2_D3BFG_TESTS
    injected = s_injectReadbackTimeout;
    s_injectReadbackTimeout = false;
#endif // PS2_D3BFG_TESTS

    const bool received = dma_channel_receive_normal(DMA_CHANNEL_VIF1, strip.pixels, bytes, 0, 0) == 0 &&
                          TryWait([injected] { return !injected && (*R_EE_D1_CHCR & kDmaStart) == 0; }, "receive DMA");
    if (!received)
    {
        RecoverPipeline(saved);
        return false;
    }

    InvalidDCache(strip.pixels, end);
    RestoreDirection(saved);
    *GS_REG_CSR = kFinish;

    const bool restored = dma_channel_send_normal(DMA_CHANNEL_VIF1, s_restorePath3, 1, 0, 0) == 0 &&
                          TryWait([] { return (*R_EE_D1_CHCR & kDmaStart) == 0; }, "PATH3 restore DMA") &&
                          TryWait([] { return (*R_EE_GIF_STAT & kPath3VifMask) == 0; }, "PATH3 restore") &&
                          TryWait([] { return (*R_EE_VIF1_STAT & kVifFifoCount) == 0; }, "PATH3 restore FIFO");
    if (!restored)
    {
        RecoverPipeline(saved);
        return false;
    }

    *R_EE_D1_CHCR = saved.channelControl;
    GsPutIMR(saved.imr);
    return true;
}

PS2_COLD_FUNC void ToBgr(Strip & strip, const gs::FramebufferInfo & frame, int count)
{
    if (frame.pixelFormat == GS_PSM_32)
    {
        // PSMCT32 holds R, G, B and A bytes in that order; the alpha byte is dropped.
        for (int i = 0; i < count; ++i)
        {
            strip.bgr[i * 3] = strip.pixels[i * 4 + 2];
            strip.bgr[i * 3 + 1] = strip.pixels[i * 4 + 1];
            strip.bgr[i * 3 + 2] = strip.pixels[i * 4];
        }

        return;
    }

    const u16 * const pixels = static_cast<const u16 *>(static_cast<const void *>(strip.pixels));

    for (int i = 0; i < count; ++i)
    {
        const u32 r = pixels[i] & 31U;
        const u32 g = (pixels[i] >> 5) & 31U;
        const u32 b = (pixels[i] >> 10) & 31U;
        // Repeat the upper bits when expanding RGB5, so the maximum remains 255.
        strip.bgr[i * 3] = static_cast<u8>((b << 3) | (b >> 2));
        strip.bgr[i * 3 + 1] = static_cast<u8>((g << 3) | (g >> 2));
        strip.bgr[i * 3 + 2] = static_cast<u8>((r << 3) | (r >> 2));
    }
}

PS2_COLD_FUNC bool WriteFrame(std::FILE * file, Strip & strip, const gs::FramebufferInfo & frame)
{
    u8 header[18] = {};
    header[2] = 2;
    header[12] = static_cast<u8>(frame.width & 255);
    header[13] = static_cast<u8>(frame.width >> 8);
    header[14] = static_cast<u8>(frame.height & 255);
    header[15] = static_cast<u8>(frame.height >> 8);
    header[16] = 24;
    header[17] = 0x20; // Top-down rows, matching native GS coordinates.

    if (std::fwrite(header, 1, sizeof(header), file) != sizeof(header))
    {
        return false;
    }

    const int stripRows = StripRows(strip, frame);

    for (int y = 0; y < frame.height; y += stripRows)
    {
        const int rows = frame.height - y < stripRows ? frame.height - y : stripRows;
        if (!ReadRows(strip, frame, y, rows))
        {
            return false;
        }

        const int count = frame.width * rows;
        ToBgr(strip, frame, count);

        const size_t bytes = static_cast<size_t>(count) * 3U;
        if (std::fwrite(strip.bgr, 1, bytes, file) != bytes)
        {
            return false;
        }
    }

    return std::ferror(file) == 0;
}

PS2_COLD_FUNC bool CaptureFrame(const char * path, const gs::FramebufferInfo & frame)
{
    if (frame.width <= 0 || frame.width > kMaxWidth || frame.width % 64 != 0 || frame.height <= 0 || frame.height > 512 || !Readable(frame))
    {
        Log(LogLevel::Error, "GS capture supports only PSMCT16, PSMCT16S and PSMCT32 frame buffers up to %d pixels wide", kMaxWidth);
        return false;
    }

    // Allocate before opening, so running out of memory leaves no partial file behind: the largest strip
    // a free block holds.
    Strip strip = {};
    u8 * block = nullptr;

    for (const int rows : kStripRowChoices)
    {
        const u32 pixelBytes = StripPixelBytes(rows);
        block = static_cast<u8 *>(system::heap::TryAlloc(pixelBytes + static_cast<u32>(kMaxWidth * rows * 3), TAG_RENDER, 64));

        if (block != nullptr)
        {
            strip = { block, block + pixelBytes, pixelBytes };

            if (rows != kStripRows)
            {
                Log(LogLevel::Warning, "GS capture reads %d-row strips: no block for %d rows", rows, kStripRows);
            }

            break;
        }
    }

    if (block == nullptr)
    {
        Log(LogLevel::Error, "GS capture could not allocate %u bytes of strip storage", StripPixelBytes(2) + static_cast<u32>(kMaxWidth * 2 * 3));
        return false;
    }

    std::FILE * const file = std::fopen(path, "wb");
    if (file == nullptr)
    {
        system::heap::Free(block);
        Log(LogLevel::Error, "GS capture could not open %s", path);
        return false;
    }

    s_active = true;
    bool written = WriteFrame(file, strip, frame);
    if (std::fclose(file) != 0)
    {
        written = false;
    }
    s_active = false;
    system::heap::Free(block);

    if (!written)
    {
        Log(LogLevel::Error, "GS capture failed: %s", path);
    }
    return written;
}

PS2_COLD_FUNC bool Completed(const char * path)
{
    if (path == nullptr || path[0] == '\0' || s_active || !renderer::IsInitialized() || !gs::IsInitialized() ||
        renderer::FrameStarted() || renderer::FrameCount() == 0)
    {
        Log(LogLevel::Error, "GS capture requires a path and the most recently completed frame");
        return false;
    }

    return true;
}

} // namespace

PS2_COLD_FUNC bool CaptureTga(const char * path, gs::DrawContext context)
{
    if (!Completed(path) || context != renderer::LastPresentedContext())
    {
        Log(LogLevel::Error, "GS capture requires the most recently completed frame's context");
        return false;
    }

    return CaptureFrame(path, gs::GetFramebuffer(context));
}

PS2_COLD_FUNC bool CaptureDisplayTga(const char * path)
{
    return Completed(path) && CaptureFrame(path, gs::GetDisplayFramebuffer());
}

#if PS2_D3BFG_TESTS
PS2_COLD_FUNC void InjectReadbackTimeoutOnce()
{
    s_injectReadbackTimeout = true;
}
#endif // PS2_D3BFG_TESTS

} // namespace ps2::renderer::gs

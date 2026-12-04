// ================================================================================================
// File: main.cpp
// Brief: Own production startup, synchronous Common frames and ordered shutdown.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/debug/crash_report.h"
#include "ps2/debug/log_mirror.h"
#include "ps2/input/devices.h"
#include "ps2/system/heap.h"
#include "ps2/system/iop_boot.h"
#include "ps2/system/log.h"
#include "ps2/system/runtime.h"

#include <idlib/precompiled.h>
#include <sifrpc.h>

static constexpr uint64 kFrameMicroseconds = 1000000U / 60U;

// The emulator test runners recognize a run by the exact text of the boot, main-loop, memory
// and shutdown lines below (markers in src/tools/scripts/run_headless.py). Rewording, reordering
// or dropping one fails every headless and UI gate, so change those markers in the same commit.
int main(int argc, char ** argv)
{
    // Every global constructor has run; tagged allocations may start.
    ps2::system::heap::EnterMain();
    SifInitRpc(0);

#if PS2_D3BFG_ASSERTS
    // Before anything can fault: a CPU exception from here on gives a report, not a hang.
    ps2::debug::InstallExceptionHandlers();
#endif // PS2_D3BFG_ASSERTS

    // A console has no stdout anyone reads: debug builds print the log on screen until the renderer
    // takes the GS, and into the package's d3bfg.log once the boot finds it.
    ps2::debug::BeginBootScreen();

    // Runner marker BOOT_BEGIN: selects which mirrored log stream to read.
    ps2::Log(ps2::LogLevel::Info, "======== PS2 Game boot begin ========\n");

    // Finds the package before anything opens a file: host: keeps the loader's IOP, a console boot
    // resets it and starts the drives' drivers. The loader's argv[0] is the ELF's path.
    ps2::system::runtime::SetPackageRoot(ps2::system::iop::Boot(argc > 0 ? argv[0] : nullptr));
    ps2::debug::OpenLogFile(ps2::system::runtime::PackageRoot());
    ps2::system::runtime::ConfigurePresentation();

    const auto baseline = ps2::system::heap::GetTotalStats();

    common->Init(0, nullptr, nullptr);
    if (!common->IsInitialized()) [[unlikely]]
    {
        ps2::FatalError("Common startup did not complete!");
    }

    // A console boot's only record of how it found the drive.
    ps2::system::iop::PrintBootReport([](const char * line)
    {
        common->Printf("%s\n", line);
    });

    // Runner marker LOOP_READY: startup reached the frame loop.
    ps2::Log(ps2::LogLevel::Info, "Main loop ready; native game and %s console active\n",
             ps2::system::runtime::HasPresentation() ? "visible" : "headless");
    ps2::debug::EndBootScreen();

    // id's console bindings first; a separate optional port config avoids executing desktop
    // default.cfg device bindings and may rebind them.
    cmdSystem->BufferCommandText(CMD_EXEC_APPEND, ps2::input::DefaultBindings());
    cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "exec d3bfg.cfg\n");

    while (!ps2::system::runtime::IsQuitRequested())
    {
        const uint64 frameStart = Sys_Microseconds();

        // Process console events, commands and native game work on this thread.
        common->Frame();

        const uint64 elapsed = Sys_Microseconds() - frameStart;
        if (!ps2::system::runtime::HasPresentation() && !ps2::system::runtime::IsQuitRequested() && elapsed < kFrameMicroseconds)
        {
            const uint64 remaining = kFrameMicroseconds - elapsed;
            Sys_Sleep(static_cast<int>((remaining + 999U) / 1000U));
        }
    }

    common->Shutdown();

    const auto final = ps2::system::heap::GetTotalStats();
    const auto arena = ps2::system::heap::GetArenaStats();

#if PS2_D3BFG_ASSERTS
    // The deepest the main stack reached over the whole run.
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] STACK final size=%zu headroom=%zu\n", ps2::system::heap::kMainStackBytes,
             ps2::system::heap::GetStackHeadroom());
#endif // PS2_D3BFG_ASSERTS

    // Runner MEMORY_RE parses these fields; full shutdown must recover the baseline exactly.
    ps2::Log(ps2::LogLevel::Info, "Memory baseline=%zu/%zu/%zu final=%zu/%zu/%zu peak=%zu/%zu arena=%zu\n",
             baseline.requestedBytes, baseline.backingBytes, baseline.allocationCount,
             final.requestedBytes, final.backingBytes, final.allocationCount,
             final.peakRequestedBytes, final.peakBackingBytes, arena.peakCommittedBytes);

    // Runner marker SHUTDOWN_COMPLETE: the process completed its ordered shutdown.
    ps2::Log(ps2::LogLevel::Info, "======== Shutdown complete ========\n");
    return 0;
}

// ================================================================================================
// File: common_production.cpp
// Brief: Common's production startup, frames and shutdown: native game and console, the render world,
// presentation when the package draws, and live HostFs commands.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/map_data.h"
#include "ps2/game/model_scene.h"
#include "ps2/game/player_path.h"
#include "ps2/map_section.h"
#include "ps2/input/devices.h"
#include "ps2/renderer/image_backend.h"
#include "ps2/ui/font_backend.h"
#include "ps2/ui/language.h"
#include "ps2/renderer/logical_renderer.h"
#include "ps2/system/filesystem.h"
#include "ps2/system/heap.h"
#include "ps2/system/lifecycle.h"
#include "ps2/system/log.h"
#include "ps2/system/runtime.h"
#include <idlib/precompiled.h>

// Native Common/game declarations depend on the complete engine precompiled header.
#include <d3xp/Game_local.h>
#include <framework/Common_local.h>
#include <framework/ConsoleHistory.h>

namespace
{

static constexpr uint64 kConsolePollMicroseconds = 100000U;
static constexpr size_t kConsoleReadBudget = 1024;
static constexpr size_t kConsoleLineCapacity = 1024;

static idCVar s_maxFrames("ps2_maxFrames", "0", CVAR_SYSTEM | CVAR_INTEGER,
                          "quit after this many completed frames; zero runs until quit", 0.0f, 1000000.0f);

static bool s_quitRequested = false;
static bool s_initialized = false;
static int s_frames = 0;
static uint64 s_lastConsolePoll = 0;
static int s_consoleOffset = 0;
static char s_consoleLine[kConsoleLineCapacity] = {};
static size_t s_consoleLineLength = 0;
static bool s_discardConsoleLine = false;

// The last command the usercmd generator built for the game, and how many it built.
static usercmd_t s_lastCommand;
static u32 s_commands = 0;

// The game's ticks a Common frame, as id's frame counts them (Common_frame.cpp, which production does
// not build): the elapsed EE time, at most com_deltaTimeClamp's default, in whole ticks of
// com_engineHz, its remainder carried. A slower frame plays slowed rather than piling ticks up. The
// test runners set ps2_fixedTic for one tick a frame, so every run plays the same ticks.
static constexpr int kTickClampMilliseconds = 50;
static idCVar s_fixedTic("ps2_fixedTic", "0", CVAR_SYSTEM | CVAR_BOOL,
                         "one game tick a frame (the test runners' frame-exact play) instead of the elapsed time's");
static int s_lastTickTime = 0;
static int s_tickResidual = 0;
static bool s_tickClock = false; // the last frame ran a map's ticks by the clock

// ps2_usercmd: the last game frame's command and the player it drove, for checking the pad's and
// keyboard's bindings: the eye, the view angles and whether the player stands, crouches or jumps.
PS2_COLD_FUNC void LogUsercmd(const idCmdArgs &)
{
    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] USERCMD commands=%u buttons=0x%02x forward=%d right=%d angles=%d,%d,%d impulse=%d sequence=%d\n", s_commands,
             static_cast<unsigned>(s_lastCommand.buttons), static_cast<int>(s_lastCommand.forwardmove),
             static_cast<int>(s_lastCommand.rightmove), static_cast<int>(s_lastCommand.angles[0]), static_cast<int>(s_lastCommand.angles[1]),
             static_cast<int>(s_lastCommand.angles[2]), static_cast<int>(s_lastCommand.impulse), static_cast<int>(s_lastCommand.impulseSequence));

    idPlayer * const player = gameLocal.GetLocalPlayer();

    if (player == nullptr)
    {
        return;
    }

    const idVec3 eye = player->GetEyePosition();
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] PLAYER eye=%.2f,%.2f,%.2f view=%.2f,%.2f onground=%d crouch=%d jump=%d\n", static_cast<double>(eye.x),
             static_cast<double>(eye.y), static_cast<double>(eye.z), static_cast<double>(player->viewAngles.pitch),
             static_cast<double>(player->viewAngles.yaw), player->AI_ONGROUND ? 1 : 0, player->AI_CROUCH ? 1 : 0, player->AI_JUMP ? 1 : 0);
}

PS2_COLD_FUNC void Status(const idCmdArgs &)
{
    const auto stats = ps2::system::heap::GetTotalStats();
    ps2::Log(ps2::LogLevel::Info,
             "[D3BFG] COMMON frames=%d game_frames=%d state=console console=%d game_nomap=%d render_device=%d sound_output=%d heap=%zu/%zu/%zu\n",
             s_frames, gameLocal.GetFrameNum(), static_cast<int>(console->Active()),
             static_cast<int>(gameLocal.GameState() == GAMESTATE_NOMAP),
             static_cast<int>(ps2::system::runtime::HasPresentation()),
             static_cast<int>(soundSystem->GetPlayingSoundWorld() != nullptr),
             stats.requestedBytes, stats.backingBytes, stats.allocationCount);
    ps2::system::runtime::LogPresentationStatus(s_frames);
    ps2::input::LogDeviceStatus();
}

void SubmitConsoleLine()
{
    if (!s_discardConsoleLine && s_consoleLineLength != 0)
    {
        s_consoleLine[s_consoleLineLength] = '\0';
        common->Printf("]%s\n", s_consoleLine);

        idCmdArgs args;
        args.TokenizeString(s_consoleLine, false);

        // Host control messages must not displace commands entered in the native edit field.
        if (idStr::Icmpn(args.Argv(0), "ps2_", 4) != 0)
        {
            consoleHistory.AddToHistory(s_consoleLine, false);
        }

        const size_t size = s_consoleLineLength + 1;
        void * text = ps2::system::heap::Alloc(size, TAG_EVENTS);
        memcpy(text, s_consoleLine, size);
        Sys_QueEvent(SE_CONSOLE, 0, 0, static_cast<int>(size), text, 0);

        // Drain each line so a file full of short commands cannot overrun the event queue.
        eventLoop->RunEventLoop(false);
    }

    s_consoleLineLength = 0;
    s_discardConsoleLine = false;
}

void PollConsole()
{
    const uint64 now = Sys_Microseconds();
    if (now - s_lastConsolePoll < kConsolePollMicroseconds)
    {
        return;
    }

    s_lastConsolePoll = now;

    // The development computer appends commands through the emulator's HostFs. Nothing can on a
    // console's drive while the game runs, so a package found there has no command file to poll.
    if (idStr::Cmp(ps2::system::runtime::PackageRoot(), "host:") != 0)
    {
        return;
    }

    // Reopen each poll: HostFs writers may append while the engine runs, and stdio can cache EOF.
    FILE * file = ps2::system::fs::Open("host:console.txt", ps2::system::fs::OpenMode::Read);
    if (file == nullptr)
    {
        return;
    }

    const int length = ps2::system::fs::FileLength(file);
    if (length < 0) [[unlikely]]
    {
        fclose(file);
        ps2::FatalError("cannot determine headless console input length");
    }

    if (length < s_consoleOffset)
    {
        // A truncated stream starts a new input lifetime, including any unfinished line.
        s_consoleOffset = 0;
        s_consoleLineLength = 0;
        s_discardConsoleLine = false;
    }

    const size_t available = static_cast<size_t>(length - s_consoleOffset);
    const size_t count = available < kConsoleReadBudget ? available : kConsoleReadBudget;
    char bytes[kConsoleReadBudget];
    const bool read = fseek(file, s_consoleOffset, SEEK_SET) == 0 &&
                      ps2::system::fs::ReadExact(file, bytes, count);

    const bool closed = fclose(file) == 0;
    if (!read || !closed) [[unlikely]]
    {
        ps2::FatalError("cannot read headless console input");
    }

    s_consoleOffset += static_cast<int>(count);
    for (size_t index = 0; index < count; ++index)
    {
        const unsigned char value = static_cast<unsigned char>(bytes[index]);
        if (value == '\n')
        {
            SubmitConsoleLine();
        }
        else if (value != '\r' && !s_discardConsoleLine)
        {
            if (s_consoleLineLength == kConsoleLineCapacity - 1 || (value < ' ' && value != '\t'))
            {
                ps2::Log(ps2::LogLevel::Warning, "discarding invalid or oversized headless console line\n");
                s_discardConsoleLine = true;
            }
            else
            {
                s_consoleLine[s_consoleLineLength++] = static_cast<char>(value);
            }
        }
    }
}

// ps2_memory LABEL: the allocation ledgers under LABEL ([D3BFG] MEMORY, ARENA, HEAP and in tracking
// builds STACK and TAG lines), for checkpoints a session chooses, such as between map loads, and
// with the English dictionary open what its lookups have read ([D3BFG] LANGUAGE).
PS2_COLD_FUNC void Memory(const idCmdArgs & args)
{
    if (args.Argc() != 2) [[unlikely]]
    {
        common->Printf("usage: ps2_memory LABEL\n");
        return;
    }

    ps2::system::lifecycle::PrintMemory(args.Argv(1));

    if (ps2::ui::language::IsOpen())
    {
        const ps2::ui::language::Stats stats = ps2::ui::language::GetStats();
        ps2::Log(ps2::LogLevel::Info, "[D3BFG] LANGUAGE %s entries=%u pages=%u lookups=%u found=%u page_reads=%u page_hits=%u\n",
                 args.Argv(1), stats.entries, stats.pages, stats.lookups, stats.found, stats.pageReads, stats.pageHits);
    }
}

#if PS2_D3BFG_ASSERTS
// The address the null store goes to, kept out of the compiler's sight.
static volatile uintptr_t s_crashAddress = 0;

// ps2_crash fatal|assert|trap|null: checks the crash reports (ps2/debug/crash_report.h). PCSX2
// raises the trap; it logs and skips the null store, which faults on a console.
PS2_COLD_FUNC void Crash(const idCmdArgs & args)
{
    const char * kind = args.Argc() == 2 ? args.Argv(1) : "";

    if (idStr::Cmp(kind, "fatal") == 0)
    {
        ps2::FatalError("ps2_crash fatal: a fatal error requested from the console");
    }
    else if (idStr::Cmp(kind, "assert") == 0)
    {
        PS2_AssertMsg(args.Argc() == 0, "ps2_crash assert: an assertion requested from the console");
    }
    else if (idStr::Cmp(kind, "trap") == 0)
    {
        asm volatile("teq $zero, $zero");
    }
    else if (idStr::Cmp(kind, "null") == 0)
    {
        *reinterpret_cast<volatile int *>(s_crashAddress) = 1;
    }
    else
    {
        common->Printf("usage: ps2_crash fatal|assert|trap|null\n");
    }
}
#endif // PS2_D3BFG_ASSERTS

} // namespace

namespace ps2::system::runtime
{

void RequestQuit()
{
    s_quitRequested = true;
}

bool IsQuitRequested()
{
    return s_quitRequested;
}

} // namespace ps2::system::runtime

PS2_COLD_FUNC void idCommonLocal::InitProduction()
{
    PS2_Assert(IsInitialized());
    if (!IsInitialized() || s_initialized) [[unlikely]]
    {
        ps2::FatalError("invalid production game startup");
    }

    // Tagged ledgers after each stage record what the startup data costs on the EE.
    ps2::system::lifecycle::PrintMemory("startup-foundation");

    idKeyInput::Init();
    console->Init();
    consoleHistory.ClearHistory();
    eventLoop->Init();
    declManager->Init();
    // No .skin folder (id's Init2, with sound shaders s_noSound leaves out): a map's cooked skins fill
    // the skins its entities name (ps2/game/skin_table.h); the 650 declarations cost 178 KB.
    // The window GUIs' manager (in-world screens and panels), which the game's entities load; its
    // device context's font is a logical one until a UI owner exists.
    uiManager->Init();

    ps2::system::lifecycle::PrintMemory("startup-decls");

    // This bootstrap never executes desktop device bindings or starts an audio device.
    cvarSystem->SetCVarBool("g_xp_bind_run_once", true);
    cvarSystem->SetCVarBool("s_noSound", true);
    soundSystem->Init();

    // Validates the real static game ABI and calls native idGameLocal::Init.
    LoadGameDLL();

    ps2::system::lifecycle::PrintMemory("startup-game");

    ps2::renderer::InitLogical("_headless_default");
    renderWorld = renderSystem->AllocRenderWorld();
    soundWorld = soundSystem->AllocSoundWorld(renderWorld);
    menuSoundWorld = soundSystem->AllocSoundWorld(nullptr);
    userCmdMgr.SetDefaults();
    cmdSystem->AddCommand("ps2_status", Status, CMD_FL_SYSTEM, CMD_DESC("print production startup state and completed frame counts"));
    cmdSystem->AddCommand("ps2_memory", Memory, CMD_FL_SYSTEM, CMD_DESC("print the allocation ledgers under a label"));
    cmdSystem->AddCommand("ps2_usercmd", LogUsercmd, CMD_FL_SYSTEM, CMD_DESC("print the last game frame's user command"));
    ps2::game::InitMapData();
    ps2::game::InitModelScene();
    ps2::game::InitPlayerPath();
#if PS2_D3BFG_ASSERTS
    cmdSystem->AddCommand("ps2_crash", Crash, CMD_FL_SYSTEM, CMD_DESC("raise a fatal error, an assertion, a CPU trap or a null store to check the crash report"));
#endif // PS2_D3BFG_ASSERTS
    cvarSystem->SetCVarBool("com_allowConsole", true);
    consoleUsed = true;

    const sysEvent_t open{ SE_KEY, K_GRAVE, 1, 0, nullptr, 0 };
    if (!console->ProcessEvent(&open, false) || !console->Active() || gameLocal.GameState() != GAMESTATE_NOMAP) [[unlikely]]
    {
        ps2::FatalError("native game did not reach the console");
    }

    s_initialized = true;
    ps2::system::runtime::InitPresentation();
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] COMMON console ready; append commands to host:console.txt\n");
    Status(idCmdArgs{});
}

void idCommonLocal::FrameProduction()
{
    PS2_AssertMsg(s_initialized && s_frames != INT_MAX && idLib::frameNumber != INT_MAX, "invalid production game frame");

    ps2::system::runtime::BeginPresentationFrame();
    PollConsole();
    Sys_GenerateEvents();
    eventLoop->RunEventLoop(false);
    ps2::system::lifecycle::Frame();
    ps2::renderer::AdvanceLogicalFrame();

    // id's Frame: the session first. A map command leaves it LOADING and the map loads in this
    // frame; a session that left the game while a map is spawned unloads it.
    session->UpdateSignInManager();
    session->Pump();

    if (session->GetState() == idSession::LOADING)
    {
        const int start = Sys_Milliseconds();
        ExecuteMapChange();
        mapSpawnData.savegameFile = nullptr;
        mapSpawnData.persistentPlayerInfo.Clear();

        // Runner marker: the map loaded through Common, and the section it plays.
        const idPlayer * const player = gameLocal.GetLocalPlayer();
        ps2::Log(ps2::LogLevel::Info, "[D3BFG] MAP loaded map=%s section=%d in_game=%d entities=%d spawned=%d player=%d ms=%d\n",
                 currentMapName.c_str(), ps2::SelectedMapSection(), static_cast<int>(game->IsInGame()), gameLocal.num_entities,
                 gameLocal.spawnedEntities.Num(), static_cast<int>(player != nullptr), Sys_Milliseconds() - start);
    }
    else if (session->GetState() != idSession::INGAME && mapSpawned)
    {
        LeaveGame();
        ps2::Log(ps2::LogLevel::Info, "[D3BFG] MAP left map=%s game_nomap=%d\n", currentMapName.c_str(),
                 static_cast<int>(gameLocal.GameState() == GAMESTATE_NOMAP));
    }
    else
    {
        RunGameFrame();
    }

    ++s_frames;

    // Complete and display the last frame even when input requested quit or a capture.
    ps2::system::runtime::PresentConsoleFrame(s_frames);

    if (s_maxFrames.GetInteger() > 0 && s_frames >= s_maxFrames.GetInteger()) [[unlikely]]
    {
        ps2::Log(ps2::LogLevel::Info, "[D3BFG] COMMON frame limit reached frames=%d\n", s_frames);
        ps2::system::runtime::RequestQuit();
    }
}

int idCommonLocal::GameTicks()
{
    const int now = Sys_Milliseconds();
    const int elapsed = now - s_lastTickTime;
    s_lastTickTime = now;

    // A NOMAP game, the test runners' fixed tick, and the frame after a map change or a game's request
    // (id's syncNextGameFrame) run one tick and restart the clock.
    if (!mapSpawned || s_fixedTic.GetBool() || syncNextGameFrame || !s_tickClock)
    {
        syncNextGameFrame = false;
        s_tickClock = mapSpawned && !s_fixedTic.GetBool();
        s_tickResidual = 0;
        return 1;
    }

    s_tickResidual += elapsed < kTickClampMilliseconds ? elapsed : kTickClampMilliseconds;
    int ticks = 0;

    for (;;)
    {
        const int delay = FRAME_TO_MSEC(gameFrame + ticks + 1) - FRAME_TO_MSEC(gameFrame + ticks);

        if (s_tickResidual < delay)
        {
            break;
        }

        s_tickResidual -= delay;
        ++ticks;
    }

    return ticks;
}

void idCommonLocal::RunGameFrame()
{
    // The elapsed time's game ticks (GameTicks; none when the frame came sooner than a tick), each with
    // the usercmd generator's command from the pad (and the debug keyboard). As id's frame does, the
    // console and the game's own screens (InhibitControls) hold it, and a map change or a sync request
    // ends the frame's ticks. A NOMAP game returns without advancing simulation.
    const int ticks = GameTicks();

    for (int tick = 0; tick < ticks; ++tick)
    {
        if (mapSpawned)
        {
            usercmdGen->InhibitUsercmd(INHIBIT_SESSION, console->Active() || game->InhibitControls());
            usercmdGen->BuildCurrentUsercmd(0);
            usercmd_t command = usercmdGen->GetCurrentUsercmd();
            s_lastCommand = command;
            ++s_commands;
            command.serverGameMilliseconds = game->GetServerGameTimeMs();
            command.clientGameMilliseconds = FRAME_TO_MSEC(++gameFrame);
            userCmdMgr.MakeReadPtrCurrentForPlayer(game->GetLocalClientNum());
            userCmdMgr.PutUserCmdForPlayer(game->GetLocalClientNum(), command);
        }

        // A debug player path stands the player at its next pose before the tick.
        if (mapSpawned)
        {
            ps2::game::StepPlayerPath();
        }

        gameReturn_t result{};
        // The native constructor omits this array, and NOMAP returns without filling the result.
        result.sessionCommand[0] = '\0';
        game->RunFrame(userCmdMgr, result);

        // Map changes, the player's death and disconnects, as id's frame handles them.
        ProcessGameReturn(result);

        if (result.syncNextGameFrame || result.sessionCommand[0] != '\0')
        {
            syncNextGameFrame = true;
            break;
        }
    }

    if (mapSpawned)
    {
        ps2::game::PlacePlayerPathView();
    }
}

PS2_COLD_FUNC void idCommonLocal::FlushUnusedAnimations()
{
    animationLib.FlushUnusedAnims();
}

PS2_COLD_FUNC void idCommonLocal::ShutdownProduction()
{
    if (!s_initialized)
    {
        return;
    }

    Status(idCmdArgs{});

    // A quit while a map plays leaves it first, its render world and section with it.
    if (mapSpawned)
    {
        Stop();
    }

    ps2::system::runtime::ShutdownPresentation(s_frames);
    UnloadGameDLL();
    soundSystem->FreeSoundWorld(menuSoundWorld);
    soundSystem->FreeSoundWorld(soundWorld);
    menuSoundWorld = soundWorld = nullptr;
    renderSystem->FreeRenderWorld(renderWorld);
    renderWorld = nullptr;
    ps2::renderer::ShutdownLogical();
    soundSystem->Shutdown();
    uiManager->Shutdown();
    declManager->Shutdown();
    ps2::renderer::ShutdownGameImages();
    ps2::ui::fonts::ShutdownLogicalFonts();
    CloseLogFile();
    cmdSystem->RemoveCommand("ps2_memory");
    cmdSystem->RemoveCommand("ps2_status");
    console->Close();
    console->Shutdown();
    consoleHistory.ClearHistory();
    eventLoop->Shutdown();
    idKeyInput::Shutdown();
    s_initialized = false;
    ps2::Log(ps2::LogLevel::Info, "[D3BFG] COMMON shutdown complete frames=%d\n", s_frames);
}

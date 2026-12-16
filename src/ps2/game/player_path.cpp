// ================================================================================================
// File: player_path.cpp
// Brief: ps2_playerPath (debug builds): the player walked along keyframed eye poses read from a file
// under base/, one keyframe step a game tick. Each tick the player stands on the floor under the path's
// eye with its view angles and no velocity, so doors open at its touch, triggers fire, GUIs take its
// focus and mirrors show its body; no teleport (setviewpos's KillBox would gib a character on the way).
// After the frame's ticks the view takes the path's exact pose, so steps never jolt it. Keyframes are
// Hermite-interpolated with Catmull-Rom tangents over their times, zero at the ends and wherever a key
// repeats its neighbour's value (a stop eases in and out). 'at TICK COMMAND' runs a console command when
// the path reaches a tick (a door triggered ahead of the walk), in game time whatever the frame rate.
// 'capture PREFIX EVERY' queues a quiet capture
// of every EVERYth tick's frame: with ps2_fixedTic 1 (one tick a frame) a video rendered frame by frame,
// whatever each frame took.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/player_path.h"

#if PS2_D3BFG_DEBUG

#include "ps2/system/heap.h"
#include "ps2/system/log.h"
#include "ps2/system/runtime.h"

#include <idlib/precompiled.h>

// Kept after precompiled.h, which declares the game's types.
#include <d3xp/Game_local.h>

#include <cstdlib>
#include <cstring>

namespace
{

using ps2::Log;
using ps2::LogLevel;

static constexpr int kMaxKeys = 1024;
static constexpr int kMaxSegmentTicks = 36000;

// The floor search under a pose's feet: from this far above them down twice as far, so a keyframe's
// eye height need only be within it of the floor's.
static constexpr float kFloorSearch = 24.0f;

// A keyframe: the eye and the view angles reached 'ticks' game ticks after the previous key (0 for the
// first), with the tangents RecomputeTangents gives in units a tick.
struct PathKey
{
    idVec3 eye;
    float yaw;
    float pitch;
    int ticks;
    int start; // the tick the key is reached at
    idVec3 eyeTangent;
    float yawTangent;
    float pitchTangent;
};

static PathKey * s_keys = nullptr;
static int s_count = 0;
static int s_tick = 0;    // the tick the next step poses
static int s_total = 0;   // the last key's tick
static idVec3 s_eye;      // the pose the last step placed
static idAngles s_angles;
static bool s_posed = false;

static char s_capturePrefix[32] = {};
static int s_captureEvery = 0;
static int s_captures = 0;
static int s_missed = 0;

// Commands the path runs at its ticks ('at'), in tick order.
static constexpr int kMaxCommands = 32;
static constexpr int kCommandBytes = 96;

struct PathCommand
{
    int tick;
    char text[kCommandBytes];
};

static PathCommand s_commands[kMaxCommands];
static int s_commandCount = 0;
static int s_nextCommand = 0;

PS2_COLD_FUNC void FreePath()
{
    ps2::system::heap::Free(s_keys);
    s_keys = nullptr;
    s_count = 0;
    s_tick = 0;
    s_total = 0;
    s_posed = false;
    s_capturePrefix[0] = '\0';
    s_captureEvery = 0;
    s_commandCount = 0;
    s_nextCommand = 0;
}

// A channel's tangent at 'index' in units a tick: zero at the path's ends and where the value repeats a
// neighbour's (a stop), else the Catmull-Rom slope over the neighbours' times.
float Tangent(float previous, float value, float next, int previousTick, int nextTick)
{
    if (value == previous || value == next)
    {
        return 0.0f;
    }

    return (next - previous) / static_cast<float>(nextTick - previousTick);
}

PS2_COLD_FUNC void RecomputeTangents()
{
    for (int index = 0; index < s_count; ++index)
    {
        PathKey & key = s_keys[index];

        if (index == 0 || index == s_count - 1)
        {
            key.eyeTangent = vec3_origin;
            key.yawTangent = 0.0f;
            key.pitchTangent = 0.0f;
            continue;
        }

        const PathKey & previous = s_keys[index - 1];
        const PathKey & next = s_keys[index + 1];

        // The eye stops as a whole: a key on the previous or next position is a stop for every axis.
        if (key.eye.Compare(previous.eye) || key.eye.Compare(next.eye))
        {
            key.eyeTangent = vec3_origin;
        }
        else
        {
            key.eyeTangent = (next.eye - previous.eye) / static_cast<float>(next.start - previous.start);
        }

        key.yawTangent = Tangent(previous.yaw, key.yaw, next.yaw, previous.start, next.start);
        key.pitchTangent = Tangent(previous.pitch, key.pitch, next.pitch, previous.start, next.start);
    }
}

// Reads the keyframes of 'name' (relative to base/), TICKS X Y Z YAW PITCH a key, yaw unwrapped the
// short way round from the key before; false, logged, when the file is missing or malformed.
PS2_COLD_FUNC bool LoadPath(const char * name)
{
    void * buffer = nullptr;
    const int length = fileSystem->ReadFile(name, &buffer);

    if (length <= 0 || buffer == nullptr)
    {
        Log(LogLevel::Error, "[D3BFG] PLAYERPATH cannot read %s\n", name);
        return false;
    }

    idLexer lexer(LEXFL_NOERRORS | LEXFL_NOWARNINGS | LEXFL_NOFATALERRORS);
    lexer.LoadMemory(static_cast<const char *>(buffer), length, name);
    auto * keys = static_cast<PathKey *>(ps2::system::heap::TryAlloc(sizeof(PathKey) * kMaxKeys, TAG_DEBUG));
    int count = 0;
    int tick = 0;
    bool valid = keys != nullptr;
    idToken token;

    while (valid && lexer.ReadToken(&token))
    {
        if (count == kMaxKeys || token.type != TT_NUMBER || (token.subtype & TT_INTEGER) == 0) [[unlikely]]
        {
            valid = false;
            break;
        }

        PathKey & key = keys[count];
        key.ticks = token.GetIntValue();
        key.eye.x = lexer.ParseFloat();
        key.eye.y = lexer.ParseFloat();
        key.eye.z = lexer.ParseFloat();
        key.yaw = lexer.ParseFloat();
        key.pitch = lexer.ParseFloat();
        valid = !lexer.HadError() && key.ticks >= 0 && key.ticks <= kMaxSegmentTicks && (count > 0 ? key.ticks > 0 : key.ticks == 0) &&
                idMath::Fabs(key.pitch) < 90.0f;

        if (valid && count > 0)
        {
            key.yaw = keys[count - 1].yaw + idMath::AngleNormalize180(key.yaw - keys[count - 1].yaw);
        }

        tick += key.ticks;
        key.start = tick;
        ++count;
    }

    fileSystem->FreeFile(buffer);

    if (!valid || count < 2) [[unlikely]]
    {
        ps2::system::heap::Free(keys);
        Log(LogLevel::Error, "[D3BFG] PLAYERPATH %s refused: keyframe %d is not TICKS X Y Z YAW PITCH (the first with TICKS 0, the others "
            "1 to %d, at most %d keyframes, pitch within 90 degrees) or the path has fewer than two\n",
            name, count, kMaxSegmentTicks, kMaxKeys);
        return false;
    }

    FreePath();
    s_keys = keys;
    s_count = count;
    s_total = tick;
    RecomputeTangents();
    return true;
}

// The Hermite blend of one channel over a segment of 'ticks' at 't' (0 to 1).
float Hermite(float from, float fromTangent, float to, float toTangent, float ticks, float t)
{
    const float t2 = t * t;
    const float t3 = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * from + (t3 - 2.0f * t2 + t) * ticks * fromTangent + (-2.0f * t3 + 3.0f * t2) * to +
           (t3 - t2) * ticks * toTangent;
}

// The pose at 'tick' (0 to s_total).
void PoseAt(int tick, idVec3 & eye, float & yaw, float & pitch)
{
    int segment = 1;

    while (segment < s_count - 1 && s_keys[segment].start < tick)
    {
        ++segment;
    }

    const PathKey & from = s_keys[segment - 1];
    const PathKey & to = s_keys[segment];
    const float ticks = static_cast<float>(to.ticks);
    const float t = static_cast<float>(tick - from.start) / ticks;

    for (int axis = 0; axis < 3; ++axis)
    {
        eye[axis] = Hermite(from.eye[axis], from.eyeTangent[axis], to.eye[axis], to.eyeTangent[axis], ticks, t);
    }

    yaw = Hermite(from.yaw, from.yawTangent, to.yaw, to.yawTangent, ticks, t);
    pitch = Hermite(from.pitch, from.pitchTangent, to.pitch, to.pitchTangent, ticks, t);
}

PS2_COLD_FUNC void Finish(const char * event)
{
    Log(LogLevel::Info, "[D3BFG] PLAYERPATH %s ticks=%d keys=%d captures=%d missed=%d\n", event, s_tick, s_count, s_captures, s_missed);
    common->Printf("Player path %s after %d ticks, %d captures\n", event, s_tick, s_captures);
    FreePath();
}

PS2_COLD_FUNC void PlayerPath(const idCmdArgs & args)
{
    const char * verb = args.Argc() > 1 ? args.Argv(1) : "";

    if (strcmp(verb, "stop") == 0 && args.Argc() == 2)
    {
        if (s_keys != nullptr)
        {
            Finish("stopped");
        }

        return;
    }

    if (strcmp(verb, "status") == 0 && args.Argc() == 2)
    {
        Log(LogLevel::Info, "[D3BFG] PLAYERPATH status playing=%d tick=%d total=%d captures=%d missed=%d\n", static_cast<int>(s_keys != nullptr),
            s_tick, s_total, s_captures, s_missed);
        return;
    }

    // A command for the playing path at one of its ticks, after the last one given.
    if (strcmp(verb, "at") == 0 && args.Argc() >= 4)
    {
        const int tick = atoi(args.Argv(2));
        // Each argument quoted again, so a quoted one (spawn's "X Y Z" origin) stays one.
        const char * const text = args.Args(3, -1, true);

        if (s_keys == nullptr || s_commandCount == kMaxCommands || tick < s_tick || tick > s_total ||
            (s_commandCount > 0 && tick < s_commands[s_commandCount - 1].tick) || strlen(text) + 2 > static_cast<size_t>(kCommandBytes)) [[unlikely]]
        {
            Log(LogLevel::Error, "[D3BFG] PLAYERPATH refused: at needs a playing path, a tick from now to its end after the last one given, "
                "at most %d commands of %d characters\n", kMaxCommands, kCommandBytes - 2);
            return;
        }

        PathCommand & command = s_commands[s_commandCount++];
        command.tick = tick;
        idStr::snPrintf(command.text, kCommandBytes, "%s\n", text);
        return;
    }

    if (strcmp(verb, "play") == 0 && (args.Argc() == 3 || args.Argc() == 6) &&
        (args.Argc() == 3 || strcmp(args.Argv(3), "capture") == 0))
    {
        if (gameLocal.GetLocalPlayer() == nullptr) [[unlikely]]
        {
            Log(LogLevel::Error, "[D3BFG] PLAYERPATH refused: no map with a player\n");
            return;
        }

        const int every = args.Argc() == 6 ? atoi(args.Argv(5)) : 0;
        const char * prefix = args.Argc() == 6 ? args.Argv(4) : "";

        if (args.Argc() == 6 && (every < 1 || strlen(prefix) == 0 || strlen(prefix) >= sizeof(s_capturePrefix))) [[unlikely]]
        {
            Log(LogLevel::Error, "[D3BFG] PLAYERPATH refused: capture needs a prefix under %d characters and EVERY of 1 or more\n",
                static_cast<int>(sizeof(s_capturePrefix)));
            return;
        }

        if (!LoadPath(args.Argv(2)))
        {
            return;
        }

        strcpy(s_capturePrefix, prefix);
        s_captureEvery = every;
        s_captures = 0;
        s_missed = 0;
        Log(LogLevel::Info, "[D3BFG] PLAYERPATH start file=%s keys=%d ticks=%d capture=%s every=%d\n", args.Argv(2), s_count, s_total,
            every > 0 ? prefix : "none", every);
        return;
    }

    Log(LogLevel::Error, "[D3BFG] PLAYERPATH refused: ps2_playerPath takes play FILE [capture PREFIX EVERY], at TICK COMMAND, stop or status\n");
}

} // namespace

namespace ps2::game
{

void StepPlayerPath()
{
    if (s_keys == nullptr)
    {
        return;
    }

    idPlayer * const player = gameLocal.GetLocalPlayer();

    if (player == nullptr)
    {
        Finish("stopped");
        return;
    }

    if (s_tick > s_total)
    {
        Finish("done");
        return;
    }

    float yaw = 0.0f;
    float pitch = 0.0f;
    PoseAt(s_tick, s_eye, yaw, pitch);

    // The feet on the floor under the eye, found with the player's own clip model.
    const idVec3 feet = s_eye - idVec3(0.0f, 0.0f, pm_normalviewheight.GetFloat());
    player->SetOrigin(feet + idVec3(0.0f, 0.0f, kFloorSearch));
    trace_t trace;
    player->GetPhysics()->ClipTranslation(trace, idVec3(0.0f, 0.0f, -2.0f * kFloorSearch), nullptr);
    player->SetOrigin(trace.fraction < 1.0f ? trace.endpos : feet);
    player->GetPhysics()->SetLinearVelocity(vec3_origin);
    s_angles = idAngles(pitch, yaw, 0.0f);
    player->SetViewAngles(s_angles);
    s_posed = true;

    // Buffered: they run with the next frame's commands.
    while (s_nextCommand < s_commandCount && s_commands[s_nextCommand].tick <= s_tick)
    {
        cmdSystem->BufferCommandText(CMD_EXEC_APPEND, s_commands[s_nextCommand].text);
        ++s_nextCommand;
    }

    if (s_captureEvery > 0 && s_tick % s_captureEvery == 0)
    {
        char name[64];
        idStr::snPrintf(name, static_cast<int>(sizeof(name)), "%s_%05d.tga", s_capturePrefix, s_captures);

        if (ps2::system::runtime::QueueCapture(name, true))
        {
            ++s_captures;
        }
        else
        {
            ++s_missed;
        }
    }

    ++s_tick;
}

void PlacePlayerPathView()
{
    if (s_keys == nullptr || !s_posed)
    {
        return;
    }

    idPlayer * const player = gameLocal.GetLocalPlayer();
    renderView_t * const view = player != nullptr ? player->GetRenderView() : nullptr;

    // The path's axis too: a skipped cinematic's camera holds the view for its one frame.
    if (view != nullptr)
    {
        view->vieworg = s_eye;
        view->viewaxis = s_angles.ToMat3();
    }
}

PS2_COLD_FUNC void InitPlayerPath()
{
    cmdSystem->AddCommand("ps2_playerPath", PlayerPath, CMD_FL_SYSTEM,
                          CMD_DESC("walk the player along keyframed eye poses, running commands at its ticks and optionally capturing every Nth frame"));
}

} // namespace ps2::game

#endif // PS2_D3BFG_DEBUG

// ================================================================================================
// File: load_progress.h
// Brief: How far a map load has come, for the loading screen's bar. id's loading GUI only animates
// while a map loads; the PS2's draws a fraction, so Common marks the load's stages and the stages
// that repeat one thing count their steps (the spawn its entities, the settling its game frames).
// Each stage holds a fixed share of the bar, measured from mars_city1's first section, and a stage
// with steps advances through its share step by step. Header-only: Common, the game and the
// presentation read it.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

int Sys_Milliseconds();

namespace ps2
{

// In load order. ExecuteMapChange begins at Begin and returns to Idle; ps2_mapspawn's spawn sets
// Spawn and Player too, which only a loading screen reads.
enum class LoadStage : unsigned char
{
    Idle,
    // The loading screen is up, the window GUIs' tokens load (uiManager->Preload).
    Begin,
    // The render world (InitFromMap).
    World,
    // The game's map data before the spawn: collision, AAS, the map script.
    Game,
    // The map's entities, one step each (SpawnMapEntities).
    Spawn,
    // The player, the first game frame and the level purges.
    Player,
    // The game frames ExecuteMapChange runs to settle the map, one step each.
    Settle,
    // Loaded: the full bar, shown once as the loading screen closes.
    Done,
    Count
};

static constexpr int kLoadStageCount = static_cast<int>(LoadStage::Count);

// Each stage's share of the bar, in thousandths; they sum to 1,000.
// mars_city1's first section in PCSX2 (2026-12-02, debug, visible): 0.16, 0.59, 1.77, 5.39, 0.91 and
// 1.41 s of a 10.2 s load.
static constexpr int kLoadStageShares[kLoadStageCount] = { 0, 20, 60, 170, 520, 90, 140, 0 };

struct LoadProgress
{
    LoadStage stage = LoadStage::Idle;
    int step = 0;
    int steps = 0;
    // When each stage began (Sys_Milliseconds), for the load's log line.
    int began[kLoadStageCount] = {};
};

// One definition program-wide.
inline LoadProgress g_loadProgress;

inline void SetLoadStage(LoadStage stage)
{
    // A load that skips a stage (a saved game spawns no entities) leaves its time zero.
    if (stage == LoadStage::Begin)
    {
        g_loadProgress = {};
    }

    g_loadProgress.stage = stage;
    g_loadProgress.step = 0;
    g_loadProgress.steps = 0;
    g_loadProgress.began[static_cast<int>(stage)] = stage == LoadStage::Idle ? 0 : Sys_Milliseconds();
}

// Step `step` of `steps` of the current stage is under way.
inline void SetLoadStep(int step, int steps)
{
    g_loadProgress.step = step;
    g_loadProgress.steps = steps;
}

// The bar's fill in thousandths: every earlier stage's share and the part of this one done.
inline int LoadPermille()
{
    const int current = static_cast<int>(g_loadProgress.stage);
    int done = 0;

    for (int stage = 0; stage < current; ++stage)
    {
        done += kLoadStageShares[stage];
    }

    if (g_loadProgress.steps > 0 && g_loadProgress.step > 0)
    {
        const int step = g_loadProgress.step < g_loadProgress.steps ? g_loadProgress.step : g_loadProgress.steps;
        done += kLoadStageShares[current] * step / g_loadProgress.steps;
    }

    return done;
}

} // namespace ps2

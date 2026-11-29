// ================================================================================================
// File: gui_residency.cpp
// Brief: Pages entities' window GUIs in and out by their distance from the player in portal hops.
// The hops are counted from the player's area over every portal, open or closed, so a GUI behind a
// door is ready before the door opens. Within kPageInHops a GUI is loaded; past kPageOutHops it is
// paged out; in between it stays as it is, so a player at an area's edge does not page it every
// frame. A GUI no entity holds (the PDA, the HUD, a weapon's) is never touched here.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/game/gui_residency.h"

#include <idlib/precompiled.h>

// Kept after precompiled.h, which declares the game's and the GUI's types.
#include <d3xp/Game_local.h>
#include <ui/Window.h>
#include <ui/UserInterfaceLocal.h>

namespace
{

// ------------------------------------------------------------------------------------------------
// Policy
// ------------------------------------------------------------------------------------------------

static constexpr int kPageInHops = 2;
static constexpr int kPageOutHops = 3;

// Hops past the page-out distance, and areas the walk never reached.
static constexpr int kFar = kPageOutHops + 1;

// The pass runs this often while the player stays in one area (entities with GUIs can move), and at
// once when the player enters another.
static constexpr int kFramesPerPass = 15;

// GUIs a pass loads; the rest wait for the next frame's pass. A GUI takes 30 to 100 ms of EE time
// to build (PCSX2, mars_city1), so loading several at once would stall one frame for all of them.
static constexpr int kPageInsPerPass = 1;

// Areas an entity's bounds may touch that the pass looks at.
static constexpr int kMaxEntityAreas = 16;
static constexpr float kMaxBoundsExtent = 1.0e4f;

static idCVar s_guiPaging("ps2_guiPaging", "1", CVAR_GAME | CVAR_BOOL,
                          "page entities' window GUIs out while they are far from the player");

static int s_playerArea = -1;
static idVec3 s_startOrigin;
static bool s_haveStart = false;
static int s_framesSincePass = 0;
static bool s_pagingOff = false;
static bool s_pageInsWaiting = false;
static idList<int> s_hops;
static idList<int> s_guiHops;
static idList<int> s_queue;
static int s_pageIns = 0;
static int s_pageOuts = 0;

// Every area's hops from the player's, up to kFar, breadth first over the portals.
void CountHops(idRenderWorld & world, int playerArea)
{
    const int areas = world.NumAreas();
    s_hops.SetNum(areas);
    for (int i = 0; i < areas; ++i)
    {
        s_hops[i] = kFar;
    }

    // One queue, breadth first: an area is queued once, at its fewest hops.
    s_queue.SetNum(areas);
    int tail = 0;
    s_hops[playerArea] = 0;
    s_queue[tail++] = playerArea;
    for (int head = 0; head < tail; ++head)
    {
        const int area = s_queue[head];
        const int hops = s_hops[area] + 1;
        if (hops >= kFar)
        {
            continue;
        }

        const int portals = world.NumPortalsInArea(area);
        for (int p = 0; p < portals; ++p)
        {
            const exitPortal_t portal = world.GetPortal(area, p);
            const int other = portal.areas[0] == area ? portal.areas[1] : portal.areas[0];
            if (other >= 0 && other < areas && s_hops[other] > hops)
            {
                s_hops[other] = hops;
                s_queue[tail++] = other;
            }
        }
    }
}

// The fewest hops to any area the entity's bounds touch; kFar for one outside every area. An
// entity as large as the level (BoundsInAreas refuses 10,000 units) counts as near.
int EntityHops(idRenderWorld & world, idEntity & entity)
{
    int areas[kMaxEntityAreas];
    const idBounds & bounds = entity.GetPhysics()->GetAbsBounds();
    if (!bounds.IsCleared() && (bounds[1].x - bounds[0].x >= kMaxBoundsExtent || bounds[1].y - bounds[0].y >= kMaxBoundsExtent ||
                                bounds[1].z - bounds[0].z >= kMaxBoundsExtent))
    {
        return 0;
    }

    const int count = bounds.IsCleared() ? 0 : world.BoundsInAreas(bounds, areas, kMaxEntityAreas);
    int hops = kFar;
    for (int i = 0; i < count; ++i)
    {
        if (areas[i] >= 0 && areas[i] < s_hops.Num() && s_hops[areas[i]] < hops)
        {
            hops = s_hops[areas[i]];
        }
    }

    if (count == 0)
    {
        const int area = world.PointInArea(entity.GetPhysics()->GetOrigin());
        if (area >= 0 && area < s_hops.Num())
        {
            hops = s_hops[area];
        }
    }

    return hops;
}

// The area a point stands in. A player start can sit on an area's floor or just outside its
// brushes (mars_city1's does): then the area a player's box there touches.
int StandingArea(idRenderWorld & world, const idVec3 & origin)
{
    const int area = world.PointInArea(origin);
    if (area >= 0)
    {
        return area;
    }

    int areas[kMaxEntityAreas];
    const idBounds box(origin + idVec3(-16.0f, -16.0f, 0.0f), origin + idVec3(16.0f, 16.0f, 72.0f));
    return world.BoundsInAreas(box, areas, kMaxEntityAreas) > 0 ? areas[0] : -1;
}

const idList<idUserInterfaceLocal *> & Guis()
{
    return static_cast<idUserInterfaceManagerLocal *>(uiManager)->GetGuis();
}

void PageInEvery()
{
    const idList<idUserInterfaceLocal *> & guis = Guis();
    for (int i = 0; i < guis.Num(); ++i)
    {
        if (guis[i]->IsPagedOut())
        {
            guis[i]->PageIn();
            ++s_pageIns;
        }
    }
}

// Each GUI's fewest hops over the entities that hold it, then the pages in and out. Returns
// whether near GUIs are still paged out.
bool Pass(idRenderWorld & world)
{
    const idList<idUserInterfaceLocal *> & guis = Guis();
    s_guiHops.SetNum(guis.Num());
    for (int i = 0; i < guis.Num(); ++i)
    {
        s_guiHops[i] = -1;
    }

    for (idEntity * entity = gameLocal.spawnedEntities.Next(); entity != nullptr;
         entity = entity->spawnNode.Next())
    {
        const renderEntity_t * const render = entity->GetRenderEntity();
        if (render == nullptr)
        {
            continue;
        }

        int hops = -1;
        for (int j = 0; j < MAX_RENDERENTITY_GUI; ++j)
        {
            if (render->gui[j] == nullptr)
            {
                continue;
            }

            if (hops < 0)
            {
                hops = EntityHops(world, *entity);
            }

            const int index = guis.FindIndex(static_cast<idUserInterfaceLocal *>(render->gui[j]));
            if (index >= 0 && (s_guiHops[index] < 0 || hops < s_guiHops[index]))
            {
                s_guiHops[index] = hops;
            }
        }
    }

    int pageIns = 0;
    bool waiting = false;
    for (int i = 0; i < guis.Num(); ++i)
    {
        idUserInterfaceLocal * const gui = guis[i];
        const int hops = s_guiHops[i];
        if (hops < 0)
        {
            continue;
        }

        if (hops <= kPageInHops && gui->IsPagedOut())
        {
            if (pageIns == kPageInsPerPass)
            {
                waiting = true;
                continue;
            }

            gui->PageIn();
            ++pageIns;
            ++s_pageIns;
        }
        else if (hops > kPageOutHops && !gui->IsPagedOut() && !gui->Active())
        {
            gui->PageOut();
            ++s_pageOuts;
        }
    }

    return waiting;
}

} // namespace

namespace ps2::game::guis
{

void UpdateResidency()
{
    idRenderWorld * const world = gameRenderWorld;
    const idPlayer * const player = gameLocal.GetLocalPlayer();
    if (world == nullptr || (player == nullptr && !s_haveStart) || world->NumAreas() <= 0)
    {
        return;
    }

    if (!s_guiPaging.GetBool())
    {
        if (!s_pagingOff)
        {
            PageInEvery();
            s_pagingOff = true;
            s_playerArea = -1;
        }

        return;
    }

    s_pagingOff = false;
    // Before the player spawns (and in ps2_mapspawn, which spawns none) the player start stands in.
    const int area = StandingArea(*world, player != nullptr ? player->GetPhysics()->GetOrigin() : s_startOrigin);
    if (area >= 0 && area != s_playerArea)
    {
        s_playerArea = area;
        CountHops(*world, area);
    }
    else if ((++s_framesSincePass < kFramesPerPass && !s_pageInsWaiting) || s_playerArea < 0)
    {
        return;
    }

    s_framesSincePass = 0;
    s_pageInsWaiting = Pass(*world);
}

PS2_COLD_FUNC void BeginSpawn(const idMapFile & map)
{
    idRenderWorld * const world = gameRenderWorld;
    s_playerArea = -1;
    s_haveStart = false;
    if (world == nullptr || world->NumAreas() <= 0 || !s_guiPaging.GetBool())
    {
        return;
    }

    for (int i = 0; i < map.GetNumEntities(); ++i)
    {
        const idMapEntity * const entity = map.GetEntity(i);
        if (idStr::Icmp(entity->epairs.GetString("classname"), "info_player_start") != 0)
        {
            continue;
        }

        s_startOrigin = entity->epairs.GetVector("origin");
        s_haveStart = true;
        const int area = StandingArea(*world, s_startOrigin);
        if (area >= 0)
        {
            s_playerArea = area;
            CountHops(*world, area);
        }

        return;
    }
}

PS2_COLD_FUNC void EntitySpawned(idEntity & entity)
{
    idRenderWorld * const world = gameRenderWorld;
    const renderEntity_t * const render = entity.GetRenderEntity();
    if (world == nullptr || s_playerArea < 0 || render == nullptr || !s_guiPaging.GetBool())
    {
        return;
    }

    int hops = -1;
    for (int j = 0; j < MAX_RENDERENTITY_GUI; ++j)
    {
        idUserInterfaceLocal * const gui = static_cast<idUserInterfaceLocal *>(render->gui[j]);
        if (gui == nullptr || gui->IsPagedOut() || gui->Active())
        {
            continue;
        }

        if (hops < 0)
        {
            hops = EntityHops(*world, entity);
        }

        if (hops > kPageOutHops)
        {
            gui->PageOut();
            ++s_pageOuts;
        }
    }
}

PS2_COLD_FUNC void ResetResidency()
{
    s_playerArea = -1;
    s_haveStart = false;
    s_pageInsWaiting = false;
    s_framesSincePass = 0;
    s_hops.Clear();
    s_guiHops.Clear();
    s_queue.Clear();
    s_pageIns = 0;
    s_pageOuts = 0;
}

PS2_COLD_FUNC ResidencyStats GetResidencyStats()
{
    ResidencyStats stats{};
    const idList<idUserInterfaceLocal *> & guis = Guis();
    for (int i = 0; i < guis.Num(); ++i)
    {
        if (guis[i]->IsPagedOut())
        {
            ++stats.pagedOut;
            stats.imageBytes += guis[i]->PagedImageBytes();
        }
        else
        {
            ++stats.resident;
        }
    }

    stats.pageIns = s_pageIns;
    stats.pageOuts = s_pageOuts;
    return stats;
}

} // namespace ps2::game::guis

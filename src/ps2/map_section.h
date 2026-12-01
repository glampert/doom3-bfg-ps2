// ================================================================================================
// File: map_section.h
// Brief: The section of a sectioned map that the cooked loads read. A map too large for the heap is
// cooked into sections meeting at doors (the host's section cook), each with files of its own beside
// the map's: <map>.sectionN.d3me (its entities) and <map>.sectionN.d3wd (its render world). The game
// selects a section before the map loads and keeps it while the map plays, so every load of the map's
// files (idMapFile's parses, the render world's) reads the same one. Header-only: idlib's map file,
// the renderer and the game read it.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

namespace ps2
{

// The map's own files, not a section's.
static constexpr int kWholeMap = -1;

// One definition program-wide.
inline int g_mapSection = kWholeMap;

inline void SelectMapSection(int section)
{
    g_mapSection = section;
}

inline int SelectedMapSection()
{
    return g_mapSection;
}

} // namespace ps2

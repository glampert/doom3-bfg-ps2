// ================================================================================================
// File: language.h
// Brief: The English dictionary behind idLocalization and idStrId: the cooked file's hash index
// stays resident and its records are read on demand into a few cached pages, since a game looks
// up few strings at a time (a screen's labels, a GUI's text as it pages in, a spawn's names).
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

#include <tamtypes.h>

namespace ps2::ui::language
{

// The pages kept: a returned string stays valid until this many other pages have been read. With
// the cook's 8 KB pages, the menu's labels stay cached and mars_city1's load reads about 60 pages.
static constexpr u32 kCachedPages = 8;

struct Stats
{
    u32 entries;
    u32 pages;
    u32 lookups;     // keys asked for (strings starting with '#')
    u32 found;       // of those, keys the dictionary holds
    u32 pageReads;   // pages read from the file
    u32 pageHits;    // record reads a cached page served
};

// Opens path, a file of `bytes` with FNV-1a `checksum` and `entries` keys, reading and validating it
// whole; fatal when it is missing or invalid. The file stays open for the page reads.
PS2_COLD_FUNC void Open(const char * path, u32 bytes, u32 checksum, u32 entries);

PS2_COLD_FUNC void Close();

bool IsOpen();

// The number of keys (0 when closed).
u32 Count();

// The index of a key, case-insensitively; -1 when the dictionary is closed or lacks it.
int FindIndex(const char * key);

// The key or value of an index; nullptr outside the dictionary.
const char * Key(int index);
const char * Value(int index);

// The value a key resolves to, following values that name another key as idLangDict does;
// nullptr when the dictionary lacks it.
const char * Find(const char * key);

Stats GetStats();

} // namespace ps2::ui::language

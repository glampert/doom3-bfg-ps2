// ================================================================================================
// File: assets.h
// Brief: Own checked English fonts, localization and movie snapshots through UI use.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/ui/catalog.h"
#include "ps2/ui/swf_format.h"

class idFile;

namespace ps2::ui
{

// Opt in while the device/UI are idle, before any paletted images or fonts are loaded.
// Close movies, fonts and images before Shutdown. Retail construction is inactive; execution requires separate command/action admission.
void InitCatalog();
void ShutdownCatalog();
bool IsCatalogInitialized();

const CatalogView & GetCatalog();
bool FindFont(const char * requested, FontRecord & output);
idFile * OpenFont(const FontRecord & font);

// The fixed profile's movies are the shell (0), the dialog (1) and the player's HUD (2); each
// preparation admits one construction, and all can be resident at once. Execute opts into additional
// preflight. Render additionally requires a movie free of draw features the 2D backend cannot express.
static constexpr unsigned kHudMovie = 2;
void PrepareMovie(unsigned index, bool execute = false, bool render = false);

// Reads the movie profile and opens the English dictionary, once; movies do it as they prepare, and
// a visible map load before its window GUIs localize their text as they parse.
PS2_COLD_FUNC void OpenEnglish();

// The profile index of a native idSWF name ("swf/shell.swf"), or -1.
int MovieIndex(const char * name);
bool MovieExecutionAdmitted(int index);
bool MovieRenderAdmitted(int index);

// A drawn movie with screen placements: its atlas needs channel CLUTs before the first frame.
bool MovieUsesScreenBlending(int index);
idFile * OpenMovie(const char * logicalPath);
swf::Summary GetMovieSummary(int index);

void RegisterMaterials();
bool MaterialText(const char * name, char * output, std::size_t capacity);

} // namespace ps2::ui

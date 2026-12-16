// ================================================================================================
// File: runtime.h
// Brief: Request an orderly exit at the production loop's frame boundary.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"

#include <cstddef>

namespace ps2::system::runtime
{

void RequestQuit();
bool IsQuitRequested();

// The package selects headless/ntsc/pal before Common creates any device resources.
PS2_COLD_FUNC void ConfigurePresentation();
void InitPresentation();
void ShutdownPresentation(int frames);
bool HasPresentation();
void BeginPresentationFrame();
void PresentConsoleFrame(int frames);
void UpdateScreen(bool captureToImage);
// Captures the next completed presentation to a .tga basename at the package's root, as ps2_capture
// does; 'quiet' logs only its CONSOLE line. False when one is pending or the name is not a basename.
bool QueueCapture(const char * name, bool quiet);
// A map load (ExecuteMapChange) shows the map's loading screen (ui/loading_screen.h), which
// UpdateScreen redraws with ps2/load_progress.h's bar; the end logs each stage's time. Headless
// packages only time the load.
PS2_COLD_FUNC void BeginLoadingScreen(const char * map);
PS2_COLD_FUNC void EndLoadingScreen();
// idCommonLocal::CreateMainMenu after a map: the retail image pages a map load released load again,
// and the native menu it closed opens again, signed in.
PS2_COLD_FUNC void ReturnToFrontEnd();
void LogPresentationStatus(int frames);

// The visible presentation registers its device poll; Sys_GenerateEvents calls it each frame.
void SetEventGenerator(void (*generator)());

// The package's root, where base/, irx/, presentation.cfg and console.txt sit: "host:" until
// production's main sets the one the IOP boot found (iop_boot.h), and for every test image.
PS2_COLD_FUNC void SetPackageRoot(const char * root);
const char * PackageRoot();

// "<root>/<name>" for a file at the package's root. Fatal when it would not fit: a load-time path.
PS2_COLD_FUNC void PackageFile(char * output, size_t capacity, const char * name);

} // namespace ps2::system::runtime

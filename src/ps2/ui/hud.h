// ================================================================================================
// File: hud.h
// Brief: The player's HUD movie (idMenuHandler_HUD's): admitted, started on the game's clock, run in
// its own execution scope and drawn over the player's view.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/common.h"
#include "ps2/ui/swf_runtime.h"

#include <optional>

class idMenuHandler;
class idSWF;
class idSWFScriptFunction;

namespace ps2::ui
{

// A visible package that stages the retail movies gives the player a HUD; headless packages have
// no catalog and the player none.
PS2_COLD_FUNC bool HudAvailable();

// idMenuHandler::Initialize("hud"): the admitted HUD movie, executing and drawn, with the images a
// map load released loaded again. One at a time, outside a frame.
PS2_COLD_FUNC idSWF * CreateHudMovie();
bool IsHudMovie(const idSWF * movie);

// idMenuHandler::ActivateMenu for the HUD, once the handler installed its callbacks: admits them and
// starts the timeline on the game's clock.
PS2_COLD_FUNC void ActivateHudMovie(idMenuHandler & handler, bool show);

// idMenuHandler::Cleanup, before the handler deletes the movie.
PS2_COLD_FUNC void ReleaseHudMovie(const idSWF * movie);

// idMenuHandler::Update's drawing half, inside the player's view (idPlayer::DrawHUD): the timeline
// advances to the game's time, then the movie draws. A redraw between game frames advances nothing.
void DrawHud(idSWF & movie);

// The game's frames and the player's view drive the HUD through its screen's methods, which run the
// movie's frames and scripts: they do so in the HUD's execution scope. Opens none without a HUD, or
// inside another scope.
class HudScope final
{
public:
    HudScope();
    HudScope(const HudScope &) = delete;
    HudScope & operator=(const HudScope &) = delete;

private:
    std::optional<swf::ExecutionScope> m_scope;
};

#if PS2_D3BFG_ASSERTS
// The native callbacks the HUD's handler and screen installed, by identity.
bool IsHudCallback(const char * name, const idSWFScriptFunction * function, const idSWF * movie);
#endif // PS2_D3BFG_ASSERTS

// Logs the HUD's state with a capture of the player's view: whether a movie is open and active, the
// movies opened, its draws and timeline steps, and the callbacks pinned.
PS2_COLD_FUNC void HudStatus(const char * capture);

} // namespace ps2::ui

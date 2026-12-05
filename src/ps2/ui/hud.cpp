// ================================================================================================
// File: hud.cpp
// Brief: The player's HUD movie: idMenuHandler_HUD opens it through the menu seams, the game's frames
// and the player's view run it in its own execution scope, and it draws over the world.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "ps2/ui/hud.h"
#include "ps2/renderer/image_backend.h"
#include "ps2/renderer/render_system.h"
#include "ps2/system/heap.h"
#include "ps2/system/log.h"
#include "ps2/ui/assets.h"
#include "ps2/ui/draw.h"
#include "ps2/ui/menu.h"

// Included first and alone: the game's headers below need the engine's precompiled header.
#include <idlib/precompiled.h>

// The HUD handler and the game's clock.
#include <d3xp/Game_local.h>
#include <renderer/Font.h>

namespace
{

// The callbacks idMenuHandler::ActivateMenu installs before the movie starts, and the one the HUD
// screen's ShowScreen installs on the handler's first update.
static constexpr const char * kActivationCallbacks[] = { "updateMenuDisplay", "activateMenus" };
static constexpr const char * kScreenCallback = "toggleNewNotification";

// Prompt art and the HUD's atlas: catalog materials under these names.
static constexpr const char * kHudMaterialPrefixes[] = { "guis/assets/hud/", "generated/swf/hud" };

// Borrowed from the HUD handler, which deletes it after ReleaseHudMovie.
static idSWF * s_movie = nullptr;
static bool s_available = false;
static bool s_availabilityKnown = false;

// The handler's native callbacks, pinned by identity: the HUD's scripts may call only these.
static idSWFScriptVar s_activationCallbacks[static_cast<std::size_t>(ps2::ArrayLength(kActivationCallbacks))];
static idSWFScriptVar s_screenCallback;

// What the HUD did: movies opened, frames advanced and drawn.
static u32 s_opened = 0;
static u32 s_draws = 0;
static u32 s_steps = 0;

PS2_COLD_FUNC idSWFScriptVar PinCallback(idSWF & movie, const char * name)
{
    auto function = movie.GetGlobal(name);

    if (!function.IsFunction() || function.GetFunction()->IsScript()) [[unlikely]]
    {
        ps2::FatalError("retail HUD native callback missing: %s", name);
    }

    return function;
}

PS2_COLD_FUNC void RestoreImage(std::uint32_t index)
{
    ps2::ui::ImageRecord image;

    if (!ps2::ui::GetCatalog().GetImage(index, image)) [[unlikely]]
    {
        ps2::FatalError("retail HUD image outside the catalog");
    }

    ps2::renderer::RestoreRetailImage(image.name);
}

// A map load released every retail image the front end loaded; the HUD's materials and fonts keep
// theirs, so this loads exactly the HUD's again: its atlas, the prompt art its text can show, and its
// fonts' atlases and glyph sets.
PS2_COLD_FUNC void RestoreHudImages(idSWF & movie)
{
    const auto & catalog = ps2::ui::GetCatalog();

    for (std::uint32_t index = 0; index < catalog.MaterialCount(); ++index)
    {
        ps2::ui::MaterialRecord material;
        catalog.GetMaterial(index, material);

        for (const char * prefix : kHudMaterialPrefixes)
        {
            if (idStr::Cmpn(material.name, prefix, idStr::Length(prefix)) == 0)
            {
                RestoreImage(material.imageIndex);
            }
        }
    }

    const auto summary = ps2::ui::GetMovieSummary(static_cast<int>(ps2::ui::kHudMovie));

    for (std::uint32_t index = 0; index < summary.dictionary; ++index)
    {
        const idSWFDictionaryEntry * const entry = movie.GetDictionaryEntry(static_cast<int>(index));

        if (entry->type != SWF_DICT_FONT || entry->font == nullptr || entry->font->fontID == nullptr)
        {
            continue;
        }

        ps2::ui::FontRecord font;
        ps2::ui::GlyphSetRecord glyphs;

        // A font outside the catalog is a logical one, with no images.
        if (!catalog.FindFont(entry->font->fontID->GetName(), font))
        {
            continue;
        }

        RestoreImage(font.imageIndex);

        if (catalog.GetGlyphSet(font, glyphs))
        {
            RestoreImage(glyphs.imageIndex);
        }
    }
}

PS2_COLD_FUNC void ClearCallbacks()
{
    for (auto & callback : s_activationCallbacks)
    {
        callback = idSWFScriptVar();
    }

    s_screenCallback = idSWFScriptVar();
}

} // namespace

namespace ps2::ui
{

PS2_COLD_FUNC bool HudAvailable()
{
    if (!s_availabilityKnown)
    {
        s_available = IsCatalogInitialized() && fileSystem->FindFile("retail/movies.uim") != FIND_NO;
        s_availabilityKnown = true;
    }

    return s_available;
}

PS2_COLD_FUNC idSWF * CreateHudMovie()
{
    if (s_movie != nullptr || !HudAvailable() || renderer::FrameStarted()) [[unlikely]]
    {
        FatalError("the player's HUD needs a visible package with the retail movies, one at a time, outside a frame");
    }

    PrepareMovie(kHudMovie, true, true);
    s_movie = new (TAG_SWF) idSWF("hud", nullptr, true);

    if (!s_movie->IsLoaded()) [[unlikely]]
    {
        FatalError("retail HUD movie did not load");
    }

    RestoreHudImages(*s_movie);
    ++s_opened;

    const auto heap = system::heap::GetTotalStats();
    Log(LogLevel::Info, "[D3BFG] HUD opened count=%u heap=%zu/%zu/%zu\n", s_opened, heap.requestedBytes, heap.backingBytes,
        heap.allocationCount);
    return s_movie;
}

bool IsHudMovie(const idSWF * movie)
{
    return movie != nullptr && movie == s_movie;
}

PS2_COLD_FUNC void ActivateHudMovie(idMenuHandler & handler, bool show)
{
    idSWF * const movie = handler.GetGUI();

    if (movie == nullptr || movie != s_movie || renderer::FrameStarted()) [[unlikely]]
    {
        FatalError("retail HUD activation outside its movie");
    }

    if (!show)
    {
        const HudScope scope;
        movie->Activate(false);
        return;
    }

    // Showing the HUD again would install fresh callbacks; the player activates it once.
    if (movie->IsResourceExecution()) [[unlikely]]
    {
        FatalError("retail HUD re-activation unavailable");
    }

    for (int index = 0; index < ArrayLength(kActivationCallbacks); ++index)
    {
        s_activationCallbacks[index] = PinCallback(*movie, kActivationCallbacks[index]);
    }

    // The timeline follows the game's clock from its activation: frames run only as game time passes.
    // The player spawns outside the game's frames, so no scope is open yet.
    SetMovieClock(gameLocal.time);

    {
        const swf::ExecutionScope execution(movie->GetName());
        movie->EnableResourceExecution();
        movie->EnableResourceRender();
    }

    ClearMovieClock();
}

PS2_COLD_FUNC void ReleaseHudMovie(const idSWF * movie)
{
    if (movie == nullptr || movie != s_movie || renderer::FrameStarted()) [[unlikely]]
    {
        FatalError("retail HUD release outside its movie");
    }

    ClearCallbacks();
    s_movie = nullptr;
}

void DrawHud(idSWF & movie)
{
    PS2_AssertMsg(&movie == s_movie && movie.IsResourceRender() && swf::Active() && renderer::FrameStarted(),
                  "retail HUD drawing outside the player's view");

    // The screen installs its notification callback on the handler's first update, just before this.
    if (!s_screenCallback.IsFunction())
    {
        idSWFScriptVar installed = movie.GetGlobal(kScreenCallback);

        if (installed.IsFunction() && !installed.GetFunction()->IsScript())
        {
            s_screenCallback = installed;
        }
    }

    // Game time: a redraw between game frames, or a frame of the same time, advances nothing.
    const int time = gameLocal.time;
    s_steps += movie.AdvanceResourceExecution(time);

    renderSystem->SetGLState(0);
    renderSystem->SetColor(colorWhite);
    BeginSwfDraw();
    movie.Render(renderSystem, time);
    EndSwfDraw();
    renderSystem->SetColor(colorWhite);
    ++s_draws;
}

HudScope::HudScope()
{
    if (s_movie != nullptr && s_movie->IsResourceExecution() && !swf::Active())
    {
        m_scope.emplace(s_movie->GetName());
    }
}

#if PS2_D3BFG_ASSERTS
bool IsHudCallback(const char * name, const idSWFScriptFunction * function, const idSWF * movie)
{
    if (movie == nullptr || movie != s_movie || name == nullptr || function == nullptr)
    {
        return false;
    }

    for (int index = 0; index < ArrayLength(kActivationCallbacks); ++index)
    {
        if (idStr::Cmp(name, kActivationCallbacks[index]) == 0)
        {
            return s_activationCallbacks[index].IsFunction() && s_activationCallbacks[index].GetFunction() == function;
        }
    }

    return idStr::Cmp(name, kScreenCallback) == 0 && s_screenCallback.IsFunction() && s_screenCallback.GetFunction() == function;
}
#endif // PS2_D3BFG_ASSERTS

PS2_COLD_FUNC void HudStatus(const char * capture)
{
    Log(LogLevel::Info, "[D3BFG] HUD capture=%s movie=%d active=%d opened=%u draws=%u steps=%u callbacks=%d\n", capture,
        s_movie != nullptr ? 1 : 0,
        s_movie != nullptr && s_movie->IsActive() ? 1 : 0, s_opened, s_draws, s_steps,
        ArrayLength(kActivationCallbacks) + (s_screenCallback.IsFunction() ? 1 : 0));
}

} // namespace ps2::ui

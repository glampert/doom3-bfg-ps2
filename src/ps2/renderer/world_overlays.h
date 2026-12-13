// ================================================================================================
// File: world_overlays.h
// Brief: The seam id's overlay code (ModelOverlay.cpp) frees a wound's PS2 batches through: the world
// pass REFs them in place (world_models.cpp), so a block a chain may still read waits for it.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

namespace ps2::renderer::world
{

// Frees an overlay's batches (overlay_t::ps2Batches; null does nothing), after the last chain that
// drew them has run: id frees a wound when a new one takes its slot, maybe while that chain is in flight.
void RetireOverlayBatches(void * batches);

} // namespace ps2::renderer::world

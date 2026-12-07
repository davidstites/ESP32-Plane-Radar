#pragma once

#include <cstdint>

namespace ui {

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();

/**
 * Pixels (240x240 RGB332, row-major, one byte per pixel) of the radar frame currently on the
 * panel, or nullptr when there is none: the sprite was not allocated, the direct-draw fallback
 * is in use, or a status/QR screen has been drawn since. Read-only; valid until the next redraw.
 */
const uint8_t* radarFrameBuffer();

/** Marks the frame not current. Call before drawing anything else straight to the panel. */
void radarFrameInvalidate();

}  // namespace ui

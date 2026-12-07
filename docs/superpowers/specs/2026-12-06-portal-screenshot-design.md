# Portal screenshot (BMP) — design

Status: approved by David in conversation, 2026-12-06. Size: small change.

## Intent
Let the owner see what the radar is showing from the setup portal, without standing in front
of the device. A **Screenshot** button on `/info` returns the current radar frame as a BMP.

## Goals
- One click returns the frame being displayed, complete (never half-drawn).
- Nothing is copied or retained on the ESP32. No TTL, no stored snapshot.
- Peak extra heap is a few KB (palette + row chunk + the TCP connection).
- Pure logic in `lib/` with native tests, keeping the 100% `lib/` line-coverage gate.

## Non-goals
- Retention or a 5-minute hold, PNG, JPEG, auth, a board-button trigger.

## Anti-goals
- A transfer that causes a TLS/OTA failure, a watchdog reset, or a rollback of an unconfirmed
  OTA build.

## Constraints (from the code)
- Radar draws into `s_frame`, a 240x240 RGB332 `LGFX_Sprite` (57,600 B) that always holds the
  last complete frame (`src/ui/radar_display.cpp:58`, `:656-667`). The panel has no MISO, so
  it cannot be read back; the sprite can.
- The portal handler (`s_wm.process()`) and the redraw both run in `loop()` on the single-core
  C3. The handler can never interleave with `renderFrame()`, so no deferral flag is needed.
  Sending across several loop passes would reintroduce tearing, so the whole image is sent
  inside one handler call (the redraw is paused for that time).
- Lowest-ever free heap is about 38-42 KB; the TLS handshake needs a 32-49 KB contiguous block.
- During an unconfirmed OTA build the loop watchdog is armed (5 s, panic). A stalled handler
  would reset the board and blacklist the build.
- Other screens (QR, status) draw straight to `tft`, so the sprite is stale when the radar is
  not the active screen. If sprite allocation failed the display draws directly: nothing to read.

## Approaches
1. **Stream the live sprite as BMP (chosen).** ~0 retained heap, simple, no tearing.
2. Compress (RLE) a snapshot and hold it 5 minutes. Heap 3-10 KB, adds TTL and free-on-pressure
   logic. Rejected: not needed once retention was dropped.
3. PNG via `LGFXBase::createPng()`. Buffers the whole file and needs miniz compressor state
   (unmeasured, likely tens of KB). Rejected. JPEG has no encoder in LovyanGFX.

## Design
- **`lib/bmp_writer`** (`library.json` + `src/bmp_writer/`): builds the 1,078-byte header
  (file header, DIB header, 256-entry palette from RGB332) and maps output row index to sprite
  row (BMP is bottom-up). Total size 58,678 B. The palette swaps red and blue when
  `kDisplayRgbOrder` is set, so the file matches the screen, not the buffer. No Arduino dependencies.
- **Route** `GET /screenshot.bmp`, registered in `registerPortalRoutes` (`wifi_setup.cpp:407`),
  handler glue kept thin in `src/`. Sends fixed `Content-Length`, writes in small chunks
  (one row, 240 B) through a non-blocking sink (`bmp_writer::streamBytes`; `WiFiClient::write` can block ~10 s on a silent peer, past the 5 s loop watchdog), feeds the loop watchdog on every pass, aborts past a 8 s deadline (3 s truncated images during boot-time weather fetches).
  A transfer is done only once the client has acknowledged every byte, within the same 8 s. One that
  does not get there is reset with `tcp_abort` (`src/hardware/tcp_connection.cpp`): a plain close
  keeps the unsent data queued, which starved TLS of memory (`SO_LINGER` is compiled out).
- **Refusals (HTTP 503 + short text):** sprite not allocated; radar not the active screen; OTA
  check running (`services::ota::checkRunning()`); free heap or largest free block under a
  floor.
- **UI:** a Screenshot button/link on `/info` pointing at `/screenshot.bmp`. Placement on
  `/info` is the builder's call, chosen because the existing actions live there.

## Left to the builder
- Heap floor values: set from a measured run on the board (free heap and largest block with the
  sprite allocated, during an ADS-B fetch). They are a sanity check, not TLS protection. Set to
  30,000 B free and a 12,000 B largest block: the largest block measured 15.8-28.7 KB in normal
  use, so the first choice of 16,000 B could refuse a healthy device.
- Exact deadline and chunk size; verify the sprite's byte layout matches RGB332 so colours are
  correct; how the radar-is-active check is exposed.
- Whether a single stalled `WiFiClient::write` is bounded by the socket timeout (unverified);
  the deadline covers it either way.

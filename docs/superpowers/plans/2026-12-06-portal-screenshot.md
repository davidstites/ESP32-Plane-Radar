# Portal Screenshot (BMP) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A Screenshot button on `/info` that returns the radar frame currently on screen as an 8-bit BMP, streamed from the existing sprite with nothing copied or retained.

**Architecture:** Pure logic (BMP header/palette, row mapping, refusal guard, wrap-safe deadline) lives in `lib/bmp_writer` with native tests. `radar_display` exposes read access to the sprite buffer only while a complete radar frame is the current screen. A thin `GET /screenshot.bmp` handler in `wifi_setup.cpp` runs inside `loop()` (so it cannot interleave with a redraw), sends the whole image in one call in row-sized chunks, and aborts on a deadline.

**Tech Stack:** C++17, PlatformIO (`esp32-c3-devkitm-1`, Arduino), LovyanGFX sprite (RGB332), WiFiManager's Arduino `WebServer`, GoogleTest (`pio test -e native`).

**Spec:** `docs/superpowers/specs/2026-12-06-portal-screenshot-design.md`

## Global Constraints

- Image: 240x240, 8-bit palette BMP, bottom-up rows, header 1,078 bytes, total 58,678 bytes, fixed `Content-Length`.
- Nothing copied or retained: no snapshot, no TTL. Extra heap is a palette/row chunk only.
- The whole image is sent inside one handler call (never spread over loop passes: that would tear).
- Chunk = one row (240 B). Call `services::ota::feedLoopWdtIfArmed()` between chunks. Abort past an 8,000 ms deadline (ruling: 3 s truncated images while boot-time weather fetches slowed the link to 2-5 s).
- HTTP 503 with a short text body when: no complete radar frame is current (sprite not allocated, or QR/status screen showing); OTA check running (`services::ota::checkRunning()`); free heap or largest free block under the floors.
- No auth. No PNG/JPEG. No board-button trigger.
- `lib/` stays at 100% line coverage (`scripts/coverage.sh`). Build must be warning-free. Branch `feature/portal-screenshot-bmp`; never push to main. Commit trailer:
  `Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>` and `Claude-Session: https://claude.ai/code/session_01UYM26cpNbM3KnM6vykV4iD`.

## Review Focus

- `millis()` wraps during a transfer: the deadline must still compute elapsed time correctly (Task 1 test).
- Client disconnects or stalls mid-send: abort, stop writing, display resumes, no watchdog reset (Task 3, hardware check).
- Screen is the QR/status screen (sprite is stale): 503, never a stale image (Task 2 test, Task 3 hardware check).
- Sprite allocation failed (direct-draw fallback): 503 (Task 2).
- Unconfirmed OTA build with the loop watchdog armed and a slow client: no reset (Task 3 feeds the WDT; hardware check).
- Image width not a multiple of 4: BMP row padding is correct (Task 1 test with a 10x2 case).

---

### Task 1: `lib/bmp_writer` (pure logic)

**Files:**
- Create: `lib/bmp_writer/library.json` (copy the shape of `lib/button_logic/library.json`: name `bmp_writer`, `"platforms":"*"`, `"frameworks":"*"`)
- Create: `lib/bmp_writer/src/bmp_writer/bmp_writer.h`, `bmp_writer.cpp`
- Test: `test/test_bmp_writer/test_main.cpp`

**Interfaces:**
- Produces (namespace `bmp_writer`):
  - `constexpr size_t kHeaderSize = 1078;`
  - `size_t rowStride(uint16_t width)`: bytes per BMP row, padded to a multiple of 4.
  - `size_t totalSize(uint16_t width, uint16_t height)`: `kHeaderSize + rowStride(width) * height`.
  - `size_t writeHeader(uint8_t* out, size_t cap, uint16_t width, uint16_t height)`: writes file header, 40-byte DIB header, 256-entry BGRA palette; returns `kHeaderSize`, or `0` if `cap < kHeaderSize`.
  - `uint16_t sourceRow(uint16_t outRow, uint16_t height)`: sprite row for the Nth emitted row (`height - 1 - outRow`).
  - `enum class Refusal : uint8_t { None, NoFrame, OtaRunning, LowHeap }`
  - `Refusal checkRequest(bool frameAvailable, bool otaRunning, uint32_t heapFree, uint32_t largestBlock, uint32_t minFree, uint32_t minLargest)`: checked in that order; first failing wins.
  - `const char* refusalMessage(Refusal r)`: short text per refusal; `nullptr` for `None`.
  - `bool deadlineExpired(uint32_t startMs, uint32_t nowMs, uint32_t limitMs)`: `(nowMs - startMs) > limitMs` in unsigned arithmetic.

- [ ] **Step 1: Write failing tests** in `test/test_bmp_writer/test_main.cpp` (pattern: `test/test_button_tracker/test_main.cpp`, GoogleTest, boundary-style):
  - `TEST(BmpHeader, Layout240)`: after `writeHeader(buf, 1078, 240, 240)` returns 1078, assert `"BM"`; LE u32 at 2 = 58678; u32 at 10 = 1078; u32 at 14 = 40; i32 at 18 = 240; i32 at 22 = 240 (positive = bottom-up); u16 at 26 = 1; u16 at 28 = 8; u32 at 30 = 0; u32 at 34 = 57600; u32 at 46 = 256.
  - `TEST(BmpHeader, TooSmallBufferWritesNothing)`: `cap = 1077` returns 0 and leaves buffer untouched.
  - `TEST(BmpPalette, Rgb332Expansion)`: palette entry bytes are B,G,R,0 at offset 54 + 4*index. Index 0x00 = 00 00 00 00; 0xFF = FF FF FF 00; 0xE0 = 00 00 FF 00 (pure red); 0x1C = 00 FF 00 00; 0x03 = FF 00 00 00. Scale 3-bit by `*255/7` and 2-bit by `*255/3`.
  - `TEST(BmpSize, PadsRowsToFour)`: `rowStride(10) == 12`, `rowStride(240) == 240`, `totalSize(10, 2) == 1078 + 24`.
  - `TEST(BmpRows, BottomUp)`: `sourceRow(0, 240) == 239`, `sourceRow(239, 240) == 0`.
  - `TEST(Guard, OrderAndMessages)`: each refusal returned when only it fails; `NoFrame` beats `OtaRunning` beats `LowHeap`; `None` when all ok; heap exactly at floor is OK (`<` floor refuses); messages non-null and non-empty, `None` -> nullptr.
  - `TEST(Deadline, BoundaryAndWrap)`: elapsed == limit is not expired, limit+1 is; `start = 0xFFFFFF00, now = 0x100` with limit 1000 is not expired; with limit 100 is expired.
- [ ] **Step 2: Run** `pio test -e native -f test_bmp_writer`. Expected: build fails or tests fail (library not implemented).
- [ ] **Step 3: Implement** the interfaces above in `bmp_writer.{h,cpp}` (no Arduino includes; little-endian writes by hand, not struct casts).
- [ ] **Step 4: Run** `pio test -e native -f test_bmp_writer` then `pio test -e native` (all suites) and `scripts/coverage.sh`. Expected: all pass, 100% line coverage on `lib/`.
- [ ] **Step 5: Commit** `git add lib/bmp_writer test/test_bmp_writer && git commit` ("Add bmp_writer: BMP header, palette, row map, request guard" + trailer).

### Task 2: Radar frame access

**Files:**
- Modify: `include/ui/radar_display.h`, `src/ui/radar_display.cpp` (sprite at `:58`, `ensureFrameSprite` `:656-667`, `renderFrame` `:672-680`, direct-draw fallback `:684-698`)
- Modify: `src/ui/status_screens.cpp` (draw entry points at `:87`, `:145`, `:258`)

**Interfaces:**
- Produces (namespace `ui`):
  - `const uint8_t* radarFrameBuffer()`: pointer to the 240x240 RGB332 pixels (row-major, 240 B per row), or `nullptr` unless a complete radar frame is the screen content right now (sprite allocated, last draw went through the sprite and finished, no status/QR screen drawn since).
  - `void radarFrameInvalidate()`: marks the frame not current. Called at the start of every status/QR screen draw.
- `radarFrameBuffer()` becomes valid after `s_frame.pushSprite(0, 0)` in `renderFrame()`; invalid when the direct-draw fallback draws or when `radarFrameInvalidate()` runs.

- [ ] **Step 1: Add** a `static bool s_frame_current` plus the two functions; set `true` after the push in `renderFrame()`, `false` in the fallback path and in `radarFrameInvalidate()`. Return `s_frame.getBuffer()` (cast to `const uint8_t*`) only when `s_frame_current` and the sprite exists.
- [ ] **Step 2: Call** `ui::radarFrameInvalidate()` first thing in each status/QR draw function in `status_screens.cpp`.
- [ ] **Step 3: Build** `pio run -e supermini`. Expected: succeeds, zero warnings. (Hardware-glue; excluded from the `lib/` coverage gate, so no native test.)
- [ ] **Step 4: Commit** ("Expose the current radar frame buffer for screenshots").

### Task 3: `GET /screenshot.bmp` route

**Files:**
- Modify: `src/services/wifi_setup.cpp` (add handler near `handleInfoRoute` ~`:319`; register in `registerPortalRoutes` `:407-415` with `s_wm.server->on("/screenshot.bmp", HTTP_GET, handleScreenshotRoute)`)
- Modify: `include/config.h` (constants `kScreenshotDeadlineMs = 3000`, `kScreenshotMinFreeHeap`, `kScreenshotMinLargestBlock`)

**Interfaces:**
- Consumes: Task 1 (`bmp_writer::*`), Task 2 (`ui::radarFrameBuffer`), `services::ota::checkRunning()`, `services::ota::feedLoopWdtIfArmed()`, `ESP.getFreeHeap()`, `heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)`.
- Produces: `void handleScreenshotRoute()` (file-local).

- [ ] **Step 1: Implement `handleScreenshotRoute()`**:
  1. `bmp_writer::checkRequest(...)` using `ui::radarFrameBuffer() != nullptr`; on a refusal, `send(503, "text/plain", refusalMessage(r))` and return.
  2. Else send headers by hand: `Content-Type: image/bmp`, `Content-Length: bmp_writer::totalSize(240,240)`, `Content-Disposition: inline; filename=radar.bmp`, `Cache-Control: no-store` (use `setContentLength` + `send(200, "image/bmp", "")` or the library equivalent that avoids chunked encoding).
  3. Write the 1,078-byte header from a local array, then for each output row `i`, write 240 bytes from `buf + bmp_writer::sourceRow(i, 240) * 240`. After each chunk call `feedLoopWdtIfArmed()`; stop (and `s_wm.server->client().stop()`) if a write returns short or `deadlineExpired(start, millis(), kScreenshotDeadlineMs)`.
  4. Capture `buf` once at the start; do not call back into drawing during the send.
- [ ] **Step 2: Pick floors by measurement.** Log free heap and largest block at the start of the handler on the real board during an ADS-B fetch; set `kScreenshotMinFreeHeap`/`kScreenshotMinLargestBlock` (spec: TLS needs a 32-49 KB contiguous block, lowest-ever free heap ~38-42 KB) as a sanity check against a starved heap (measured steady-state largest block was 22-26 KB, already below the TLS requirement, so the floors cannot guarantee TLS headroom). Record the measured numbers in the commit message.
- [ ] **Step 3: Build** `pio run -e supermini`; zero warnings.
- [ ] **Step 4: Hardware check** (flash per memory: `--upload-port /dev/cu.usbmodem101`; confirm the running build first, since OTA can overwrite a dev flash). With `curl -o /tmp/r.bmp http://plane-radar.local/screenshot.bmp`: file is exactly 58,678 bytes and opens as the radar; repeat 20x, heap stays flat; request while the QR screen shows returns 503; kill `curl` mid-transfer, display and ADS-B keep running; time the freeze and note it.
- [ ] **Step 5: Commit** ("Add GET /screenshot.bmp streaming the live radar frame").

### Task 4: `/info` button and docs

**Files:**
- Modify: `src/services/wifi_setup.cpp` (`handleInfoRoute` page assembly, near `:365-370`)
- Modify: `README.md` (portal routes section)

- [ ] **Step 1: Add** a Screenshot link/button to the `/info` page (accepted deviation: built as a GET `<form>` with a `<button>`, not an `<a>`, to reuse the existing `button` style with no new CSS) (an `<a href="/screenshot.bmp">` styled as the existing buttons; reuse classes from `include/services/portal_style.h`; respect the 3 KB `kPortalHeadHtml` budget, so add no new CSS if an existing class fits).
- [ ] **Step 2: Document** the route, the 503 cases, and the brief display freeze in `README.md`.
- [ ] **Step 3: Build** `pio run -e supermini` and run `pio test -e native` + `scripts/coverage.sh` (still 100%).
- [ ] **Step 4: Hardware check:** open `/info` in a browser, click Screenshot, image shows the radar; the nav bar still renders.
- [ ] **Step 5: Commit**, then self-review `git diff main...HEAD` (heap/threading/error paths per CLAUDE.md) and open the PR on the branch.

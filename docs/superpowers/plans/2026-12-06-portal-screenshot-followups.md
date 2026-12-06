# Portal Screenshot Follow-ups Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close the six minor findings the final review of `/screenshot.bmp` deferred, each by fixing it or recording why it needs no change.

**Architecture:** Small, independent edits on top of branch `feature/portal-screenshot-bmp` (or a follow-up branch if that has merged): one behavioural change in the screenshot sink, one compile-time guard plus wording corrections, and two on-board measurements whose results decide whether any code change is needed.

**Tech Stack:** C++17, PlatformIO (`supermini` env), GoogleTest (`pio test -e native`), FreeRTOS stack-watermark API.

**Spec:** `docs/superpowers/specs/2026-12-06-portal-screenshot-design.md` (original plan: `docs/superpowers/plans/2026-12-06-portal-screenshot.md`)

## Global Constraints

- `lib/` stays at 100% line coverage (`scripts/coverage.sh`); `pio test -e native` fully green; `pio run -e supermini` warning-free (the one warning in the framework's `esp32-hal-uart.c` on a fresh build is not ours).
- No behaviour change to the happy path: image stays 58,678 B, 240x240, bottom-up 8-bit BMP; refusals stay 503; deadline stays `config::kScreenshotDeadlineMs` (8000).
- Minimal changes only: touch nothing outside the six findings.
- Flash with `--upload-port /dev/cu.usbmodem101` (the C3, not the classic ESP32); confirm the running build first, since OTA can replace a dev flash.
- Commit trailer: `Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>` and `Claude-Session: https://claude.ai/code/session_01UYM26cpNbM3KnM6vykV4iD`. Never push to main.

## Review Focus

- A screenshot in flight when an OTA check starts must end cleanly: truncated image, socket closed, display and OTA unaffected.
- A screenshot that is NOT overlapping an OTA check must be unchanged (no spurious aborts from the new check).
- Changing `ui::radar::kSize` to a value not divisible by 4 must fail the build, not serve a corrupt BMP.
- Stack headroom measured on the screenshot path, not assumed.

---

### Task 1: Abort a screenshot when an OTA check starts (finding: OTA can start mid-transfer)

**Files:**
- Modify: `src/services/wifi_setup.cpp` (`ScreenshotSink::tryWrite`)

**Interfaces:**
- Consumes: `services::ota::checkRunning() -> bool` (`include/services/ota_service.h:26`), `bmp_writer::StreamSink::tryWrite` contract (negative = connection failed).
- Produces: no new symbols.

- [ ] **Step 1: Make `ScreenshotSink::tryWrite` return `-1` when `services::ota::checkRunning()` is true**, before the `select()`. The existing `Failed` path then logs "failed", closes the socket and frees the loop; no pump or library change is needed. This is glue in `src/` (excluded from the coverage gate) and the pump's `Failed` result is already tested (`Stream.ConnectionErrorFailsKeepingWhatWasSent`), so there is no new native test.
- [ ] **Step 2: Build.** Run `pio run -e supermini`. Expected: succeeds, no new warnings.
- [ ] **Step 3: Hardware regression check.** Flash; run 20 sequential `curl -o /dev/null -w "%{http_code} %{size_download}\n" http://<ip>/screenshot.bmp`. Expected: all `200 58678` (the new check must not fire when no OTA check runs).
- [ ] **Step 4: Overlap check, best effort.** If an OTA check can be forced on the dev board (see `docs/ota-acceptance.md`), start a throttled screenshot and force a check; expected: serial shows `screenshot: transfer failed at row N`, then the OTA check proceeds. If a check cannot be forced cheaply, say so in the commit message instead of claiming it was tested.
- [ ] **Step 5: Commit** ("Abort a screenshot when an OTA check starts").

### Task 2: Compile-time row-stride guard and wording corrections (findings: row stride assumption; floors wording; button is a form)

**Files:**
- Modify: `src/services/wifi_setup.cpp` (`handleScreenshotRoute`, next to `constexpr uint16_t kDim`)
- Modify: `include/config.h` (comment above `kScreenshotMinFreeHeap`)
- Modify: `docs/superpowers/specs/2026-12-06-portal-screenshot-design.md`, `docs/superpowers/plans/2026-12-06-portal-screenshot.md`

**Interfaces:**
- Consumes: `bmp_writer::rowStride(uint16_t) -> size_t`, `ui::radar::kSize`.
- Produces: none.

- [ ] **Step 1: Add `static_assert(kDim % 4 == 0, "BMP rows are padded to 4 bytes; the handler writes unpadded rows");`** after `kDim`. Proof it works: temporarily set `kDim` to 242, run `pio run -e supermini`, expect a compile error quoting the message, then restore. (Compile-time guard: the build is the test.)
- [ ] **Step 2: Correct the floors wording.** In the `config.h` comment, state that the two floors are a sanity check against an already-starved heap, not a guarantee that TLS keeps its 32-49 KB block (measured steady-state largest block is 22.5-25.6 KB, below that). Make the same correction in the spec's "Left to the builder" and the plan's Task 3 Step 2 text.
- [ ] **Step 3: Record that the `/info` Screenshot button is a GET `<form>` (not the `<a>` the plan named) as an accepted deviation** in the plan's Task 4 Step 1, with one line why (reuses the existing `button` style, no new CSS under the 3 KB head budget).
- [ ] **Step 4: Verify.** Run `pio run -e supermini` (clean build passes) and `pio test -e native` (unchanged green).
- [ ] **Step 5: Commit** ("Guard the screenshot row stride at compile time; correct the floors wording").

### Task 3: Measure stack headroom and the zero-length log warning (findings: 1,078 B header on the loop stack; "content length is zero" warning)

**Files:**
- Modify (temporary, reverted before commit unless a fix is needed): `src/services/wifi_setup.cpp`
- Inspect: `platformio.ini` (core debug level), serial logs

- [ ] **Step 1: Stack.** Temporarily log `uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t)` at the end of `handleScreenshotRoute`; flash; request 20 screenshots, including some during a boot-time weather fetch; record the lowest value seen.
- [ ] **Step 2: Decide.** If the lowest headroom is >= 1,024 B, remove the temporary log and record the number in the commit message (no code change). If it is lower, make the 1,078 B header array `static` (single-threaded handler, so safe) and re-measure; record both numbers.
- [ ] **Step 3: Log warning.** Check `build_flags` for `-DCORE_DEBUG_LEVEL`; capture the serial log across 10 screenshot requests and grep for `content length is zero`. Expected: absent. If absent, no change (the warning is compiled out at this level). If present, replace `send(200, "image/bmp", "")` with a path that sends the headers without the empty-body warning, and re-run Task 1 Step 3.
- [ ] **Step 4: Verify.** `pio run -e supermini` warning-free, `pio test -e native` green, screenshot still `200 58678`.
- [ ] **Step 5: Commit** with the measured numbers in the message ("Measure screenshot stack headroom; no change needed" or the fix).

---

## Self-review against the six deferred minors

| Finding | Where addressed |
|---|---|
| OTA check can start mid-transfer | Task 1 |
| Floors do not protect the TLS block (wording) | Task 2 Step 2 |
| Row stride assumed to be a multiple of 4 | Task 2 Step 1 |
| 1,078 B header on the loop stack | Task 3 Steps 1-2 |
| "content length is zero" log_w | Task 3 Step 3 |
| `/info` button is a form, not a link | Task 2 Step 3 (accepted deviation) |

## Results (2026-12-06)

- **Task 3 stack:** lowest loop-stack headroom on the screenshot path was 4,240 B across 20 requests plus silent-client runs, including boot-time weather fetches. That is above the 1,024 B bar, so the 1,078 B header stays on the stack; no code change.
- **Task 3 log warning:** `content length is zero` appeared 0 times in the serial log; no change.
- **Task 1 overlap:** not evidenced. The OTA check started at about 540 s, after the last silent client had ended (about 420 s), so no screenshot was in flight. The no-OTA path was unchanged: 12 of 20 requests returned `200 58678`; 7 returned 503 (21 B) and 1 was a truncated 200 (5,398 B), both during boot-time load. Silent clients were cut at 8.0 s as designed.
- Observed during silent-client runs: one `SSL - Memory allocation failed` on a weather fetch and a largest free block of 14,836 B while a stalled transfer held its socket. Root cause found later the same day: a plain close kept unsent data queued for a stalled or vanished client. With six such sockets held, 37 ADS-B fetches in a row failed; after resetting failed transfers with `tcp_abort`, the same test had 0 failures in 54 fetches.

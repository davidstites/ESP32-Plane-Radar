# Portal Screenshot Open Items Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close every open item on PR #60 with evidence from the board: the 503 refusals, the leftover-data case, a truly vanished client, the abort when an OTA check starts, and an independent review.

**Architecture:** One small diagnostic line and one behaviour change (a finished transfer must also be acknowledged, else it is reset), with the wait logic in `lib/bmp_writer` under host tests and the lwIP access in `src/hardware/`. Everything else is hardware proof using temporary builds that are never committed.

**Tech Stack:** C++17, PlatformIO (`supermini`, `native`), GoogleTest, lwIP raw API, macOS `pfctl` (needs `sudo`).

**Spec:** `docs/superpowers/specs/2026-12-06-portal-screenshot-design.md`

## Global Constraints

- Branch `feature/portal-screenshot-bmp` (PR #60). Push there only; never to main.
- `lib/` stays at 100% line coverage (`scripts/coverage.sh`); `pio test -e native` green; `pio run -e supermini` has no warnings beyond the framework's `esp32-hal-uart.c` one.
- Happy path unchanged: 240x240 8-bit BMP, 58,678 B; deadline `config::kScreenshotDeadlineMs` (8000) covers sending **and** draining.
- Temporary instrumentation and test-only build settings are reverted before every commit.
- Flash with `--upload-port /dev/cu.usbmodem101`. Long board tests run under `caffeinate -i`. Scripts and logs go in the session scratchpad.
- Reset without reflashing: `/opt/homebrew/Cellar/platformio/6.2.0_1/libexec/bin/python ~/.platformio/packages/tool-esptoolpy/esptool.py --chip esp32c3 --port /dev/cu.usbmodem101 chip_id`
- **Heap probe** (temporary, used by Tasks 3 and 4): in `net_worker.cpp`'s `kPollAdsb` case, print `T <s> <poll|closed> <ok> free <heap> big <largest> <second largest>` after each fetch, and call `adsb::closeConnection()` every 30 s so reconnecting is retested.

## What is already known

- The 20-request run (12 OK, 7 refused, 1 truncated): the serial log shows one transfer timing out at 8 s (the Mac was cycling through sleep), then eight requests with a largest free block of 14,836 B, under the 16,000 B floor. So the refusals were **low memory**, left over from the abandoned transfer. Task 3's control run confirms this by reproduction.
- The 4-of-20 refusals right after flashing: reason unknown (Task 5).

## Review Focus

- A client that receives everything and acknowledges slowly (weak Wi-Fi) must still get the whole image, not a reset.
- A client that closes the connection the moment it has the last byte must not be reported as a failure that matters (no crash, no effect on the next request).
- A client that vanishes at any point must leave no queued data on the board after 8 s.
- A reset must never hit a different connection than the screenshot's (ADS-B, METAR, OTA).
- Repeated vanished clients must not stop ADS-B fetches or OTA checks.

---

### Task 1: Log why a screenshot was refused

**Files:** Modify `src/services/wifi_setup.cpp` (`handleScreenshotRoute`, the refusal branch).

**Interfaces:** Consumes `bmp_writer::refusalMessage(Refusal) -> const char*`. Produces the serial line `screenshot: refused: <message>` used by Tasks 3-5.

- [ ] **Step 1:** Print `screenshot: refused: <refusalMessage(refusal)>` before the 503 is sent. Glue only; the messages are already tested.
- [ ] **Step 2:** `pio run -e supermini`. Expected: SUCCESS, no new warnings.
- [ ] **Step 3:** Commit ("Log why a screenshot was refused").

### Task 2: Reset a "finished" transfer whose data is never acknowledged

**Files:**
- Modify: `lib/bmp_writer/src/bmp_writer/bmp_writer.h`, `bmp_writer.cpp`
- Test: `test/test_bmp_writer/test_main.cpp`
- Rename: `include/hardware/tcp_abort.h` -> `tcp_connection.h`, `src/hardware/tcp_abort.cpp` -> `tcp_connection.cpp`
- Modify: `src/services/wifi_setup.cpp`

**Interfaces:**
- Produces in `StreamSink`: `virtual int pendingBytes() = 0;` (> 0 not yet acknowledged, 0 all acknowledged, < 0 connection gone; may block up to 100 ms before reporting > 0).
- Produces: `StreamResult awaitDrain(StreamSink& sink, uint32_t startMs, uint32_t limitMs);` calls `tick()` then `pendingBytes()` each pass.
- Produces: `int tcpUnackedBytes(int fd);` (`snd_lbb - lastack`, or -1 if no active connection) beside the existing `void tcpAbortConnection(int fd);`.

- [ ] **Step 1: Write the failing tests** (extend `FakeSink` with a scripted `pending` list):

| Test | Script | Expect |
|---|---|---|
| `Drain.AlreadyAcknowledgedIsDone` | pending 0 | `Done` |
| `Drain.WaitsForTheLastAcknowledgement` | 500, 100, 0 | `Done`, 3 ticks |
| `Drain.NeverAcknowledgedTimesOut` | always 500, clock advances | `Timeout` after `limitMs` |
| `Drain.ConnectionGoneFails` | 500, -1 | `Failed` |
| `Drain.AcknowledgedAtTheDeadlineIsDone` | clock past limit, pending 0 | `Done` |

- [ ] **Step 2:** `pio test -e native -f test_bmp_writer`. Expected: FAIL to compile (`awaitDrain` undeclared).
- [ ] **Step 3:** Implement `awaitDrain`. Re-run: PASS. Then `pio test -e native` and `scripts/coverage.sh`: all pass, `lib/` 100%.
- [ ] **Step 4:** Move the abort code into `tcp_connection.cpp` and add `tcpUnackedBytes`. Share one helper that finds the pcb on the lwIP task via `tcpip_api_call`; do not duplicate the matching.
- [ ] **Step 5:** In the sink, `pendingBytes()` returns -1 when an OTA check is running (same rule as `tryWrite`), else `tcpUnackedBytes(fd)`, with `delay(10)` when > 0. After the last row, if the result is `Done`, call `awaitDrain` with the same `start`. Any non-`Done` result aborts as today. Log `screenshot: sent and acknowledged in <ms> ms` on success.
- [ ] **Step 6:** Flash; 30 requests. Expected: 30 x `200 58678`, 30 acknowledged lines. Record the typical and worst ms.
- [ ] **Step 7:** Commit ("Reset a screenshot whose data is never acknowledged").

### Task 3: Prove a truly vanished client leaves nothing behind

**Files:** scratchpad only: `vanish.sh`, `vanish_client.py`.

- [ ] **Step 1:** `vanish_client.py`: connect with a 2 KB receive buffer, print the local port, send the request, never read, sleep until killed.
- [ ] **Step 2:** `vanish.sh <board-ip> 6`, run with `sudo`: enable pf (`pfctl -E`, keep the token); for each of 6 clients, wait 1 s after its request, then add `block drop quick` rules for **that port only**, both directions, and `pfctl -k <board-ip>`; next client 10 s later; hold 150 s; print `pfctl -v -s rules` counters; an `EXIT` trap restores `/etc/pf.conf` and releases the token. It blocks only the board, only on those ports.
- [ ] **Step 3: Control (David runs the sudo command).** Flash a temporary build with the abort call removed, plus the heap probe. After the first client's transfer times out, send 7 screenshot requests, then continue. Expected: block counters > 0 (packets really dropped); failed fetches and/or `screenshot: refused: low memory, try again`. **If neither appears, the test does not reproduce the problem: stop and report.**
- [ ] **Step 4: With the fix.** Same run on the branch plus heap probe. Expected: 6 timeouts, 7 x `200 58678`, 0 failed fetches, free heap after `closed` lines within 5 KB of the idle value.
- [ ] **Step 5:** Revert instrumentation; record both results in this file; commit.

If `sudo` is not available, stop and say the item stays unproven; the never-reading-socket test is not a substitute.

**Results (2026-12-06): proven, with one limit.** David ran the `pf` script: six clients, then 150 s of hold, per image. Control = reset removed, 16,000 B floor; fix = reset in, 12,000 B floor.

| | Control | With the reset |
|---|---|---|
| Failed ADS-B fetches (`-32512 SSL - Memory allocation failed`) | **37 of 54** | 1 of 50 |
| Free heap after a forced reconnect, at the end | 64,696 B (stuck) | 98,324 B (idle 99,888 B) |
| Seven requests after the first client | 7 x `200` | 7 x `200` |
| Refusals | one `low memory` | none |

Dropped-packet counters were above 0 in both runs, so packets really were lost. The control kept sending to earlier clients during the hold; with the reset only the last client, still inside its 8 s, had any.

The one failure with the reset happened while the first client's transfer was still in flight (before its timeout line), right after the probe forced a reconnect; the next fetch succeeded. A follow-up with 36 stalled (not vanished) transfers and 13 forced reconnects had 0 failures in 79 polls, so that cause is likely but not reproduced. The reset frees memory at 8 s; it cannot help a reconnect attempted before then.

### Task 4: Prove the abort when an OTA check starts

**Files:** temporary: `include/config.h` (`kOtaFirstCheckMs` = 45 s), heap probe. Scratchpad: `ota_overlap.sh`.

- [ ] **Step 1:** Build with `PLATFORMIO_BUILD_FLAGS=-DPLANE_RADAR_BUILD=999999` so the check cannot install over the test build. Flash.
- [ ] **Step 2:** `ota_overlap.sh`: 5 times, reset the board, capture serial, and from 20 s to 90 s after boot keep a never-reading screenshot client open, starting a new one every 8.3 s.
- [ ] **Step 3:** Expected in at least 3 of 5 boots: `ota: check starting` followed, before `ota: check ->`, by `screenshot: transfer failed at row N after X ms` with X < 8000; then `ota: check -> already_current`; no reset. A request made during the check logs `screenshot: refused: update in progress`.
- [ ] **Step 4:** If a check fails with `fetch_failed`, run 5 control boots with no client and report both rates; do not call it fixed or broken from one run.
- [ ] **Step 5:** Revert; flash a clean build; record the lines in this file; commit.

**Results (2026-12-06): proven.** Test build 999999, first check at 45 s, 5 boots with a never-reading client.

| Boot | Transfer cut by the check | Check result |
|---|---|---|
| 1 | `failed at row 152 after 7839 ms` | `server_rollback (build 9)` |
| 2 | `failed at row 152 after 7699 ms` | `not_modified` |
| 3 | `failed at row 152 after 7852 ms` | `not_modified` |
| 4 | `failed at row 152 after 6638 ms` | `not_modified` |
| 5 | none (check started between two clients) | `not_modified` |

No reset; 0 failed ADS-B fetches in 94 polls; requests during a check logged `refused: update in progress`. `server_rollback`, not `already_current`, is correct for a build newer than the published one. Boot 4 also logged two `low memory` refusals later on, at a largest block of 15,860 B (floor 16,000): see Task 5.

### Task 5: Find the cause of the refusals right after boot

**Files:** scratchpad `boot503.sh`.

- [ ] **Step 1:** On the clean branch build: 5 resets plus 1 fresh flash. Each time, from the first HTTP answer, send 20 requests; record status, body and the serial lines.
- [ ] **Step 2: Decide by reason.**
  - `no radar frame on screen`: expected before the first draw; document in the README sentence on 503s.
  - `low memory, try again` that clears within 60 s: expected during boot fetches; record the largest-block values; leave the floors.
  - `low memory` lasting over 60 s, or any other reason: a bug; stop and report.
  - No refusal in 6 trials: say the cause was not reproduced. Task 1's log line will name it next time.
- [ ] **Step 3:** Record results in this file; commit.

**Results (2026-12-06): not reproduced.** 1 fresh flash + 5 resets, 20 requests from the first HTTP answer and 20 more 60 s later: 240 x `200 58678`, no refusals or stalls, median 0.52 s, worst 1.68 s. A first attempt was discarded: the Mac slept under `caffeinate -i` and OTA replaced the build mid-trial (`-s -i` fixed it).

Open risk: the 16,000 B largest-block floor assumed a steady state of 22-26 KB. Measured here: 16,372-28,660 B, steady within a boot; 15,860 B was seen in Task 4's boots (probe build) and caused two refusals. It is the likely cause of the original refusals, but that is not shown. Floor unchanged.

Floor then lowered to 12,000 B (requested by David). Checked with a temporary build that squeezed the largest block to 13,300-13,812 B for each request: 80 of 80 `200 58678`, no ADS-B errors or resets. Squeezed transfers were slower (second run: median 0.64 s, against 0.39 s unsqueezed just before; first run 1.69 s while pings were also being lost). Blocks between 12,000 and 13,300 B were not tested.

### Task 6: Independent review of the lwIP code

- [ ] **Step 1:** Dispatch one fresh reviewer on the most capable model over `69fc132..HEAD`, with this plan's Review Focus. Ask it to check against the framework source: pcb lifetime around `tcp_abort`, which lists a live connection can be in, `tcpip_api_call` use without core locking, IPv4 matching, and the socket's state when `close()` follows.
- [ ] **Step 2:** Fix Critical and Important findings in one pass (failing test first where host-testable, otherwise a named board check); list Minor ones for David.
- [ ] **Step 3:** If code changed, repeat Task 2 Step 6 and Task 3 Step 4.

**Results (2026-12-06):** reviewed by one fresh Opus 5.5 reviewer (Fable needs paid credits). 0 Critical, 0 Important; no code change, so Step 3 does not apply. lwIP's `.c` sources are not installed, so its internal behaviour is inferred from upstream 2.1. Minor, not fixed: a client at about 6.6-7.3 KB/s now gets a truncated image where `close()` used to deliver the tail; a delivered image can log `failed at row 240` if the client resets; the connection match ignores the local address.

### Task 7: Update the record

- [ ] **Step 1:** Update the spec's route bullet (drain, then reset) and the PR #60 description: each item as proven, with its numbers, or still open, with why.
- [ ] **Step 2:** `pio test -e native` and `pio run -e supermini` once more; push; flash a clean build.

**Results (2026-12-06):** 492/492 host tests, `lib/` 100%, build clean; spec and PR #60 updated.

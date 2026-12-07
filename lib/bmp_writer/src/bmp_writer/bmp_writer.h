#pragma once

#include <cstddef>
#include <cstdint>

namespace bmp_writer {

/** File header (14) + DIB header (40) + 256-entry BGRA palette (1024). */
constexpr size_t kHeaderSize = 1078;

/** Bytes per BMP pixel row, padded to a multiple of 4. */
size_t rowStride(uint16_t width);

/** Whole file size: header plus padded rows. */
size_t totalSize(uint16_t width, uint16_t height);

/**
 * Writes the header of a bottom-up 8-bit BMP whose palette maps RGB332 indices to colour.
 * swapRedBlue: set for a panel that shows red and blue swapped, so the file matches the screen
 * rather than the frame buffer.
 * Returns kHeaderSize, or 0 (and writes nothing) when cap < kHeaderSize.
 */
size_t writeHeader(uint8_t* out, size_t cap, uint16_t width, uint16_t height, bool swapRedBlue);

/** Source (top-down) row to emit as the Nth BMP row, since BMP rows run bottom-up. */
uint16_t sourceRow(uint16_t outRow, uint16_t height);

enum class Refusal : uint8_t { None, NoFrame, OtaRunning, LowHeap };

/** First failing check wins, in the order NoFrame, OtaRunning, LowHeap. */
Refusal checkRequest(bool frameAvailable, bool otaRunning, uint32_t heapFree, uint32_t largestBlock,
                     uint32_t minFree, uint32_t minLargest);

/** Short body text for a refusal; nullptr for Refusal::None. */
const char* refusalMessage(Refusal r);

/** True once more than limitMs has elapsed since startMs; correct across a millis() wrap. */
bool deadlineExpired(uint32_t startMs, uint32_t nowMs, uint32_t limitMs);

/**
 * Where streamBytes() sends bytes. tryWrite() must never block for long (tens of ms at most):
 * the pump's deadline and watchdog feeding only run between calls.
 */
class StreamSink {
 public:
  /** Bytes accepted now (> 0), 0 if the peer was not ready, < 0 if the connection failed. */
  virtual int tryWrite(const uint8_t* data, size_t len) = 0;
  /**
   * Bytes written but not yet acknowledged by the peer: 0 when all of them are, < 0 if the
   * connection is gone. May wait up to 100 ms before reporting > 0.
   */
  virtual int pendingBytes() = 0;
  virtual uint32_t nowMs() = 0;
  /** Called at the start of every pass, including stalled ones (feeds the loop watchdog). */
  virtual void tick() = 0;

 protected:
  // Never deleted through the interface (the pump only holds references).
  ~StreamSink() = default;
};

enum class StreamResult : uint8_t { Done, Failed, Timeout };

/**
 * Pushes len bytes through the sink, one non-blocking pass at a time. Gives up with Timeout once
 * more than limitMs has passed since startMs without finishing, and with Failed on a sink error.
 * The deadline is also checked on entry, so repeated calls sharing one startMs stay bounded.
 */
StreamResult streamBytes(StreamSink& sink, const uint8_t* data, size_t len, uint32_t startMs, uint32_t limitMs);

/**
 * Waits for the peer to acknowledge everything written, since accepted bytes may still be queued.
 * Same results and deadline as streamBytes(), except that an acknowledgement seen after the
 * deadline still counts as Done.
 */
StreamResult awaitDrain(StreamSink& sink, uint32_t startMs, uint32_t limitMs);

}  // namespace bmp_writer

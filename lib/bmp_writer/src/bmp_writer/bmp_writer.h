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
 * Returns kHeaderSize, or 0 (and writes nothing) when cap < kHeaderSize.
 */
size_t writeHeader(uint8_t* out, size_t cap, uint16_t width, uint16_t height);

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

}  // namespace bmp_writer

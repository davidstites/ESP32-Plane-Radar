#include "bmp_writer/bmp_writer.h"

namespace bmp_writer {

namespace {
constexpr size_t kFileHeaderSize = 14;
constexpr size_t kDibHeaderSize = 40;
constexpr size_t kPaletteEntries = 256;

void put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

void put32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}
}  // namespace

size_t rowStride(uint16_t width) { return (static_cast<size_t>(width) + 3) & ~static_cast<size_t>(3); }

size_t totalSize(uint16_t width, uint16_t height) { return kHeaderSize + rowStride(width) * height; }

size_t writeHeader(uint8_t* out, size_t cap, uint16_t width, uint16_t height, bool swapRedBlue) {
  if (cap < kHeaderSize) return 0;
  for (size_t i = 0; i < kHeaderSize; ++i) out[i] = 0;

  const uint32_t image_bytes = static_cast<uint32_t>(rowStride(width) * height);
  out[0] = 'B';
  out[1] = 'M';
  put32(out + 2, static_cast<uint32_t>(kHeaderSize) + image_bytes);
  put32(out + 10, static_cast<uint32_t>(kHeaderSize));

  uint8_t* dib = out + kFileHeaderSize;
  put32(dib + 0, static_cast<uint32_t>(kDibHeaderSize));
  put32(dib + 4, width);
  put32(dib + 8, height);  // positive: rows are stored bottom-up
  put16(dib + 12, 1);      // colour planes
  put16(dib + 14, 8);      // bits per pixel
  put32(dib + 20, image_bytes);
  put32(dib + 32, static_cast<uint32_t>(kPaletteEntries));

  uint8_t* pal = out + kFileHeaderSize + kDibHeaderSize;
  for (unsigned i = 0; i < kPaletteEntries; ++i) {
    const uint8_t low = static_cast<uint8_t>((i & 0x03) * 255 / 3);          // stored blue, 2 bits
    const uint8_t high = static_cast<uint8_t>(((i >> 5) & 0x07) * 255 / 7);  // stored red, 3 bits
    pal[4 * i + 0] = swapRedBlue ? high : low;                               // blue
    pal[4 * i + 1] = static_cast<uint8_t>(((i >> 2) & 0x07) * 255 / 7);      // green, 3 bits
    pal[4 * i + 2] = swapRedBlue ? low : high;                               // red
  }
  return kHeaderSize;
}

uint16_t sourceRow(uint16_t outRow, uint16_t height) { return static_cast<uint16_t>(height - 1 - outRow); }

Refusal checkRequest(bool frameAvailable, bool otaRunning, uint32_t heapFree, uint32_t largestBlock,
                     uint32_t minFree, uint32_t minLargest) {
  if (!frameAvailable) return Refusal::NoFrame;
  if (otaRunning) return Refusal::OtaRunning;
  if (heapFree < minFree || largestBlock < minLargest) return Refusal::LowHeap;
  return Refusal::None;
}

const char* refusalMessage(Refusal r) {
  switch (r) {
    case Refusal::NoFrame: return "no radar frame on screen";
    case Refusal::OtaRunning: return "update in progress";
    case Refusal::LowHeap: return "low memory, try again";
    case Refusal::None: break;
  }
  return nullptr;
}

bool deadlineExpired(uint32_t startMs, uint32_t nowMs, uint32_t limitMs) { return (nowMs - startMs) > limitMs; }

StreamResult streamBytes(StreamSink& sink, const uint8_t* data, size_t len, uint32_t startMs, uint32_t limitMs) {
  // Checked on entry as well, so a caller sending row by row cannot dodge the shared deadline
  // by finishing each row in a single pass.
  if (len > 0 && deadlineExpired(startMs, sink.nowMs(), limitMs)) return StreamResult::Timeout;
  size_t sent = 0;
  while (sent < len) {
    sink.tick();
    const int n = sink.tryWrite(data + sent, len - sent);
    if (n < 0) return StreamResult::Failed;
    sent += static_cast<size_t>(n);
    if (sent < len && deadlineExpired(startMs, sink.nowMs(), limitMs)) return StreamResult::Timeout;
  }
  return StreamResult::Done;
}

StreamResult awaitDrain(StreamSink& sink, uint32_t startMs, uint32_t limitMs) {
  for (;;) {
    sink.tick();
    const int pending = sink.pendingBytes();
    if (pending < 0) return StreamResult::Failed;
    if (pending == 0) return StreamResult::Done;
    if (deadlineExpired(startMs, sink.nowMs(), limitMs)) return StreamResult::Timeout;
  }
}

}  // namespace bmp_writer

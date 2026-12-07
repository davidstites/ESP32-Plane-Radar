#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "bmp_writer/bmp_writer.h"

using namespace bmp_writer;

namespace {
uint32_t u32(const uint8_t* b, size_t o) {
  return b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (static_cast<uint32_t>(b[o + 3]) << 24);
}
uint16_t u16(const uint8_t* b, size_t o) { return static_cast<uint16_t>(b[o] | (b[o + 1] << 8)); }

constexpr uint32_t kMinFree = 40000;
constexpr uint32_t kMinLargest = 50000;
}  // namespace

TEST(BmpHeader, Layout240) {
  uint8_t buf[kHeaderSize];
  ASSERT_EQ(kHeaderSize, writeHeader(buf, sizeof(buf), 240, 240, false));
  EXPECT_EQ('B', buf[0]);
  EXPECT_EQ('M', buf[1]);
  EXPECT_EQ(58678u, u32(buf, 2));
  EXPECT_EQ(1078u, u32(buf, 10));
  EXPECT_EQ(40u, u32(buf, 14));
  EXPECT_EQ(240u, u32(buf, 18));
  EXPECT_EQ(240u, u32(buf, 22));  // positive height = bottom-up rows
  EXPECT_EQ(1u, u16(buf, 26));
  EXPECT_EQ(8u, u16(buf, 28));
  EXPECT_EQ(0u, u32(buf, 30));
  EXPECT_EQ(57600u, u32(buf, 34));
  EXPECT_EQ(256u, u32(buf, 46));
}

TEST(BmpHeader, TooSmallBufferWritesNothing) {
  uint8_t buf[kHeaderSize];
  std::memset(buf, 0xAB, sizeof(buf));
  EXPECT_EQ(0u, writeHeader(buf, kHeaderSize - 1, 240, 240, false));
  EXPECT_EQ(0xAB, buf[0]);
  EXPECT_EQ(0xAB, buf[kHeaderSize - 1]);
}

TEST(BmpPalette, Rgb332Expansion) {
  uint8_t buf[kHeaderSize];
  ASSERT_EQ(kHeaderSize, writeHeader(buf, sizeof(buf), 240, 240, false));
  auto entry = [&](unsigned idx, uint8_t b, uint8_t g, uint8_t r) {
    const uint8_t* p = buf + 54 + 4 * idx;
    EXPECT_EQ(b, p[0]) << "index " << idx;
    EXPECT_EQ(g, p[1]) << "index " << idx;
    EXPECT_EQ(r, p[2]) << "index " << idx;
    EXPECT_EQ(0, p[3]) << "index " << idx;
  };
  entry(0x00, 0x00, 0x00, 0x00);
  entry(0xFF, 0xFF, 0xFF, 0xFF);
  entry(0xE0, 0x00, 0x00, 0xFF);  // pure red
  entry(0x1C, 0x00, 0xFF, 0x00);  // pure green
  entry(0x03, 0xFF, 0x00, 0x00);  // pure blue
}

// A panel that swaps red and blue shows a stored value mirrored, and the image must match the panel.
TEST(BmpPalette, SwappedRedBlueMatchesWhatThePanelShows) {
  uint8_t buf[kHeaderSize];
  ASSERT_EQ(kHeaderSize, writeHeader(buf, sizeof(buf), 240, 240, true));
  auto entry = [&](unsigned idx, uint8_t b, uint8_t g, uint8_t r) {
    const uint8_t* p = buf + 54 + 4 * idx;
    EXPECT_EQ(b, p[0]) << "index " << idx;
    EXPECT_EQ(g, p[1]) << "index " << idx;
    EXPECT_EQ(r, p[2]) << "index " << idx;
    EXPECT_EQ(0, p[3]) << "index " << idx;
  };
  entry(0x03, 0x00, 0x00, 0xFF);  // stored blue (the aircraft) shows red
  entry(0xE0, 0xFF, 0x00, 0x00);  // stored red shows blue
  entry(0x1C, 0x00, 0xFF, 0x00);  // green is unaffected
  entry(0xFF, 0xFF, 0xFF, 0xFF);
}

TEST(BmpSize, PadsRowsToFour) {
  EXPECT_EQ(12u, rowStride(10));
  EXPECT_EQ(240u, rowStride(240));
  EXPECT_EQ(1078u + 24u, totalSize(10, 2));
}

TEST(BmpHeader, PaddedWidthFileAndImageSize) {
  uint8_t buf[kHeaderSize];
  ASSERT_EQ(kHeaderSize, writeHeader(buf, sizeof(buf), 10, 2, false));
  EXPECT_EQ(1078u + 24u, u32(buf, 2));
  EXPECT_EQ(24u, u32(buf, 34));
}

TEST(BmpRows, BottomUp) {
  EXPECT_EQ(239u, sourceRow(0, 240));
  EXPECT_EQ(0u, sourceRow(239, 240));
}

TEST(Guard, EachRefusalAlone) {
  EXPECT_EQ(Refusal::None, checkRequest(true, false, kMinFree, kMinLargest, kMinFree, kMinLargest));
  EXPECT_EQ(Refusal::NoFrame, checkRequest(false, false, 99999, 99999, kMinFree, kMinLargest));
  EXPECT_EQ(Refusal::OtaRunning, checkRequest(true, true, 99999, 99999, kMinFree, kMinLargest));
  EXPECT_EQ(Refusal::LowHeap, checkRequest(true, false, kMinFree - 1, 99999, kMinFree, kMinLargest));
  EXPECT_EQ(Refusal::LowHeap, checkRequest(true, false, 99999, kMinLargest - 1, kMinFree, kMinLargest));
}

TEST(Guard, PrecedenceNoFrameThenOtaThenHeap) {
  EXPECT_EQ(Refusal::NoFrame, checkRequest(false, true, 0, 0, kMinFree, kMinLargest));
  EXPECT_EQ(Refusal::OtaRunning, checkRequest(true, true, 0, 0, kMinFree, kMinLargest));
}

TEST(Guard, Messages) {
  EXPECT_EQ(nullptr, refusalMessage(Refusal::None));
  for (Refusal r : {Refusal::NoFrame, Refusal::OtaRunning, Refusal::LowHeap}) {
    ASSERT_NE(nullptr, refusalMessage(r));
    EXPECT_GT(std::strlen(refusalMessage(r)), 0u);
  }
}

TEST(Deadline, Boundary) {
  EXPECT_FALSE(deadlineExpired(1000, 4000, 3000));
  EXPECT_TRUE(deadlineExpired(1000, 4001, 3000));
}

TEST(Deadline, SurvivesMillisWrap) {
  EXPECT_FALSE(deadlineExpired(0xFFFFFF00u, 0x100u, 1000));
  EXPECT_TRUE(deadlineExpired(0xFFFFFF00u, 0x100u, 100));
}

namespace {
// Scripted sink: each pass takes the next scripted answer (bytes to accept, 0 = not ready,
// negative = error); the clock advances by stepMs per pass.
class FakeSink : public StreamSink {
 public:
  std::vector<int> script;
  size_t pass = 0;
  uint32_t now = 0;
  uint32_t stepMs = 0;
  int ticks = 0;
  size_t written = 0;
  std::vector<int> pending{0};  // unacknowledged bytes per pass; the last answer repeats
  size_t drainPass = 0;
  int pendingBytes() override {
    const int a = drainPass < pending.size() ? pending[drainPass] : pending.back();
    ++drainPass;
    return a;
  }
  int tryWrite(const uint8_t*, size_t n) override {
    const int a = pass < script.size() ? script[pass] : script.back();
    ++pass;
    if (a <= 0) return a;
    const size_t took = static_cast<size_t>(a) < n ? static_cast<size_t>(a) : n;
    written += took;
    return static_cast<int>(took);
  }
  uint32_t nowMs() override { return now += stepMs; }
  void tick() override { ++ticks; }
};
}  // namespace

TEST(Stream, WritesEverythingAcrossPartialWrites) {
  FakeSink s;
  s.script = {100};
  uint8_t data[250] = {};
  EXPECT_EQ(StreamResult::Done, streamBytes(s, data, sizeof(data), 0, 8000));
  EXPECT_EQ(250u, s.written);
  EXPECT_EQ(3, s.ticks);  // 100 + 100 + 50: one tick per pass
}

TEST(Stream, EmptyInputIsDoneWithoutTouchingTheSink) {
  FakeSink s;
  s.script = {-1};
  EXPECT_EQ(StreamResult::Done, streamBytes(s, nullptr, 0, 0, 8000));
  EXPECT_EQ(0u, s.pass);
}

TEST(Stream, ConnectionErrorFailsKeepingWhatWasSent) {
  FakeSink s;
  s.script = {100, -1};
  uint8_t data[250] = {};
  EXPECT_EQ(StreamResult::Failed, streamBytes(s, data, sizeof(data), 0, 8000));
  EXPECT_EQ(100u, s.written);
}

TEST(Stream, SilentPeerTimesOutAndTicksEveryStalledPass) {
  FakeSink s;
  s.script = {0};  // never ready
  s.stepMs = 200;
  uint8_t data[10] = {};
  EXPECT_EQ(StreamResult::Timeout, streamBytes(s, data, sizeof(data), 0, 1000));
  EXPECT_EQ(0u, s.written);
  EXPECT_EQ(static_cast<int>(s.pass), s.ticks);  // the watchdog is fed on stalled passes too
  EXPECT_LE(s.pass, 6u);                          // gave up right after the limit (1000 ms / 200 ms)
}

TEST(Stream, TricklingPeerStillHitsTheDeadline) {
  FakeSink s;
  s.script = {1};  // one byte per pass, forever
  s.stepMs = 100;
  uint8_t data[1000] = {};
  EXPECT_EQ(StreamResult::Timeout, streamBytes(s, data, sizeof(data), 0, 500));
  EXPECT_LT(s.written, 1000u);
}

TEST(Stream, DeadlineIsMeasuredFromStartAcrossMillisWrap) {
  FakeSink s;
  s.script = {0};
  s.now = 0xFFFFFF00u;
  s.stepMs = 200;
  uint8_t data[10] = {};
  EXPECT_EQ(StreamResult::Timeout, streamBytes(s, data, sizeof(data), 0xFFFFFF00u, 1000));
}

TEST(Stream, ExpiredDeadlineAtEntryTimesOutWithoutWriting) {
  FakeSink s;
  s.script = {10};
  s.now = 9000;  // already past the limit when the call starts
  uint8_t data[10] = {};
  EXPECT_EQ(StreamResult::Timeout, streamBytes(s, data, sizeof(data), 0, 8000));
  EXPECT_EQ(0u, s.written);
}

TEST(Stream, RowByRowCallsCannotBypassTheDeadline) {
  // Each call finishes in one pass, but the shared start time still bounds the whole transfer.
  FakeSink s;
  s.script = {10};
  s.stepMs = 100;
  uint8_t row[10] = {};
  int done_calls = 0;
  StreamResult last = StreamResult::Done;
  for (int i = 0; i < 100 && last == StreamResult::Done; ++i) {
    last = streamBytes(s, row, sizeof(row), 0, 500);
    if (last == StreamResult::Done) ++done_calls;
  }
  EXPECT_EQ(StreamResult::Timeout, last);
  EXPECT_LT(done_calls, 100);
}

TEST(Drain, AlreadyAcknowledgedIsDone) {
  FakeSink s;
  EXPECT_EQ(StreamResult::Done, awaitDrain(s, 0, 8000));
}

TEST(Drain, WaitsForTheLastAcknowledgement) {
  FakeSink s;
  s.pending = {500, 100, 0};
  EXPECT_EQ(StreamResult::Done, awaitDrain(s, 0, 8000));
  EXPECT_EQ(3, s.ticks);  // one tick per pass, so the watchdog is fed while waiting
}

TEST(Drain, NeverAcknowledgedTimesOut) {
  FakeSink s;
  s.pending = {500};
  s.stepMs = 200;
  EXPECT_EQ(StreamResult::Timeout, awaitDrain(s, 0, 1000));
  EXPECT_GT(s.now, 1000u);
  EXPECT_LE(s.drainPass, 6u);
}

TEST(Drain, ConnectionGoneFails) {
  FakeSink s;
  s.pending = {500, -1};
  EXPECT_EQ(StreamResult::Failed, awaitDrain(s, 0, 8000));
}

TEST(Drain, AcknowledgedAtTheDeadlineIsDone) {
  FakeSink s;
  s.now = 9000;  // the send used the whole budget, but nothing is left unacknowledged
  EXPECT_EQ(StreamResult::Done, awaitDrain(s, 0, 8000));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

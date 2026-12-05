#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "info_page/info_page.h"

using info_page::formatInfoSections;
using info_page::Info;

namespace {

Info knownInfo() {
  Info i{};
  i.build = 8;
  i.slot = "app1";
  i.resetReason = "power_on";
  i.uptimeSec = 3 * 3600 + 7 * 60 + 9;
  i.heapFree = 50000;
  i.heapLowest = 30000;
  i.connected = true;
  i.ssid = "Home";
  i.rssi = -61;
  i.ip = "192.168.4.74";
  i.gateway = "192.168.4.1";
  i.subnet = "255.255.255.0";
  i.dns = "192.168.4.1";
  i.hostname = "plane-radar";
  i.mac = "AA:BB:CC:00:11:22";
  i.bssid = "DD:EE:FF:33:44:55";
  i.apActive = false;
  return i;
}

constexpr char kFirmware[] =
    "<h3>Firmware</h3><hr><dl><dt>Build</dt><dd>8</dd><dt>Slot</dt><dd>app1</dd>"
    "<dt>Last reset</dt><dd>power_on</dd><dt>Uptime</dt><dd>3h 07m 09s</dd>"
    "<dt>Free heap</dt><dd>50000 B</dd><dt>Lowest free heap</dt><dd>30000 B</dd></dl>";
constexpr char kWifi[] =
    "<h3>WiFi</h3><hr><dl><dt>Connected</dt><dd>yes</dd><dt>Network</dt><dd>Home</dd>"
    "<dt>Signal</dt><dd>-61 dBm</dd><dt>IP address</dt><dd>192.168.4.74</dd>"
    "<dt>Gateway</dt><dd>192.168.4.1</dd><dt>Subnet mask</dt><dd>255.255.255.0</dd>"
    "<dt>DNS</dt><dd>192.168.4.1</dd><dt>Hostname</dt><dd>plane-radar</dd>"
    "<dt>MAC address</dt><dd>AA:BB:CC:00:11:22</dd>"
    "<dt>Access point BSSID</dt><dd>DD:EE:FF:33:44:55</dd></dl>";

std::string render(const Info& i) {
  char buf[2048];
  const size_t n = formatInfoSections(i, buf, sizeof(buf));
  EXPECT_EQ(n, strlen(buf));
  return std::string(buf, n);
}

bool has(const std::string& haystack, const char* needle) {
  return haystack.find(needle) != std::string::npos;
}

}  // namespace

TEST(InfoSections, BuildNumberLeadsThePage) {
  EXPECT_EQ(render(knownInfo()), std::string(kFirmware) + kWifi);
}

TEST(InfoSections, SetupAccessPointShownOnlyWhenActive) {
  Info i = knownInfo();
  i.apActive = true;
  i.apIp = "192.168.4.1";
  i.apMac = "AA:BB:CC:00:11:23";
  i.apHostname = "PlaneRadar-Setup";
  EXPECT_EQ(render(i), std::string(kFirmware) + kWifi +
                           "<h3>Setup access point</h3><hr><dl>"
                           "<dt>IP address</dt><dd>192.168.4.1</dd>"
                           "<dt>MAC address</dt><dd>AA:BB:CC:00:11:23</dd>"
                           "<dt>Hostname</dt><dd>PlaneRadar-Setup</dd></dl>");
}

TEST(InfoSections, DisconnectedAndNullStringsRenderUnknown) {
  Info i{};
  const std::string html = render(i);
  EXPECT_TRUE(has(html, "<dt>Connected</dt><dd>no</dd>"));
  EXPECT_TRUE(has(html, "<dt>Slot</dt><dd>unknown</dd>"));
  EXPECT_TRUE(has(html, "<dt>Network</dt><dd>unknown</dd>"));
  EXPECT_TRUE(has(html, "<dt>Build</dt><dd>0</dd>"));
}

TEST(InfoSections, EscapesTheNetworkName) {
  Info i = knownInfo();
  i.ssid = "<b>\"A&B\"</b>'s";
  EXPECT_TRUE(has(render(i), "<dd>&lt;b&gt;&quot;A&amp;B&quot;&lt;/b&gt;&#39;s</dd>"));
}

TEST(InfoSections, LargeBuildAndUptime) {
  Info i = knownInfo();
  i.build = 4294967295u;
  i.uptimeSec = 100 * 3600;
  const std::string html = render(i);
  EXPECT_TRUE(has(html, "<dd>4294967295</dd>"));
  EXPECT_TRUE(has(html, "<dd>100h 00m 00s</dd>"));
}

TEST(InfoSections, ExactFitSucceedsAndOneLessFails) {
  const Info i = knownInfo();
  char big[2048];
  const size_t need = formatInfoSections(i, big, sizeof(big));
  ASSERT_GT(need, 0u);

  char exact[2048];
  EXPECT_EQ(formatInfoSections(i, exact, need + 1), need);
  EXPECT_STREQ(exact, big);
}

TEST(InfoSections, EveryTruncationPointFailsCleanly) {
  Info i = knownInfo();
  i.apActive = true;
  char big[2048];
  const size_t need = formatInfoSections(i, big, sizeof(big));
  ASSERT_GT(need, 0u);
  for (size_t cap = 1; cap <= need; ++cap) {
    char small[2048];
    memset(small, 'x', sizeof(small));
    EXPECT_EQ(formatInfoSections(i, small, cap), 0u) << "cap " << cap;
    EXPECT_STREQ(small, "") << "cap " << cap;
  }
}

TEST(InfoSections, ZeroCapacityTouchesNothing) {
  char c = 'x';
  EXPECT_EQ(formatInfoSections(knownInfo(), &c, 0), 0u);
  EXPECT_EQ(c, 'x');
}

TEST(InfoSections, LongNetworkNameFailsInsteadOfOverflowing) {
  Info i = knownInfo();
  const std::string ssid(40, '&');  // escapes to 200 bytes
  i.ssid = ssid.c_str();
  char buf[512];
  EXPECT_EQ(formatInfoSections(i, buf, sizeof(buf)), 0u);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

#include "info_page/info_page.h"

#include <cstdio>
#include <cstring>

namespace info_page {

namespace {

/** Appends to a fixed buffer; once anything does not fit, every later append is a no-op. */
class Writer {
 public:
  Writer(char* out, size_t cap) : out_(out), cap_(cap), ok_(cap > 0) {
    if (ok_) {
      out_[0] = '\0';
    }
  }

  void raw(const char* s) {
    const size_t n = strlen(s);
    if (len_ + n >= cap_) {
      ok_ = false;
    }
    if (!ok_) {
      return;
    }
    memcpy(out_ + len_, s, n + 1);
    len_ += n;
  }

  void escaped(const char* s) {
    for (; *s != '\0' && ok_; ++s) {
      switch (*s) {
        case '&': raw("&amp;"); break;
        case '<': raw("&lt;"); break;
        case '>': raw("&gt;"); break;
        case '"': raw("&quot;"); break;
        case '\'': raw("&#39;"); break;
        default: {
          const char one[2] = {*s, '\0'};
          raw(one);
        }
      }
    }
  }

  void row(const char* label, const char* value) {
    raw("<dt>");
    raw(label);
    raw("</dt><dd>");
    escaped(value != nullptr ? value : "unknown");
    raw("</dd>");
  }

  void rowf(const char* label, const char* fmt, unsigned long value) {
    char buf[32];
    snprintf(buf, sizeof(buf), fmt, value);
    row(label, buf);
  }

  size_t finish() {
    if (!ok_ && cap_ > 0) {
      out_[0] = '\0';
    }
    return ok_ ? len_ : 0;
  }

 private:
  char* out_;
  size_t cap_;
  bool ok_;
  size_t len_ = 0;
};

}  // namespace

size_t formatInfoSections(const Info& info, char* out, size_t cap) {
  Writer w(out, cap);

  w.raw("<h3>Firmware</h3><hr><dl>");
  w.rowf("Build", "%lu", info.build);
  w.row("Slot", info.slot);
  w.row("Last reset", info.resetReason);
  char uptime[32];
  snprintf(uptime, sizeof(uptime), "%luh %02lum %02lus",
           static_cast<unsigned long>(info.uptimeSec / 3600),
           static_cast<unsigned long>(info.uptimeSec / 60 % 60),
           static_cast<unsigned long>(info.uptimeSec % 60));
  w.row("Uptime", uptime);
  w.rowf("Free heap", "%lu B", info.heapFree);
  w.rowf("Lowest free heap", "%lu B", info.heapLowest);
  w.raw("</dl>");

  w.raw("<h3>WiFi</h3><hr><dl>");
  w.row("Connected", info.connected ? "yes" : "no");
  w.row("Network", info.ssid);
  char rssi[16];
  snprintf(rssi, sizeof(rssi), "%d dBm", info.rssi);
  w.row("Signal", rssi);
  w.row("IP address", info.ip);
  w.row("Gateway", info.gateway);
  w.row("Subnet mask", info.subnet);
  w.row("DNS", info.dns);
  w.row("Hostname", info.hostname);
  w.row("MAC address", info.mac);
  w.row("Access point BSSID", info.bssid);
  w.raw("</dl>");

  if (info.apActive) {
    w.raw("<h3>Setup access point</h3><hr><dl>");
    w.row("IP address", info.apIp);
    w.row("MAC address", info.apMac);
    w.row("Hostname", info.apHostname);
    w.raw("</dl>");
  }
  return w.finish();
}

}  // namespace info_page

#pragma once

#include <cstddef>
#include <cstdint>

namespace info_page {

/** Everything the /info page shows. Null strings render as "unknown". */
struct Info {
  uint32_t build;
  const char* slot;
  const char* resetReason;
  uint32_t uptimeSec;
  uint32_t heapFree;
  uint32_t heapLowest;

  bool connected;
  const char* ssid;  // HTML-escaped on output; the network owner chooses it
  int rssi;
  const char* ip;
  const char* gateway;
  const char* subnet;
  const char* dns;
  const char* hostname;
  const char* mac;
  const char* bssid;

  bool apActive;  // the setup access point is up; its section is shown only then
  const char* apIp;
  const char* apMac;
  const char* apHostname;
};

/**
 * The /info sections as an HTML fragment (headings and definition lists, no <html>/<body>).
 * Returns its length, or 0 when `cap` is too small; `out` is then empty.
 */
size_t formatInfoSections(const Info& info, char* out, size_t cap);

}  // namespace info_page

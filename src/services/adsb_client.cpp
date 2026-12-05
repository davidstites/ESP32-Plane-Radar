#include "services/adsb_client.h"

#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <lwip/sockets.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cerrno>

#include <radar_geo/radar_geo.h>

#include "adsb_parse/body_reader.h"
#include "adsb_parse/connection_policy.h"
#include "adsb_parse/retry_policy.h"
#include "config.h"

extern const uint8_t _binary_data_x509_crt_bundle_bin_start[] asm(
    "_binary_data_x509_crt_bundle_bin_start");

namespace services::adsb {

namespace {

constexpr char kApiBase[] = "https://opendata.adsb.fi/api/v3/lat/";
constexpr int kConnectAttemptMs = 200;
using adsb_parse::kRequestTimeoutMs;

// Written by the fetch task, read by the render loop; s_mutex guards all three.
Aircraft s_aircraft[kMaxAircraft];
size_t s_aircraft_count = 0;
unsigned long s_last_update_ms = 0;
SemaphoreHandle_t s_mutex = nullptr;

void lock() {
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
}

void unlock() {
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
}

/** Replace the shared list in one step so a reader never sees a half-updated one. */
void publish(const Aircraft* src, size_t count) {
  lock();
  for (size_t i = 0; i < count; ++i) {
    s_aircraft[i] = src[i];
  }
  s_aircraft_count = count;
  s_last_update_ms = millis();
  unlock();
}

// One TLS client and HTTP client for the life of the program: with keep-alive the
// TLS session (and its ~40 KB of mbedTLS buffers) survives between fetches.
WiFiClientSecure s_client;
HTTPClient s_http;
bool s_http_configured = false;

void configureHttpOnce() {
  if (s_http_configured) {
    return;
  }
  static const char* kCollectedHeaders[] = {"Transfer-Encoding"};
  s_client.setCACertBundle(_binary_data_x509_crt_bundle_bin_start);
  s_http.setReuse(true);
  s_http.collectHeaders(kCollectedHeaders, 1);
  s_http_configured = true;
}

static_assert(adsb_parse::kHttpErrorConnectionRefused == HTTPC_ERROR_CONNECTION_REFUSED &&
                  adsb_parse::kHttpErrorNotConnected == HTTPC_ERROR_NOT_CONNECTED,
              "retry_policy.h HTTPClient codes out of date");

int performGet(HTTPClient& http) {
  http.setConnectTimeout(kConnectAttemptMs);
  const unsigned long deadline = millis() + kRequestTimeoutMs;
  while (millis() < deadline) {
    const int code = http.GET();
    if (code > 0) {
      return code;
    }
    if (!adsb_parse::shouldKeepTryingToConnect(code, s_client.lastError(nullptr, 0))) {
      return code;
    }
    delay(5);
  }
  return HTTPC_ERROR_READ_TIMEOUT;
}

adsb_parse::BodyFraming responseFraming(HTTPClient& http) {
  if (http.header("Transfer-Encoding").equalsIgnoreCase("chunked")) {
    return adsb_parse::BodyFraming::kChunked;
  }
  if (http.getSize() >= 0) {
    return adsb_parse::BodyFraming::kContentLength;
  }
  return adsb_parse::BodyFraming::kUntilClose;
}

/** True when the server has closed s_client (FIN or error); assumes no decrypted bytes wait. */
bool peerHungUp() {
  uint8_t probe = 0;
  const int n = recv(s_client.fd(), &probe, 1, MSG_PEEK | MSG_DONTWAIT);
  const bool would_block = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
  return adsb_parse::socketClosed(s_client.connected(), n, would_block);
}

/** Reads what the socket already has; never blocks (BodyReader idles between calls). */
int readAvailable(uint8_t* buf, size_t len) {
  const int available = s_client.available();
  if (available > 0) {
    const size_t want = static_cast<size_t>(available) < len ? available : len;
    const int n = s_client.read(buf, want);
    return n < 0 ? -1 : n;
  }
  if (available < 0) {
    return -1;
  }
  return peerHungUp() ? -1 : 0;
}

/** Body reader for the current response, polling the network while it waits. */
adsb_parse::BodyReader makeBodyReader() {
  return adsb_parse::BodyReader(
      [](uint8_t* buf, size_t len) { return readAvailable(buf, len); },
      responseFraming(s_http), s_http.getSize(),
      [] { return static_cast<uint32_t>(millis()); },
      [] { delay(1); },
      kRequestTimeoutMs);
}

/** After a non-200 result: keep the connection when its response ends cleanly. */
void finishFailedResponse(int code) {
  switch (adsb_parse::errorBodyAction(code, responseFraming(s_http))) {
    case adsb_parse::ErrorBodyAction::kKeep:
      break;
    case adsb_parse::ErrorBodyAction::kDrain: {
      adsb_parse::BodyReader body = makeBodyReader();
      if (!body.drain()) {
        s_client.stop();
      }
      break;
    }
    case adsb_parse::ErrorBodyAction::kClose:
      s_client.stop();
      break;
  }
  s_http.end();
}

float kmToNauticalMiles(float km) { return km / radar_geo::kKmPerNm; }

}  // namespace

void closeConnection() {
  s_http.end();
  s_client.stop();
}

void init() {
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
}

size_t snapshotAircraft(Aircraft* out, size_t max_out, unsigned long* out_last_update_ms) {
  lock();
  const size_t count = s_aircraft_count < max_out ? s_aircraft_count : max_out;
  for (size_t i = 0; i < count; ++i) {
    out[i] = s_aircraft[i];
  }
  if (out_last_update_ms != nullptr) {
    *out_last_update_ms = s_last_update_ms;
  }
  unlock();
  return count;
}

bool fetchUpdate(double center_lat, double center_lon, float fetch_radius_km) {
  const float dist_nm = kmToNauticalMiles(fetch_radius_km);

  String url = kApiBase;
  url += String(center_lat, 6);
  url += "/lon/";
  url += String(center_lon, 6);
  url += "/dist/";
  url += String(dist_nm, 1);

  configureHttpOnce();
  bool reused = s_client.connected();
  if (reused && s_client.available() == 0 && peerHungUp()) {
    Serial.println("adsb: server closed the kept-alive connection, reconnecting");
    s_client.stop();
    reused = false;
  }
  if (!s_http.begin(s_client, url)) {
    Serial.println("adsb: http.begin failed");
    return false;
  }

  s_http.setTimeout(static_cast<uint16_t>(adsb_parse::headerTimeoutMs(reused)));
  int code = performGet(s_http);
  if (adsb_parse::shouldRetryOnFreshConnection(code, reused)) {
    Serial.printf("adsb: kept-alive connection failed (%d), reconnecting\n", code);
    s_client.stop();
    s_http.setTimeout(static_cast<uint16_t>(kRequestTimeoutMs));
    code = performGet(s_http);
  }
  if (code != HTTP_CODE_OK) {
    Serial.printf("adsb: HTTP %d\n", code);
    finishFailedResponse(code);
    return false;
  }

  adsb_parse::BodyReader body = makeBodyReader();

  // Parse off to the side (only the fetch task runs this), then publish atomically.
  static Aircraft parsed[kMaxAircraft];
  const adsb_parse::ParseResult result = adsb_parse::parseAircraft(
      body, config::kAdsbShowGroundAircraft, parsed, kMaxAircraft);
  if (!body.reusable()) {
    s_client.stop();
  }
  s_http.end();

  if (!result.ok) {
    Serial.printf("adsb: parse error: %s (body status %d)\n", result.error,
                  static_cast<int>(body.status()));
    return false;
  }

  publish(parsed, result.count);
  Serial.printf("adsb: %u aircraft\n", static_cast<unsigned>(result.count));
  return true;
}

}  // namespace services::adsb

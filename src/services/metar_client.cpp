#include "services/metar_client.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cstring>

#include "services/http_body.h"

extern const uint8_t _binary_data_x509_crt_bundle_bin_start[] asm(
    "_binary_data_x509_crt_bundle_bin_start");

namespace services::metar {

namespace {

using metar_parse::Category;
using metar_parse::kMaxStations;
using metar_parse::Station;

constexpr char kHost[] = "https://aviationweather.gov";
constexpr uint32_t kRequestTimeoutMs = 10000;
/** Reports are at most hours old by design; if refreshes keep failing, stop showing them. */
constexpr unsigned long kMaxDataAgeMs = 3UL * 60UL * 60UL * 1000UL;
constexpr int kHttpNoContent = 204;

// Written by the network task, read by the render loop; s_mutex guards all three.
Station s_stations[kMaxStations];
size_t s_count = 0;
unsigned long s_published_ms = 0;
bool s_has_data = false;
SemaphoreHandle_t s_mutex = nullptr;
metar_parse::SiteCache s_sites;  // guarded by s_mutex

void publish(const Station* stations, size_t count) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  for (size_t i = 0; i < count; ++i) {
    s_stations[i] = stations[i];
  }
  s_count = count;
  s_published_ms = millis();
  s_has_data = true;
  xSemaphoreGive(s_mutex);
}

/** The station's report if one was published recently enough to trust. s_mutex held. */
const Station* freshStation(const char* icao) {
  if (!s_has_data || millis() - s_published_ms >= kMaxDataAgeMs) {
    return nullptr;
  }
  for (size_t i = 0; i < s_count; ++i) {
    if (strcmp(s_stations[i].icao, icao) == 0) {
      return &s_stations[i];
    }
  }
  return nullptr;
}

void recordSites(const char* const* requested, size_t requested_count,
                 const metar_parse::SiteId* sites, size_t site_count) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_sites.recordLookup(requested, requested_count, sites, site_count);
  xSemaphoreGive(s_mutex);
}

/**
 * One HTTPS GET of path on the weather host, in its own TLS session. A 204 runs on_empty;
 * a 200 runs on_body with the body reader. Returns false on any failure.
 */
template <typename OnEmpty, typename OnBody>
bool get(const char* tag, const char* path, OnEmpty on_empty, OnBody on_body) {
  String url = kHost;
  url += path;

  WiFiClientSecure client;
  client.setCACertBundle(_binary_data_x509_crt_bundle_bin_start);
  HTTPClient http;
  http.setReuse(false);
  http.setTimeout(kRequestTimeoutMs);
  services::http::collectBodyHeaders(http);
  if (!http.begin(client, url)) {
    Serial.printf("%s: http.begin failed\n", tag);
    return false;
  }

  const int code = http.GET();
  if (code == kHttpNoContent) {
    on_empty();
    http.end();
    return true;
  }
  if (code != HTTP_CODE_OK) {
    char tls_error[80] = "";
    client.lastError(tls_error, sizeof(tls_error));
    Serial.printf("%s: HTTP %d (%s)\n", tag, code, tls_error);
    http.end();
    return false;
  }

  adsb_parse::BodyReader body = services::http::bodyReader(http, client, kRequestTimeoutMs);
  const bool ok = on_body(body);
  http.end();
  return ok;
}

}  // namespace

void init() {
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
}

bool fetch(const char* const* icaos, size_t count) {
  char path[256];
  if (!metar_parse::buildRequestPath(path, sizeof(path), icaos, count)) {
    Serial.println("metar: could not build request");
    return false;
  }
  return get(
      "metar", path, [] { publish(nullptr, 0); },  // no airport in the request has a recent report
      [count](adsb_parse::BodyReader& body) {
        Station parsed[kMaxStations];
        const metar_parse::ParseResult result =
            metar_parse::parseStations(body, parsed, kMaxStations);
        if (!result.ok) {
          Serial.printf("metar: %s\n", result.error);
          return false;
        }
        publish(parsed, result.count);
        Serial.printf("metar: %u of %u airports have a report\n",
                      static_cast<unsigned>(result.count), static_cast<unsigned>(count));
        return true;
      });
}

bool fetchSites(const char* const* icaos, size_t count) {
  // Copied out: the caller's ids are the label cache's, which can be rebuilt mid-request.
  char wanted[kMaxStations][5];
  const char* wanted_ptrs[kMaxStations];
  size_t wanted_count = 0;
  {
    const char* unchecked[kMaxStations];
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    wanted_count = s_sites.unchecked(icaos, count, unchecked, kMaxStations);
    for (size_t i = 0; i < wanted_count; ++i) {
      snprintf(wanted[i], sizeof(wanted[i]), "%s", unchecked[i]);
      wanted_ptrs[i] = wanted[i];
    }
    xSemaphoreGive(s_mutex);
  }
  if (wanted_count == 0) {
    return true;  // every airport in view was looked up already
  }

  char path[256];
  if (!metar_parse::buildStationInfoPath(path, sizeof(path), wanted_ptrs, wanted_count)) {
    Serial.println("metar: could not build station request");
    return false;
  }
  return get(
      "metar sites", path, [&] { recordSites(wanted_ptrs, wanted_count, nullptr, 0); },
      [&](adsb_parse::BodyReader& body) {
        metar_parse::SiteId sites[kMaxStations];
        const metar_parse::ParseResult result =
            metar_parse::parseMetarSites(body, sites, kMaxStations);
        if (!result.ok) {
          Serial.printf("metar sites: %s\n", result.error);
          return false;
        }
        recordSites(wanted_ptrs, wanted_count, sites, result.count);
        Serial.printf("metar sites: %u of %u new airports have a weather station\n",
                      static_cast<unsigned>(result.count), static_cast<unsigned>(wanted_count));
        return true;
      });
}

void resetSites() {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_sites.clear();
  xSemaphoreGive(s_mutex);
}

Category category(const char* icao) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const Station* station = freshStation(icao);
  const Category found = station != nullptr ? station->category : Category::kUnknown;
  xSemaphoreGive(s_mutex);
  return found;
}

bool noRecentReport(const char* icao) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  // s_has_data: before the first METAR refresh lands, every airport would look silent.
  const bool silent = s_has_data && s_sites.hasMetarStation(icao) && freshStation(icao) == nullptr;
  xSemaphoreGive(s_mutex);
  return silent;
}

}  // namespace services::metar

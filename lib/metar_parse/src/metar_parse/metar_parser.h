#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>

namespace metar_parse {

/** NOAA flight category, as aviationweather.gov reports it in "fltCat". */
enum class Category : uint8_t { kUnknown, kVfr, kMvfr, kIfr, kLifr };

struct Station {
  char icao[5];
  Category category;
};

/** Most airports one request covers: the on-screen label cap. */
constexpr size_t kMaxStations = 32;

/** Outcome of a parse. error is nullptr on success, else a static string. */
struct ParseResult {
  bool ok;
  size_t count;
  const char* error;
};

/** "VFR", "MVFR", "IFR" or "LIFR"; anything else, including nullptr, is kUnknown. */
Category categoryFromText(const char* text);

/** Fill filter with the only two keys the firmware reads from each report. */
void buildMetarFilter(JsonDocument& filter);

/**
 * Fill out (up to capacity) from a parsed, filtered response. The feed lists a station's
 * newest report first, so the first entry per station wins and later ones are skipped.
 * Fails unless doc is a JSON array. Entries without a usable 4-character id are skipped.
 */
ParseResult extractStations(const JsonDocument& doc, Station* out, size_t capacity);

/**
 * Parse a response body (anything ArduinoJson can read: a string, or a stream such as the
 * HTTP body reader) into out. out is only written on success.
 */
template <typename Input>
ParseResult parseStations(Input&& input, Station* out, size_t capacity) {
  JsonDocument filter;
  buildMetarFilter(filter);
  JsonDocument doc;
  const DeserializationError err =
      deserializeJson(doc, input, DeserializationOption::Filter(filter));
  if (err) {
    return {false, 0, "METAR JSON did not parse"};
  }
  return extractStations(doc, out, capacity);
}

/** An airport id the station lookup returned. */
struct SiteId {
  char icao[5];
};

/**
 * Airports a location's labels have asked about. 4 times the on-screen label cap: enough
 * for every range preset's labels without growing without bound.
 */
constexpr size_t kMaxSiteCache = 128;

/**
 * Write "/api/data/metar?ids=A,B,...&format=json&hours=2" into out. Returns false, leaving
 * out empty, when there are no ids or the path does not fit.
 */
bool buildRequestPath(char* out, size_t out_size, const char* const* icaos, size_t count);

/** Fill filter with the two keys the firmware reads from each station-info entry. */
void buildStationInfoFilter(JsonDocument& filter);

/**
 * Fill out (up to capacity) with the stations that list a "METAR" site type. Fails unless
 * doc is a JSON array. Entries without a usable 4-character id are skipped.
 */
ParseResult extractMetarSites(const JsonDocument& doc, SiteId* out, size_t capacity);

/** Parse a station-info response body (string or stream) into out; see extractMetarSites. */
template <typename Input>
ParseResult parseMetarSites(Input&& input, SiteId* out, size_t capacity) {
  JsonDocument filter;
  buildStationInfoFilter(filter);
  JsonDocument doc;
  const DeserializationError err =
      deserializeJson(doc, input, DeserializationOption::Filter(filter));
  if (err) {
    return {false, 0, "station info JSON did not parse"};
  }
  return extractMetarSites(doc, out, capacity);
}

/**
 * Write "/api/data/stationinfo?ids=A,B,...&format=json" into out. Returns false, leaving
 * out empty, when there are no ids or the path does not fit.
 */
bool buildStationInfoPath(char* out, size_t out_size, const char* const* icaos, size_t count);

/**
 * Which airports have a METAR weather station. Airports do not move, so each is looked up
 * once and the answer kept; clear() when the location changes.
 */
class SiteCache {
 public:
  void clear();

  /**
   * Copy into out (up to cap) the ids in icaos this cache has not looked up. Returns 0 once
   * the cache is full: ids that cannot be recorded are not worth asking about again.
   */
  size_t unchecked(const char* const* icaos, size_t count, const char** out, size_t cap) const;

  /**
   * Record that every id in requested was looked up; those also in sites have a METAR
   * station. Ids that do not fit are dropped.
   */
  void recordLookup(const char* const* requested, size_t requested_count, const SiteId* sites,
                    size_t site_count);

  /** True when icao was looked up and has a METAR station. */
  bool hasMetarStation(const char* icao) const;

 private:
  struct Entry {
    char icao[5];
    bool has_metar;
  };
  const Entry* find(const char* icao) const;

  Entry entries_[kMaxSiteCache];
  size_t count_ = 0;
};

}  // namespace metar_parse

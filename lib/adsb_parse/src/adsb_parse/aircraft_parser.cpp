#include "adsb_parse/aircraft_parser.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "adsb_parse/body_reader.h"

namespace adsb_parse {

namespace {

/** US transition altitude: at or above this, altitude is shown as a flight level. */
constexpr float kFlightLevelMinFt = 18000.0f;

constexpr const char* kFilterKeys[] = {
    "lat", "lon", "true_heading", "mag_heading", "track", "dir", "gs",
    "tas", "ias", "flight",       "r",           "hex",   "t",        "alt_baro", "alt_geom",
    "seen_pos",
};

bool readJsonFloat(const JsonObject& obj, const char* key, float* out) {
  if (obj[key].is<float>() || obj[key].is<double>() || obj[key].is<int>()) {
    *out = obj[key].as<float>();
    return true;
  }
  return false;
}

float pickNoseHeading(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "true_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "mag_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "track", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "dir", &v)) {
    return v;
  }
  return 0.0f;
}

float pickTrackHeading(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "track", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "true_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "mag_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "dir", &v)) {
    return v;
  }
  return 0.0f;
}

float pickGroundSpeed(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "gs", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "tas", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "ias", &v)) {
    return v;
  }
  return 0.0f;
}

uint16_t roundKnots(float knots) {
  if (knots <= 0.0f) {
    return 0;
  }
  const long rounded = std::lround(knots);
  return rounded > UINT16_MAX ? UINT16_MAX : static_cast<uint16_t>(rounded);
}

uint16_t pickPosAgeMs(const JsonObject& plane) {
  float seconds = 0.0f;
  if (!readJsonFloat(plane, "seen_pos", &seconds) || seconds <= 0.0f) {
    return 0;
  }
  const float ms = seconds * 1000.0f;
  return ms >= static_cast<float>(kMaxPosAgeMs) ? kMaxPosAgeMs : static_cast<uint16_t>(ms);
}

bool isOnGround(const JsonObject& plane) {
  if (!plane["alt_baro"].is<const char*>()) {
    return false;
  }
  return strcmp(plane["alt_baro"].as<const char*>(), "ground") == 0;
}

void copyJsonStringTrimmed(const JsonObject& obj, const char* key, char* out,
                           size_t out_len) {
  out[0] = '\0';
  if (!obj[key].is<const char*>()) {
    return;
  }
  const char* s = obj[key].as<const char*>();
  size_t n = strnlen(s, out_len - 1);
  while (n > 0 && s[n - 1] == ' ') {
    --n;
  }
  memcpy(out, s, n);
  out[n] = '\0';
}

/**
 * Feet below the US transition altitude, flight level at or above it. Only alt_baro is
 * pressure altitude, so an alt_geom fallback is rounded to an even flight level (200 ft).
 */
void formatAltitudeValue(float alt_ft, bool pressure_alt, char* out, size_t out_len) {
  if (alt_ft < kFlightLevelMinFt) {
    snprintf(out, out_len, "%ld ft", std::lround(alt_ft));
    return;
  }
  const long level = pressure_alt ? std::lround(alt_ft / 100.0f)
                                  : 2 * std::lround(alt_ft / 200.0f);
  snprintf(out, out_len, "FL%ld", level);
}

void formatAltitudeTag(const JsonObject& plane, char* out, size_t out_len) {
  out[0] = '\0';
  if (isOnGround(plane)) {
    snprintf(out, out_len, "GND");
    return;
  }

  float alt = 0.0f;
  if (readJsonFloat(plane, "alt_baro", &alt)) {
    formatAltitudeValue(alt, true, out, out_len);
  } else if (readJsonFloat(plane, "alt_geom", &alt)) {
    formatAltitudeValue(alt, false, out, out_len);
  }
}

uint16_t pickSpeedTagKnots(const JsonObject& plane) {
  float gs = 0.0f;
  if (isOnGround(plane) || !readJsonFloat(plane, "gs", &gs)) {
    return 0;
  }
  return roundKnots(gs);
}

void fillTagFields(Aircraft* ac, const JsonObject& plane) {
  copyJsonStringTrimmed(plane, "flight", ac->callsign, sizeof(ac->callsign));
  if (ac->callsign[0] == '\0') {
    copyJsonStringTrimmed(plane, "r", ac->callsign, sizeof(ac->callsign));
  }
  if (ac->callsign[0] == '\0') {
    copyJsonStringTrimmed(plane, "hex", ac->callsign, sizeof(ac->callsign));
  }

  copyJsonStringTrimmed(plane, "t", ac->type, sizeof(ac->type));
  formatAltitudeTag(plane, ac->alt, sizeof(ac->alt));
}

size_t extractAircraft(JsonDocument& doc, bool include_ground, Aircraft* out,
                       size_t capacity) {
  size_t n = 0;
  for (JsonObject plane : doc["ac"].as<JsonArray>()) {
    if (n >= capacity) {
      break;
    }
    if (!plane["lat"].is<float>() || !plane["lon"].is<float>()) {
      continue;
    }
    if (isOnGround(plane) && !include_ground) {
      continue;
    }

    out[n].lat = plane["lat"].as<float>();
    out[n].lon = plane["lon"].as<float>();
    out[n].nose_deg = pickNoseHeading(plane);
    out[n].track_deg = pickTrackHeading(plane);
    out[n].gs_knots = roundKnots(pickGroundSpeed(plane));
    out[n].speed_kts = pickSpeedTagKnots(plane);
    out[n].pos_age_ms = pickPosAgeMs(plane);
    fillTagFields(&out[n], plane);
    // A label that is still a "~" address means a TIS-B/radar track with no identity,
    // often a lagging copy of a plane already listed. Not counted, so the slot is reused.
    if (out[n].callsign[0] == '~') {
      continue;
    }
    ++n;
  }
  return n;
}

/** Filtered deserialize of input (ArduinoJson input args), then extract into out. */
template <typename... TInput>
ParseResult parseFiltered(bool include_ground, Aircraft* out, size_t capacity,
                          TInput&&... input) {
  JsonDocument filter;
  buildAircraftFilter(filter);
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, std::forward<TInput>(input)...,
                                                   DeserializationOption::Filter(filter));
  if (err) {
    return {false, 0, err.c_str()};
  }
  // A 200 without "ac" (e.g. an error object) is not an empty sky; don't clear the radar.
  if (!doc["ac"].is<JsonArray>()) {
    return {false, 0, "no ac array"};
  }
  return {true, extractAircraft(doc, include_ground, out, capacity), nullptr};
}

}  // namespace

void formatSpeed(const Aircraft& ac, char* out, size_t out_len) {
  out[0] = '\0';
  if (ac.speed_kts > 0) {
    snprintf(out, out_len, "%u kts", static_cast<unsigned>(ac.speed_kts));
  }
}

void buildAircraftFilter(JsonDocument& filter) {
  filter.clear();
  JsonObject plane = filter["ac"].add<JsonObject>();
  for (const char* key : kFilterKeys) {
    plane[key] = true;
  }
}

ParseResult parseAircraft(const char* json, size_t len, bool include_ground, Aircraft* out,
                          size_t capacity) {
  return parseFiltered(include_ground, out, capacity, json, len);
}

ParseResult parseAircraft(BodyReader& body, bool include_ground, Aircraft* out,
                          size_t capacity) {
  const ParseResult result = parseFiltered(include_ground, out, capacity, body);
  body.drain();
  return result;
}

}  // namespace adsb_parse

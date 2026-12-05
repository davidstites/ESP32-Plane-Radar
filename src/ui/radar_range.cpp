#include "ui/radar_range.h"

#include <radar_geo/radar_geo.h>

#include "ui/radar_theme.h"

#include <Preferences.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ui::radar {

namespace {

constexpr char kPrefsNamespace[] = "planeradar";
constexpr char kPrefsRangeKey[] = "rangeIdx";  // legacy: preset index
constexpr char kPrefsRangeKmKey[] = "outerKm";  // not "ring3Km": that was a different distance
constexpr char kPrefsUnitKey[] = "distUnit";
constexpr char kPrefsRunwaysKey[] = "showRwys";
constexpr char kPrefsPrecipKey[] = "showPrecip";
constexpr uint8_t kDefaultRangeIndex = 1;  // 10-unit range
constexpr radar_geo::DistanceUnit kDefaultUnit = radar_geo::DistanceUnit::kStatuteMiles;

Preferences s_prefs;
float s_outer_km = kRangePresetUnits[kDefaultRangeIndex] * radar_geo::kmPerUnit(kDefaultUnit);
radar_geo::DistanceUnit s_unit = kDefaultUnit;
bool s_show_runways = true;
bool s_show_precip = true;

void saveRangeKm() {
  if (!s_prefs.begin(kPrefsNamespace, false)) {
    return;
  }
  s_prefs.putFloat(kPrefsRangeKmKey, s_outer_km);
  s_prefs.end();
}

void saveUnit() {
  if (!s_prefs.begin(kPrefsNamespace, false)) {
    return;
  }
  s_prefs.putUChar(kPrefsUnitKey, static_cast<uint8_t>(s_unit));
  s_prefs.end();
}

void saveShowPrecip() {
  if (!s_prefs.begin(kPrefsNamespace, false)) {
    return;
  }
  s_prefs.putBool(kPrefsPrecipKey, s_show_precip);
  s_prefs.end();
}

void saveShowRunways() {
  if (!s_prefs.begin(kPrefsNamespace, false)) {
    return;
  }
  s_prefs.putBool(kPrefsRunwaysKey, s_show_runways);
  s_prefs.end();
}

bool portalCheckboxChecked(const char* value) {
  if (value == nullptr || value[0] == '\0') {
    return false;
  }
  // WiFiManager checkbox submits its value= attribute ("T", or "F" if we prefilled F).
  if ((value[0] == 'T' || value[0] == 't' || value[0] == 'F' || value[0] == 'f') &&
      value[1] == '\0') {
    return true;
  }
  return strcmp(value, "on") == 0;
}

}  // namespace

void rangeInit() {
  if (!s_prefs.begin(kPrefsNamespace, true)) {
    return;
  }
  const uint8_t saved_unit = s_prefs.getUChar(kPrefsUnitKey, static_cast<uint8_t>(kDefaultUnit));
  s_unit = saved_unit == static_cast<uint8_t>(radar_geo::DistanceUnit::kNauticalMiles)
               ? radar_geo::DistanceUnit::kNauticalMiles
               : radar_geo::DistanceUnit::kStatuteMiles;
  const float saved_km = s_prefs.getFloat(kPrefsRangeKmKey, 0.0f);
  // clampRingKm returns its input untouched when it is already within one to 25 units.
  if (radar_geo::clampRingKm(saved_km, s_unit) == saved_km) {
    s_outer_km = saved_km;
  } else {
    const uint8_t saved = s_prefs.getUChar(kPrefsRangeKey, kDefaultRangeIndex);
    s_outer_km = kRangePresetUnits[(saved < kRangePresetCount) ? saved : kDefaultRangeIndex] *
                 radar_geo::kmPerUnit(s_unit);
  }
  s_show_runways = s_prefs.getBool(kPrefsRunwaysKey, true);
  s_show_precip = s_prefs.getBool(kPrefsPrecipKey, true);
  s_prefs.end();
}

void rangeNext() {
  float presets_km[kRangePresetCount];
  for (size_t i = 0; i < kRangePresetCount; ++i) {
    presets_km[i] = kRangePresetUnits[i] * radar_geo::kmPerUnit(s_unit);
  }
  s_outer_km = radar_geo::nextRingKm(s_outer_km, presets_km, kRangePresetCount);
  saveRangeKm();
}

RangePreset rangeCurrent() { return {s_outer_km}; }

float fetchRadiusKm() {
  const float outer_km = rangeCurrent().outer_km;
  const float screen_r_px =
      static_cast<float>(kCenterX - kBeyondRingScreenMarginPx);
  return outer_km * (screen_r_px / static_cast<float>(kGridOuterRadius));
}

radar_geo::DistanceUnit distanceUnit() { return s_unit; }

bool showRunways() { return s_show_runways; }

bool showPrecip() { return s_show_precip; }

void saveUnitFromPortal(const char* unit_value) {
  radar_geo::DistanceUnit unit;
  if (!radar_geo::parseUnit(unit_value, &unit)) {
    Serial.println("Invalid distance unit in portal — keeping previous unit");
    return;
  }
  s_unit = unit;
  saveUnit();
  // The same number of km can be over the new unit's limit (25 nm is more than 25 sm).
  s_outer_km = radar_geo::clampRingKm(s_outer_km, s_unit);
  saveRangeKm();
  Serial.printf("Distance units: %s\n", radar_geo::unitSuffix(s_unit));
}

void saveRangeFromPortal(const char* text) {
  float km = 0.0f;
  if (!radar_geo::parseRingRangeKm(text, s_unit, &km)) {
    Serial.println("Invalid range in portal — keeping previous range");
    return;
  }
  s_outer_km = km;
  saveRangeKm();
  char label[12];
  formatCurrentRangeLabel(label, sizeof(label));
  Serial.printf("Range: %s\n", label);
}

void formatRangeForPortal(char* buf, size_t len) {
  radar_geo::formatRingValue(buf, len, s_outer_km, s_unit);
}

void saveRunwaysFromPortal(const char* checkbox_value) {
  s_show_runways = portalCheckboxChecked(checkbox_value);
  saveShowRunways();
  Serial.printf("Runway overlay: %s\n", s_show_runways ? "on" : "off");
}

void savePrecipFromPortal(const char* checkbox_value) {
  s_show_precip = portalCheckboxChecked(checkbox_value);
  saveShowPrecip();
  Serial.printf("Precipitation overlay: %s\n", s_show_precip ? "on" : "off");
}

void formatCurrentRangeLabel(char* buf, size_t len) {
  radar_geo::formatRingLabel(buf, len, rangeCurrent().outer_km, s_unit);
}

void unitsReset() {
  s_unit = kDefaultUnit;
  s_outer_km = radar_geo::clampRingKm(s_outer_km, s_unit);
  s_show_runways = true;
  s_show_precip = true;
  if (s_prefs.begin(kPrefsNamespace, false)) {
    s_prefs.putFloat(kPrefsRangeKmKey, s_outer_km);
    s_prefs.remove(kPrefsUnitKey);
    s_prefs.remove(kPrefsRunwaysKey);
    s_prefs.remove(kPrefsPrecipKey);
    s_prefs.end();
  }
}

}  // namespace ui::radar

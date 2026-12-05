#pragma once

#include <radar_geo/radar_geo.h>

#include <cstddef>
#include <cstdint>

namespace ui::radar {

/**
 * Range presets, as the number on ring 3 (¾ of outer radius) in the chosen unit (sm or nm):
 *   5  — pattern / very local (airfield vicinity)
 *  10  — default; neighborhood spotting
 *  15  — wider local area
 *  25  — metro / regional picture
 *
 * Outer radius (for aircraft math) is ring-3 distance ÷ 0.75.
 */
struct RangePreset {
  /** Distance shown on ring 3 (¾ of outer radius), always stored in km. */
  float ring3_km;
  float outer_km;
};

constexpr float kRing3ToOuterKm = 4.0f / 3.0f;

constexpr float kRangePresetUnits[] = {5.0f, 10.0f, 15.0f, 25.0f};

constexpr size_t kRangePresetCount =
    sizeof(kRangePresetUnits) / sizeof(kRangePresetUnits[0]);

/** Load saved range and distance units from flash. Call once after boot. */
void rangeInit();
/** Step to the next larger preset (wrapping to the smallest) and save to flash. */
void rangeNext();
/** The current range: a preset, or the value set in the WiFi portal. */
RangePreset rangeCurrent();
/** ADSB fetch radius (km): scaled to screen edge so beyond-ring dots have data. */
float fetchRadiusKm();

/** The unit ranges and ring labels are shown in. */
radar_geo::DistanceUnit distanceUnit();
bool showRunways();
/** Whether the NEXRAD precipitation layer is on (US coverage only). */
bool showPrecip();
/**
 * WiFi portal unit field: "sm" or "nm"; anything else keeps the current unit. The range is
 * kept within the new unit's 25-unit limit.
 */
void saveUnitFromPortal(const char* unit_value);
/**
 * WiFi portal range field, in the unit chosen by the unit field (save that first).
 * Clamped to 25 of that unit; ignored if not a number.
 */
void saveRangeFromPortal(const char* text);
/** The current range in the display units, for prefilling the portal field. */
void formatRangeForPortal(char* buf, size_t len);
void saveRunwaysFromPortal(const char* checkbox_value);
void savePrecipFromPortal(const char* checkbox_value);
void formatCurrentRing3Label(char* buf, size_t len);
/** Reset distance units to statute miles (e.g. with WiFi credential wipe). */
void unitsReset();

}  // namespace ui::radar

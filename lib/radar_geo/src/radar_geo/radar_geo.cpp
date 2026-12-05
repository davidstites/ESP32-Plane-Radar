#include "radar_geo/radar_geo.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace radar_geo {

const char* airportDisplayIdent(const char* icao) {
  const bool four_letters_with_k =
      icao[0] == 'K' && icao[1] != '\0' && icao[2] != '\0' && icao[3] != '\0' && icao[4] == '\0';
  return four_letters_with_k ? icao + 1 : icao;
}

const char* unitSuffix(DistanceUnit unit) {
  return unit == DistanceUnit::kNauticalMiles ? "nm" : "sm";
}

bool parseUnit(const char* text, DistanceUnit* out) {
  if (text == nullptr) {
    return false;
  }
  for (const DistanceUnit unit : {DistanceUnit::kStatuteMiles, DistanceUnit::kNauticalMiles}) {
    if (std::strcmp(text, unitSuffix(unit)) == 0) {
      *out = unit;
      return true;
    }
  }
  return false;
}

float clampRingKm(float km, DistanceUnit unit) {
  const float unit_km = kmPerUnit(unit);
  return std::min(std::max(km, unit_km), kMaxRingUnits * unit_km);
}

void formatRingLabel(char* buf, size_t len, float ring_km, DistanceUnit unit) {
  const int value = static_cast<int>(std::lround(ring_km / kmPerUnit(unit)));
  std::snprintf(buf, len, "%d%s", value, unitSuffix(unit));
}

void formatRingValue(char* buf, size_t len, float ring_km, DistanceUnit unit) {
  std::snprintf(buf, len, "%.1f", ring_km / kmPerUnit(unit));
}

bool parseRingRangeKm(const char* text, DistanceUnit unit, float* out_km) {
  if (text == nullptr) {
    return false;
  }
  char* end = nullptr;
  const double value = std::strtod(text, &end);
  while (end != text && *end == ' ') {
    ++end;
  }
  if (end == text || *end != '\0' || !std::isfinite(value)) {
    return false;
  }
  *out_km = clampRingKm(static_cast<float>(value) * kmPerUnit(unit), unit);
  return true;
}

float nextRingKm(float current_km, const float* presets_km, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (presets_km[i] > current_km + 0.01f) {
      return presets_km[i];
    }
  }
  return presets_km[0];
}

bool sameView(const ViewKey& a, const ViewKey& b) {
  return a.center_lat == b.center_lat && a.center_lon == b.center_lon &&
         a.outer_km == b.outer_km;
}

OffsetKm offsetKm(double center_lat, double center_lon, float lat, float lon) {
  // Longitude degrees shrink toward the poles; scale by cos(latitude) so
  // east-west distance isn't overstated away from the equator.
  const float center_lat_rad = static_cast<float>(center_lat) * kDegToRad;
  OffsetKm o;
  o.dx = static_cast<float>(lon - center_lon) * kKmPerDeg * std::cos(center_lat_rad);
  o.dy = static_cast<float>(lat - center_lat) * kKmPerDeg;
  o.dist = std::sqrt(o.dx * o.dx + o.dy * o.dy);
  return o;
}

LatLon deadReckon(float lat, float lon, float track_deg, float gs_knots, uint32_t elapsed_ms) {
  constexpr float kMsPerHour = 3600000.0f;
  const float dist_km = gs_knots * kKmPerNm * (static_cast<float>(elapsed_ms) / kMsPerHour);
  const float rad = track_deg * kDegToRad;
  return {lat + dist_km * std::cos(rad) / kKmPerDeg,
          lon + dist_km * std::sin(rad) / (kKmPerDeg * std::cos(lat * kDegToRad))};
}

ScreenPoint toScreen(const OffsetKm& offset, float outer_km, int outer_radius_px, int center_x,
                     int center_y) {
  const float px_per_km = static_cast<float>(outer_radius_px) / outer_km;
  return {center_x + static_cast<int>(std::lround(offset.dx * px_per_km)),
          center_y - static_cast<int>(std::lround(offset.dy * px_per_km))};
}

int distSq(int x, int y, int center_x, int center_y) {
  const int dx = x - center_x;
  const int dy = y - center_y;
  return dx * dx + dy * dy;
}

ScreenPoint clipToDisc(ScreenPoint from, ScreenPoint to, int center_x, int center_y,
                       int radius) {
  const int radius_sq = radius * radius;
  if (distSq(to.x, to.y, center_x, center_y) <= radius_sq) {
    return to;
  }

  const int dx = to.x - from.x;
  const int dy = to.y - from.y;
  for (float t = 1.0f; t > 0.0f; t -= 0.05f) {
    const ScreenPoint p = {from.x + static_cast<int>(std::lround(dx * t)),
                           from.y + static_cast<int>(std::lround(dy * t))};
    if (distSq(p.x, p.y, center_x, center_y) <= radius_sq) {
      return p;
    }
  }
  return from;
}

bool rectsOverlap(const Rect& a, const Rect& b) {
  return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

bool segmentIntersectsRect(int x0, int y0, int x1, int y1, const Rect& rect) {
  // Liang-Barsky: clip the parametric segment to each side of the rectangle in turn.
  float t_enter = 0.0f;
  float t_exit = 1.0f;
  const auto clip = [&](float p, float q) {
    if (p == 0.0f) {
      return q >= 0.0f;  // parallel to this side: inside only if on the inner side of it
    }
    const float t = q / p;
    if (p < 0.0f) {
      if (t > t_exit) return false;
      if (t > t_enter) t_enter = t;
    } else {
      if (t < t_enter) return false;
      if (t < t_exit) t_exit = t;
    }
    return true;
  };

  const float dx = static_cast<float>(x1 - x0);
  const float dy = static_cast<float>(y1 - y0);
  return clip(-dx, static_cast<float>(x0 - rect.x)) &&
         clip(dx, static_cast<float>(rect.x + rect.w - x0)) &&
         clip(-dy, static_cast<float>(y0 - rect.y)) &&
         clip(dy, static_cast<float>(rect.y + rect.h - y0));
}

int firstClearCandidate(const Rect* candidates, size_t candidate_count, const Rect* placed,
                        size_t placed_count) {
  for (size_t c = 0; c < candidate_count; ++c) {
    bool clear = true;
    for (size_t p = 0; p < placed_count && clear; ++p) {
      clear = !rectsOverlap(candidates[c], placed[p]);
    }
    if (clear) {
      return static_cast<int>(c);
    }
  }
  return -1;
}

}  // namespace radar_geo

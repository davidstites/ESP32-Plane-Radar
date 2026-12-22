#include "metar_parse/metar_parser.h"

#include <cstdio>
#include <cstring>

namespace metar_parse {

namespace {

constexpr char kPathPrefix[] = "/api/data/metar?ids=";
constexpr char kPathSuffix[] = "&format=json&hours=2";
constexpr char kStationInfoPrefix[] = "/api/data/stationinfo?ids=";
constexpr char kStationInfoSuffix[] = "&format=json";
constexpr size_t kIcaoLen = 4;

bool alreadySeen(const Station* stations, size_t count, const char* icao) {
  for (size_t i = 0; i < count; ++i) {
    if (strcmp(stations[i].icao, icao) == 0) {
      return true;
    }
  }
  return false;
}

bool metarSite(JsonObjectConst entry) {
  for (JsonVariantConst type : entry["siteType"].as<JsonArrayConst>()) {
    if (strcmp(type | "", "METAR") == 0) {
      return true;
    }
  }
  return false;
}

bool buildPath(char* out, size_t out_size, const char* prefix, const char* suffix,
               const char* const* icaos, size_t count) {
  if (out_size > 0) {
    out[0] = '\0';
  }
  if (count == 0) {
    return false;
  }

  size_t len = 0;
  const auto append = [&](const char* text) {
    const size_t n = strlen(text);
    if (len + n + 1 > out_size) {
      return false;
    }
    memcpy(out + len, text, n + 1);
    len += n;
    return true;
  };

  bool fits = append(prefix);
  for (size_t i = 0; i < count && fits; ++i) {
    fits = (i == 0 || append(",")) && append(icaos[i]);
  }
  fits = fits && append(suffix);
  if (!fits && out_size > 0) {
    out[0] = '\0';
  }
  return fits;
}

}  // namespace

Category categoryFromText(const char* text) {
  if (text == nullptr) {
    return Category::kUnknown;
  }
  if (strcmp(text, "VFR") == 0) {
    return Category::kVfr;
  }
  if (strcmp(text, "MVFR") == 0) {
    return Category::kMvfr;
  }
  if (strcmp(text, "IFR") == 0) {
    return Category::kIfr;
  }
  if (strcmp(text, "LIFR") == 0) {
    return Category::kLifr;
  }
  return Category::kUnknown;
}

void buildMetarFilter(JsonDocument& filter) {
  filter[0]["icaoId"] = true;
  filter[0]["fltCat"] = true;
}

ParseResult extractStations(const JsonDocument& doc, Station* out, size_t capacity) {
  if (!doc.is<JsonArrayConst>()) {
    return {false, 0, "METAR response is not an array"};
  }

  size_t count = 0;
  for (JsonObjectConst report : doc.as<JsonArrayConst>()) {
    if (count >= capacity) {
      break;
    }
    const char* icao = report["icaoId"] | "";
    const size_t len = strlen(icao);
    if (len == 0 || len > kIcaoLen || alreadySeen(out, count, icao)) {
      continue;
    }
    memcpy(out[count].icao, icao, len + 1);
    out[count].category = categoryFromText(report["fltCat"] | static_cast<const char*>(nullptr));
    ++count;
  }
  return {true, count, nullptr};
}

bool buildRequestPath(char* out, size_t out_size, const char* const* icaos, size_t count) {
  return buildPath(out, out_size, kPathPrefix, kPathSuffix, icaos, count);
}

void buildStationInfoFilter(JsonDocument& filter) {
  filter[0]["icaoId"] = true;
  filter[0]["siteType"] = true;
}

ParseResult extractMetarSites(const JsonDocument& doc, SiteId* out, size_t capacity) {
  if (!doc.is<JsonArrayConst>()) {
    return {false, 0, "station info response is not an array"};
  }

  size_t count = 0;
  for (JsonObjectConst entry : doc.as<JsonArrayConst>()) {
    if (count >= capacity) {
      break;
    }
    const char* icao = entry["icaoId"] | "";
    const size_t len = strlen(icao);
    if (len == 0 || len > kIcaoLen || !metarSite(entry)) {
      continue;
    }
    memcpy(out[count].icao, icao, len + 1);
    ++count;
  }
  return {true, count, nullptr};
}

bool buildStationInfoPath(char* out, size_t out_size, const char* const* icaos, size_t count) {
  return buildPath(out, out_size, kStationInfoPrefix, kStationInfoSuffix, icaos, count);
}

void SiteCache::clear() { count_ = 0; }

const SiteCache::Entry* SiteCache::find(const char* icao) const {
  for (size_t i = 0; i < count_; ++i) {
    if (strcmp(entries_[i].icao, icao) == 0) {
      return &entries_[i];
    }
  }
  return nullptr;
}

size_t SiteCache::unchecked(const char* const* icaos, size_t count, const char** out,
                            size_t cap) const {
  if (count_ >= kMaxSiteCache) {
    return 0;
  }
  size_t found = 0;
  for (size_t i = 0; i < count && found < cap; ++i) {
    if (find(icaos[i]) == nullptr) {
      out[found++] = icaos[i];
    }
  }
  return found;
}

void SiteCache::recordLookup(const char* const* requested, size_t requested_count,
                             const SiteId* sites, size_t site_count) {
  for (size_t i = 0; i < requested_count && count_ < kMaxSiteCache; ++i) {
    if (find(requested[i]) != nullptr) {
      continue;
    }
    Entry& entry = entries_[count_++];
    snprintf(entry.icao, sizeof(entry.icao), "%s", requested[i]);
    entry.has_metar = false;
    for (size_t j = 0; j < site_count; ++j) {
      if (strcmp(sites[j].icao, requested[i]) == 0) {
        entry.has_metar = true;
        break;
      }
    }
  }
}

bool SiteCache::hasMetarStation(const char* icao) const {
  const Entry* entry = find(icao);
  return entry != nullptr && entry->has_metar;
}

}  // namespace metar_parse

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>

#include "../support/fixture.h"
#include "metar_parse/metar_parser.h"

using metar_parse::Category;
using metar_parse::extractStations;
using metar_parse::kMaxStations;
using metar_parse::parseStations;
using metar_parse::SiteId;
using metar_parse::Station;

namespace {

Category categoryOf(const Station* stations, size_t count, const char* icao) {
  for (size_t i = 0; i < count; ++i) {
    if (strcmp(stations[i].icao, icao) == 0) {
      return stations[i].category;
    }
  }
  return Category::kUnknown;
}

}  // namespace

TEST(MetarCategory, MapsEveryNoaaCategory) {
  EXPECT_EQ(metar_parse::categoryFromText("VFR"), Category::kVfr);
  EXPECT_EQ(metar_parse::categoryFromText("MVFR"), Category::kMvfr);
  EXPECT_EQ(metar_parse::categoryFromText("IFR"), Category::kIfr);
  EXPECT_EQ(metar_parse::categoryFromText("LIFR"), Category::kLifr);
}

TEST(MetarCategory, AnythingElseIsUnknown) {
  EXPECT_EQ(metar_parse::categoryFromText(nullptr), Category::kUnknown);
  EXPECT_EQ(metar_parse::categoryFromText(""), Category::kUnknown);
  EXPECT_EQ(metar_parse::categoryFromText("vfr"), Category::kUnknown);
  EXPECT_EQ(metar_parse::categoryFromText("VFRX"), Category::kUnknown);
}

TEST(MetarParse, FirstReportPerStationWins) {
  // The feed lists a station's newest report first: SFO got worse after the older VFR.
  const std::string json =
      R"([{"icaoId":"KSFO","fltCat":"IFR"},{"icaoId":"KOAK","fltCat":"VFR"},)"
      R"({"icaoId":"KSFO","fltCat":"VFR"}])";
  Station out[kMaxStations];
  const auto result = parseStations(json, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  ASSERT_EQ(result.count, 2u);
  EXPECT_EQ(categoryOf(out, 2, "KSFO"), Category::kIfr);
  EXPECT_EQ(categoryOf(out, 2, "KOAK"), Category::kVfr);
}

TEST(MetarParse, MissingOrOddCategoryIsUnknown) {
  const std::string json =
      R"([{"icaoId":"KAAA"},{"icaoId":"KBBB","fltCat":null},{"icaoId":"KCCC","fltCat":"???"}])";
  Station out[kMaxStations];
  const auto result = parseStations(json, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  ASSERT_EQ(result.count, 3u);
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(out[i].category, Category::kUnknown);
  }
}

TEST(MetarParse, SkipsEntriesWithoutAUsableId) {
  const std::string json =
      R"([{"fltCat":"VFR"},{"icaoId":"","fltCat":"VFR"},{"icaoId":"TOOLONG","fltCat":"VFR"},)"
      R"({"icaoId":"K1O2","fltCat":"MVFR"}])";
  Station out[kMaxStations];
  const auto result = parseStations(json, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  ASSERT_EQ(result.count, 1u);
  EXPECT_STREQ(out[0].icao, "K1O2");
}

TEST(MetarParse, StopsAtCapacity) {
  const std::string json =
      R"([{"icaoId":"KAAA","fltCat":"VFR"},{"icaoId":"KBBB","fltCat":"VFR"},{"icaoId":"KCCC","fltCat":"VFR"}])";
  Station out[2];
  const auto result = parseStations(json, out, 2);
  ASSERT_TRUE(result.ok);
  EXPECT_EQ(result.count, 2u);
  EXPECT_STREQ(out[1].icao, "KBBB");
}

TEST(MetarParse, EmptyArrayIsSuccessWithNoStations) {
  Station out[kMaxStations];
  const auto result = parseStations(std::string("[]"), out, kMaxStations);
  EXPECT_TRUE(result.ok);
  EXPECT_EQ(result.count, 0u);
  EXPECT_EQ(result.error, nullptr);
}

TEST(MetarParse, RejectsNonArrayJson) {
  Station out[kMaxStations];
  const auto result = parseStations(std::string(R"({"error":"nope"})"), out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_EQ(result.count, 0u);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarParse, RejectsBrokenJson) {
  Station out[kMaxStations];
  const auto result = parseStations(std::string(R"([{"icaoId":"KSFO",)"), out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarParse, RejectsBrokenJsonFromAnLvalueString) {
  const std::string json = R"([{"icaoId":"KSFO",)";
  Station out[kMaxStations];
  const auto result = parseStations(json, out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarParse, RejectsBrokenJsonFromAStream) {
  std::istringstream stream(R"([{"icaoId":"KSFO",)");
  Station out[kMaxStations];
  const auto result = parseStations(stream, out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarParse, ReadsFromAStream) {
  std::istringstream stream(R"([{"icaoId":"KSFO","fltCat":"LIFR"}])");
  Station out[kMaxStations];
  const auto result = parseStations(stream, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  ASSERT_EQ(result.count, 1u);
  EXPECT_EQ(out[0].category, Category::kLifr);
}

TEST(MetarParse, RecordedResponseGivesOneCategoryPerStation) {
  const std::string json = readFixture("metar_5_stations_3h.json");
  ASSERT_FALSE(json.empty());
  Station out[kMaxStations];
  const auto result = parseStations(json, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  EXPECT_EQ(result.count, 5u);  // 20 reports across 5 stations
  EXPECT_NE(categoryOf(out, result.count, "KSFO"), Category::kUnknown);
  EXPECT_EQ(categoryOf(out, result.count, "KJFK"), Category::kMvfr);
  EXPECT_EQ(categoryOf(out, result.count, "KORD"), Category::kVfr);
}

TEST(MetarRequestPath, JoinsIdsWithCommas) {
  const char* ids[] = {"KSFO", "KOAK", "E16"};
  char path[128];
  ASSERT_TRUE(metar_parse::buildRequestPath(path, sizeof(path), ids, 3));
  EXPECT_STREQ(path, "/api/data/metar?ids=KSFO,KOAK,E16&format=json&hours=2");
}

TEST(MetarRequestPath, SingleId) {
  const char* ids[] = {"KSFO"};
  char path[128];
  ASSERT_TRUE(metar_parse::buildRequestPath(path, sizeof(path), ids, 1));
  EXPECT_STREQ(path, "/api/data/metar?ids=KSFO&format=json&hours=2");
}

TEST(MetarRequestPath, NoIdsFails) {
  char path[16] = "junk";
  EXPECT_FALSE(metar_parse::buildRequestPath(path, sizeof(path), nullptr, 0));
  EXPECT_STREQ(path, "");
}

TEST(MetarRequestPath, FailsAndEmptiesWhenItDoesNotFit) {
  const char* ids[] = {"KSFO", "KOAK"};
  char path[40];
  EXPECT_FALSE(metar_parse::buildRequestPath(path, sizeof(path), ids, 2));
  EXPECT_STREQ(path, "");
}

TEST(MetarRequestPath, FailsWhenOnlyTheSuffixIsCut) {
  const char* ids[] = {"KSFO"};
  char path[44];  // prefix + id + suffix is 44 characters, so it needs 45 with the terminator
  EXPECT_FALSE(metar_parse::buildRequestPath(path, sizeof(path), ids, 1));
}

TEST(MetarRequestPath, ZeroSizeBufferIsNeverWritten) {
  const char* ids[] = {"KSFO"};
  char guard[4] = {'x', 'x', 'x', 'x'};
  EXPECT_FALSE(metar_parse::buildRequestPath(guard, 0, ids, 1));
  EXPECT_EQ(guard[0], 'x');
}

TEST(StationInfoPath, JoinsIdsWithCommas) {
  const char* ids[] = {"KSFO", "KE16"};
  char path[128];
  ASSERT_TRUE(metar_parse::buildStationInfoPath(path, sizeof(path), ids, 2));
  EXPECT_STREQ(path, "/api/data/stationinfo?ids=KSFO,KE16&format=json");
}

TEST(StationInfoPath, NoIdsFails) {
  char path[16] = "junk";
  EXPECT_FALSE(metar_parse::buildStationInfoPath(path, sizeof(path), nullptr, 0));
  EXPECT_STREQ(path, "");
}

TEST(StationInfoPath, FailsAndEmptiesWhenItDoesNotFit) {
  const char* ids[] = {"KSFO"};
  char path[42];  // the path is 42 characters, so it needs 43 with the terminator
  EXPECT_FALSE(metar_parse::buildStationInfoPath(path, sizeof(path), ids, 1));
  EXPECT_STREQ(path, "");
}

TEST(MetarSites, KeepsOnlyStationsListingAMetarSite) {
  const std::string json =
      R"([{"icaoId":"KE16","siteType":["METAR"],"site":"San Martin"},)"
      R"({"icaoId":"KSJC","siteType":["METAR","TAF"]},)"
      R"({"icaoId":"KTAF","siteType":["TAF"]},)"
      R"({"icaoId":"KNOT"},)"
      R"({"icaoId":"KODD","siteType":"METAR"}])";
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(json, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  ASSERT_EQ(result.count, 2u);
  EXPECT_STREQ(out[0].icao, "KE16");
  EXPECT_STREQ(out[1].icao, "KSJC");
}

TEST(MetarSites, SkipsEntriesWithoutAUsableId) {
  const std::string json =
      R"([{"siteType":["METAR"]},{"icaoId":"","siteType":["METAR"]},)"
      R"({"icaoId":"TOOLONG","siteType":["METAR"]},{"icaoId":"K1O2","siteType":["METAR"]}])";
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(json, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  ASSERT_EQ(result.count, 1u);
  EXPECT_STREQ(out[0].icao, "K1O2");
}

TEST(MetarSites, StopsAtCapacity) {
  const std::string json =
      R"([{"icaoId":"KAAA","siteType":["METAR"]},{"icaoId":"KBBB","siteType":["METAR"]},)"
      R"({"icaoId":"KCCC","siteType":["METAR"]}])";
  SiteId out[2];
  const auto result = metar_parse::parseMetarSites(json, out, 2);
  ASSERT_TRUE(result.ok);
  EXPECT_EQ(result.count, 2u);
}

TEST(MetarSites, EmptyArrayIsSuccessWithNoSites) {
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(std::string("[]"), out, kMaxStations);
  EXPECT_TRUE(result.ok);
  EXPECT_EQ(result.count, 0u);
  EXPECT_EQ(result.error, nullptr);
}

TEST(MetarSites, RejectsNonArrayJson) {
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(std::string(R"({"error":"x"})"), out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarSites, RejectsBrokenJson) {
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(std::string(R"([{"icaoId":)"), out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarSites, RejectsBrokenJsonFromAnLvalueString) {
  const std::string json = R"([{"icaoId":)";
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(json, out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarSites, RejectsBrokenJsonFromAStream) {
  std::istringstream stream(R"([{"icaoId":)");
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(stream, out, kMaxStations);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error, nullptr);
}

TEST(MetarSites, ReadsFromAStream) {
  std::istringstream stream(R"([{"icaoId":"KE16","siteType":["METAR"]}])");
  SiteId out[kMaxStations];
  const auto result = metar_parse::parseMetarSites(stream, out, kMaxStations);
  ASSERT_TRUE(result.ok);
  ASSERT_EQ(result.count, 1u);
  EXPECT_STREQ(out[0].icao, "KE16");
}

TEST(SiteCache, EverythingIsUncheckedWhenNew) {
  metar_parse::SiteCache cache;
  const char* ids[] = {"KE16", "KSJC"};
  const char* out[4];
  EXPECT_EQ(cache.unchecked(ids, 2, out, 4), 2u);
  EXPECT_STREQ(out[0], "KE16");
  EXPECT_STREQ(out[1], "KSJC");
  EXPECT_FALSE(cache.hasMetarStation("KE16"));
}

TEST(SiteCache, ALookupMarksEveryRequestedIdChecked) {
  metar_parse::SiteCache cache;
  const char* ids[] = {"KE16", "KPVT"};  // KPVT has no weather station
  SiteId sites[1];
  strcpy(sites[0].icao, "KE16");
  cache.recordLookup(ids, 2, sites, 1);
  const char* out[4];
  EXPECT_EQ(cache.unchecked(ids, 2, out, 4), 0u);
  EXPECT_TRUE(cache.hasMetarStation("KE16"));
  EXPECT_FALSE(cache.hasMetarStation("KPVT"));
}

TEST(SiteCache, OnlyAsksAboutIdsItHasNotSeen) {
  metar_parse::SiteCache cache;
  const char* first[] = {"KE16"};
  cache.recordLookup(first, 1, nullptr, 0);
  const char* ids[] = {"KE16", "KSJC", "KPAO"};
  const char* out[4];
  ASSERT_EQ(cache.unchecked(ids, 3, out, 4), 2u);
  EXPECT_STREQ(out[0], "KSJC");
  EXPECT_STREQ(out[1], "KPAO");
}

TEST(SiteCache, UncheckedStopsAtTheOutputCapacity) {
  metar_parse::SiteCache cache;
  const char* ids[] = {"KAAA", "KBBB", "KCCC"};
  const char* out[2];
  EXPECT_EQ(cache.unchecked(ids, 3, out, 2), 2u);
}

TEST(SiteCache, ClearForgetsEverything) {
  metar_parse::SiteCache cache;
  const char* ids[] = {"KE16"};
  SiteId sites[1];
  strcpy(sites[0].icao, "KE16");
  cache.recordLookup(ids, 1, sites, 1);
  cache.clear();
  const char* out[1];
  EXPECT_EQ(cache.unchecked(ids, 1, out, 1), 1u);
  EXPECT_FALSE(cache.hasMetarStation("KE16"));
}

TEST(SiteCache, WhenFullItStopsRecordingAndStopsAsking) {
  metar_parse::SiteCache cache;
  for (size_t i = 0; i < metar_parse::kMaxSiteCache; ++i) {
    char id[5];
    snprintf(id, sizeof(id), "K%03zu", i);
    const char* one[] = {id};
    cache.recordLookup(one, 1, nullptr, 0);
  }
  const char* extra[] = {"KZZZ"};
  cache.recordLookup(extra, 1, nullptr, 0);  // dropped: no room
  const char* out[1];
  EXPECT_EQ(cache.unchecked(extra, 1, out, 1), 0u);  // and never worth another request
  EXPECT_FALSE(cache.hasMetarStation("KZZZ"));
}

TEST(SiteCache, ARepeatedIdIsRecordedOnce) {
  metar_parse::SiteCache cache;
  const char* ids[] = {"KE16", "KE16"};
  SiteId sites[1];
  strcpy(sites[0].icao, "KE16");
  cache.recordLookup(ids, 2, sites, 1);
  cache.recordLookup(ids, 2, sites, 1);
  EXPECT_TRUE(cache.hasMetarStation("KE16"));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

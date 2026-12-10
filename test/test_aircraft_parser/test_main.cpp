#include <gtest/gtest.h>

#include <ArduinoJson.h>

#include <cstring>
#include <string>

#include "../support/fixture.h"
#include "adsb_parse/aircraft_parser.h"

using adsb_parse::Aircraft;
using adsb_parse::kMaxAircraft;
using adsb_parse::ParseResult;
using adsb_parse::parseAircraft;

namespace {

ParseResult parse(const std::string& json, Aircraft* out, size_t capacity = kMaxAircraft,
                  bool include_ground = false) {
  return parseAircraft(json.data(), json.size(), include_ground, out, capacity);
}

/** Parse a single-aircraft document {"ac":[<plane>]} with ground aircraft included. */
Aircraft parseOne(const std::string& plane) {
  Aircraft out[1] = {};
  const ParseResult r = parse("{\"ac\":[" + plane + "]}", out, 1, true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.count, 1u);
  return out[0];
}

}  // namespace

TEST(AircraftParserTest, AmsterdamFixtureParses) {
  const std::string json = readFixture("amsterdam_30nm.json");
  ASSERT_FALSE(json.empty());

  JsonDocument doc;
  ASSERT_FALSE(deserializeJson(doc, json));
  size_t expected = 0;
  JsonObject first_airborne;
  for (JsonObject plane : doc["ac"].as<JsonArray>()) {
    const bool positioned = plane["lat"].is<float>() && plane["lon"].is<float>();
    const bool ground = plane["alt_baro"] == "ground";
    if (positioned && !ground) {
      if (expected == 0) {
        first_airborne = plane;
      }
      ++expected;
    }
  }
  ASSERT_GT(expected, 0u);

  Aircraft out[kMaxAircraft] = {};
  const ParseResult r = parse(json, out);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.error, nullptr);
  EXPECT_EQ(r.count, expected);
  EXPECT_FLOAT_EQ(out[0].lat, first_airborne["lat"].as<float>());
  EXPECT_FLOAT_EQ(out[0].lon, first_airborne["lon"].as<float>());
}

TEST(AircraftParserTest, GroundAircraftSkippedByDefault) {
  Aircraft out[1] = {};
  const ParseResult r = parse(R"({"ac":[{"lat":1,"lon":2,"alt_baro":"ground"}]})", out, 1, false);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.count, 0u);
}

TEST(AircraftParserTest, GroundAircraftKeptWhenIncluded) {
  const Aircraft a = parseOne(R"({"lat":1,"lon":2,"alt_baro":"ground"})");
  EXPECT_STREQ(a.alt, "GND");
}

TEST(AircraftParserTest, MissingLatOrLonSkipped) {
  Aircraft out[2] = {};
  const ParseResult r = parse(R"({"ac":[{"lon":2},{"lat":1},{"lat":"x","lon":2}]})", out, 2);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.count, 0u);
}

TEST(AircraftParserTest, PositionAgeFromSeenPos) {
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"seen_pos":1.5})").pos_age_ms, 1500u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"seen_pos":2})").pos_age_ms, 2000u);
}

TEST(AircraftParserTest, PositionAgeDefaultsToZeroWhenMissingOrNegative) {
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2})").pos_age_ms, 0u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"seen_pos":-3})").pos_age_ms, 0u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"seen_pos":"soon"})").pos_age_ms, 0u);
}

TEST(AircraftParserTest, PositionAgeCapped) {
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"seen_pos":29.9})").pos_age_ms, 29900u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"seen_pos":30})").pos_age_ms, adsb_parse::kMaxPosAgeMs);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"seen_pos":900})").pos_age_ms, adsb_parse::kMaxPosAgeMs);
}

TEST(AircraftParserTest, NoseHeadingFallbackOrder) {
  EXPECT_FLOAT_EQ(
      parseOne(R"({"lat":1,"lon":2,"true_heading":10,"mag_heading":20,"track":30,"dir":40})")
          .nose_deg,
      10.0f);
  EXPECT_FLOAT_EQ(
      parseOne(R"({"lat":1,"lon":2,"mag_heading":20,"track":30,"dir":40})").nose_deg, 20.0f);
  EXPECT_FLOAT_EQ(parseOne(R"({"lat":1,"lon":2,"track":30,"dir":40})").nose_deg, 30.0f);
  EXPECT_FLOAT_EQ(parseOne(R"({"lat":1,"lon":2,"dir":40.5})").nose_deg, 40.5f);
  EXPECT_FLOAT_EQ(parseOne(R"({"lat":1,"lon":2})").nose_deg, 0.0f);
}

TEST(AircraftParserTest, TrackHeadingFallbackOrder) {
  EXPECT_FLOAT_EQ(
      parseOne(R"({"lat":1,"lon":2,"true_heading":10,"mag_heading":20,"track":30,"dir":40})")
          .track_deg,
      30.0f);
  EXPECT_FLOAT_EQ(
      parseOne(R"({"lat":1,"lon":2,"true_heading":10,"mag_heading":20,"dir":40})").track_deg,
      10.0f);
  EXPECT_FLOAT_EQ(parseOne(R"({"lat":1,"lon":2,"mag_heading":20,"dir":40})").track_deg, 20.0f);
  EXPECT_FLOAT_EQ(parseOne(R"({"lat":1,"lon":2,"dir":40})").track_deg, 40.0f);
  EXPECT_FLOAT_EQ(parseOne(R"({"lat":1,"lon":2})").track_deg, 0.0f);
}

TEST(AircraftParserTest, GroundSpeedFallbackOrder) {
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"gs":100,"tas":200,"ias":300})").gs_knots,
                  100u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"tas":200,"ias":300})").gs_knots, 200u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"ias":300})").gs_knots, 300u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2})").gs_knots, 0u);
}

TEST(AircraftParserTest, CallsignTrimmedAndHexFallback) {
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"flight":"KLM174  ","hex":"484f6d"})").callsign,
               "KLM174");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"hex":"484f6d"})").callsign, "484f6d");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"flight":"    ","hex":"484f6d"})").callsign,
               "484f6d");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"flight":"ABCDEFGHIJ"})").callsign, "ABCDEFGH");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2})").callsign, "");
}

TEST(AircraftParserTest, RegistrationUsedWhenNoCallsign) {
  EXPECT_STREQ(
      parseOne(R"({"lat":1,"lon":2,"flight":"KLM174","r":"PH-BXA","hex":"484f6d"})").callsign,
      "KLM174");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"r":"N51448","hex":"a67350"})").callsign, "N51448");
  EXPECT_STREQ(
      parseOne(R"({"lat":1,"lon":2,"flight":"    ","r":"N51448  ","hex":"a67350"})").callsign,
      "N51448");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"r":"    ","hex":"a67350"})").callsign, "a67350");
}

TEST(AircraftParserTest, AnonymousNonIcaoTargetsHidden) {
  // Room for exactly the three keepers: a hidden target must not use up a slot.
  Aircraft out[3] = {};
  const ParseResult r = parse(R"({"ac":[
      {"lat":1,"lon":2,"hex":"~2b0268"},
      {"lat":1,"lon":2,"hex":"~2b057b","flight":"    ","r":"  "},
      {"lat":1,"lon":2,"hex":"~2b0001","flight":"N102UC"},
      {"lat":1,"lon":2,"hex":"~2b0002","r":"N786TX"},
      {"lat":1,"lon":2,"hex":"a00de7"}]})",
                              out, 3);
  ASSERT_TRUE(r.ok);
  ASSERT_EQ(r.count, 3u);
  EXPECT_STREQ(out[0].callsign, "N102UC");
  EXPECT_STREQ(out[1].callsign, "N786TX");
  EXPECT_STREQ(out[2].callsign, "a00de7");
}

TEST(AircraftParserTest, TypeTruncatedTo4) {
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"t":"A20NX"})").type, "A20N");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"t":"B38M"})").type, "B38M");
}

TEST(AircraftParserTest, AltitudeTag) {
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":12000})").alt, "12000 ft");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_geom":1200.6})").alt, "1201 ft");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":"unknown","alt_geom":900})").alt,
               "900 ft");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2})").alt, "");
}

static std::string speedText(const std::string& plane) {
  char buf[16];
  formatSpeed(parseOne(plane), buf, sizeof(buf));
  return buf;
}

TEST(AircraftParserTest, SpeedTag) {
  EXPECT_EQ(speedText(R"({"lat":1,"lon":2,"gs":450.4})"), "450 kts");
  EXPECT_EQ(speedText(R"({"lat":1,"lon":2,"gs":449.6})"), "450 kts");
  EXPECT_EQ(speedText(R"({"lat":1,"lon":2,"gs":0.4})"), "");
  EXPECT_EQ(speedText(R"({"lat":1,"lon":2,"gs":0})"), "");
  EXPECT_EQ(speedText(R"({"lat":1,"lon":2})"), "");
  EXPECT_EQ(speedText(R"({"lat":1,"lon":2,"tas":200,"ias":300})"), "");
  EXPECT_EQ(speedText(R"({"lat":1,"lon":2,"alt_baro":"ground","gs":12})"), "");
}

TEST(AircraftParserTest, SpeedTagKnotsClampToUint16) {
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"gs":450.4})").speed_kts, 450u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"gs":70000})").speed_kts, 65535u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"gs":70000})").gs_knots, 65535u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"gs":-5})").gs_knots, 0u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"tas":200})").gs_knots, 200u);
  EXPECT_EQ(parseOne(R"({"lat":1,"lon":2,"tas":200})").speed_kts, 0u);
}

TEST(AircraftParserTest, AircraftRecordStaysCompact) {
  EXPECT_LE(sizeof(Aircraft), 48u);
}

TEST(AircraftParserTest, AltitudeTagFlightLevel) {
  // Pressure altitude: flight level from 18,000 ft, nearest 100 ft.
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":17999})").alt, "17999 ft");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":18000})").alt, "FL180");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":35000})").alt, "FL350");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":34960})").alt, "FL350");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":35040})").alt, "FL350");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":35075})").alt, "FL351");
  // Geometric fallback: flight level rounded to an even level (200 ft).
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_baro":"unknown","alt_geom":17999})").alt,
               "17999 ft");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_geom":18000})").alt, "FL180");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_geom":35060})").alt, "FL350");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_geom":35160})").alt, "FL352");
  EXPECT_STREQ(parseOne(R"({"lat":1,"lon":2,"alt_geom":35100})").alt, "FL352");
}

TEST(AircraftParserTest, EmptyAcArrayReturnsZero) {
  Aircraft out[1] = {};
  const ParseResult r = parse(R"({"ac":[],"now":1})", out);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.count, 0u);
}

TEST(AircraftParserTest, MissingAcFails) {
  Aircraft out[1] = {};
  const ParseResult r = parse(R"({"msg":"rate limited"})", out);
  EXPECT_FALSE(r.ok);
  EXPECT_STREQ(r.error, "no ac array");
  EXPECT_EQ(r.count, 0u);
}

TEST(AircraftParserTest, NonArrayAcFails) {
  Aircraft out[1] = {};
  ParseResult r = parse(R"({"ac":null})", out);
  EXPECT_FALSE(r.ok);
  EXPECT_STREQ(r.error, "no ac array");
  r = parse(R"({"ac":{"lat":1,"lon":2}})", out);
  EXPECT_FALSE(r.ok);
  r = parse("[]", out);
  EXPECT_FALSE(r.ok);
}

TEST(AircraftParserTest, CapsAtCapacity) {
  const std::string json = readFixture("many_aircraft.json");
  ASSERT_FALSE(json.empty());
  Aircraft out[kMaxAircraft] = {};
  const ParseResult r = parse(json, out, kMaxAircraft, true);
  EXPECT_TRUE(r.ok);
  EXPECT_EQ(r.count, kMaxAircraft);
}

TEST(AircraftParserTest, MalformedJsonFails) {
  Aircraft out[1] = {};
  const ParseResult r = parse("{\"ac\":[", out);
  EXPECT_FALSE(r.ok);
  EXPECT_NE(r.error, nullptr);
  EXPECT_EQ(r.count, 0u);
}

TEST(AircraftParserTest, FailureLeavesOutputUntouched) {
  Aircraft out[1] = {};
  strcpy(out[0].callsign, "KEEP");
  parse(R"({"ac":[{"lat":1,"lon":2,"flight":"NEW"},)", out);
  EXPECT_STREQ(out[0].callsign, "KEEP");
}

TEST(AircraftParserTest, FilterDropsUnusedKeys) {
  JsonDocument filter;
  adsb_parse::buildAircraftFilter(filter);
  JsonDocument doc;
  ASSERT_FALSE(deserializeJson(doc, R"({"ac":[{"lat":1,"lon":2,"rssi":-3}],"now":1})",
                               DeserializationOption::Filter(filter)));
  EXPECT_EQ(doc["ac"][0]["lat"].as<int>(), 1);
  EXPECT_TRUE(doc["ac"][0]["rssi"].isNull());
  EXPECT_TRUE(doc["now"].isNull());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

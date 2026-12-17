// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "geo/outline.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

using rdws::geo::kMaxOutlinePoints;
using rdws::geo::Outline;
using rdws::geo::outlineFromGeoJson;
using rdws::geo::pointFromRequest;
using rdws::geo::readCreate;
using rdws::geo::readUpdate;

namespace {

Outline read(const std::string& json) {
  rapidjson::Document doc;
  doc.Parse(json.c_str());
  EXPECT_FALSE(doc.HasParseError()) << json;
  return outlineFromGeoJson(doc);
}

Outline polygon(const std::string& coordinates) {
  return read(R"({"type":"Polygon","coordinates":)" + coordinates + "}");
}

// A closed ring of that many points
std::string ring(std::size_t points) {
  std::string text = "[";
  for (std::size_t i = 0; i + 1 < points; ++i) {
    text += "[" + std::to_string(static_cast<double>(i) / 1000.0) + ",1],";
  }
  return text + "[0.000000,1]]";
}

} // namespace

TEST(Outline, LongitudeFirstWithEveryDigit) {
  const auto outline =
      polygon("[[[-47.123456789012,-15.5],[-47,-15.5],[-47,-15],[-47.123456789012,-15.5]]]");
  EXPECT_EQ(outline.problem, "");
  EXPECT_EQ(outline.wkt,
            "POLYGON((-47.123456789012 -15.5,-47 -15.5,-47 -15,-47.123456789012 -15.5))");
}

TEST(Outline, HolesAndAltitudes) {
  const auto outline = polygon("[[[0,0,9],[9,0,9],[9,9,9],[0,0,9]],[[5,1],[6,1],[6,2],[5,1]]]");
  EXPECT_EQ(outline.problem, "");
  EXPECT_EQ(outline.wkt, "POLYGON((0 0,9 0,9 9,0 0),(5 1,6 1,6 2,5 1))");
}

TEST(Outline, RefusesWhatIsNoPolygon) {
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"null", "GeoJSON Polygon"},
      {"\"POLYGON((0 0,1 0,1 1,0 0))\"", "GeoJSON Polygon"},
      {"{}", "GeoJSON Polygon"},
      {R"({"type":"Polygon"})", "GeoJSON Polygon"},
      {R"({"type":"Polygon","coordinates":[]})", "GeoJSON Polygon"},
      {R"({"type":"MultiPolygon","coordinates":[]})", "GeoJSON Polygon"},
      {R"({"type":"MultiPolygon","coordinates":[[]]})", "GeoJSON Polygon"},
      {R"({"type":"MultiPolygon","coordinates":[[[0,0],[1,0],[1,1],[0,0]]]})", "at least 4"},
      {R"({"type":"MultiPolygon","coordinates":[[[[0,0],[1,0],[1,1],[0,0]]],[[[5,5],[6,5],[6,6],[5,6]]]]})", "closed"},
      {R"({"type":"LineString","coordinates":[[0,0],[1,0]]})", "GeoJSON Polygon"},
      {R"({"type":"Polygon","coordinates":[[]]})", "at least 4"},
      {R"({"type":"Polygon","coordinates":[[[0,0],[1,0],[0,0]]]})", "at least 4"},
      {R"({"type":"Polygon","coordinates":[[[0,0],[1,0],[1,1],[0,1]]]})", "closed"},
      {R"({"type":"Polygon","coordinates":[[[0,0],[1],[1,1],[0,0]]]})", "[longitude, latitude]"},
      {R"({"type":"Polygon","coordinates":[[[0,0],[1,"0"],[1,1],[0,0]]]})", "[longitude, latitude]"},
      {R"({"type":"Polygon","coordinates":[[[0,0],[181,0],[1,1],[0,0]]]})", "-180 to 180"},
      {R"({"type":"Polygon","coordinates":[[[0,0],[1,-90.1],[1,1],[0,0]]]})", "-90 to 90"}};
  for (const auto& [json, problem] : cases) {
    const auto outline = read(json);
    EXPECT_NE(outline.problem.find(problem), std::string::npos) << json << ": " << outline.problem;
    EXPECT_EQ(outline.wkt, "") << json;
  }
}

TEST(Outline, CountsThePointsOfAllRings) {
  EXPECT_EQ(polygon("[" + ring(kMaxOutlinePoints) + "]").problem, "");
  EXPECT_NE(polygon("[" + ring(kMaxOutlinePoints + 1) + "]").problem, "");
  EXPECT_NE(polygon("[" + ring(kMaxOutlinePoints) + "," + ring(4) + "]").problem, "");
}

TEST(Outline, SeveralPartsEachWithItsHoles) {
  const auto outline = read(R"({"type":"MultiPolygon","coordinates":[
      [[[0,0],[9,0],[9,9],[0,0]],[[5,1],[6,1],[6,2],[5,1]]],
      [[[20,0],[21,0],[21,1],[20,0]]]]})");
  EXPECT_EQ(outline.problem, "");
  EXPECT_EQ(outline.wkt, "MULTIPOLYGON(((0 0,9 0,9 9,0 0),(5 1,6 1,6 2,5 1)),((20 0,21 0,21 1,20 0)))");
}

TEST(Outline, CountsThePointsOfAllParts) {
  const auto parts = [](const std::string& a, const std::string& b) {
    return read(R"({"type":"MultiPolygon","coordinates":[[)" + a + "],[" + b + "]]}").problem;
  };
  EXPECT_EQ(parts(ring(kMaxOutlinePoints - 4), ring(4)), "");
  EXPECT_NE(parts(ring(kMaxOutlinePoints), ring(4)).find("5000"), std::string::npos);
}

TEST(OutlineInput, ACreateTakesWhatIsGiven) {
  rapidjson::Document doc;
  doc.Parse(R"({"area_ha":12.5})");
  EXPECT_EQ(std::stod(readCreate(doc).area), 12.5);
  EXPECT_EQ(readCreate(doc).outline, "");
  doc.Parse(R"({"geometry":{"type":"Point","coordinates":[1,2]}})");
  EXPECT_EQ(readCreate(doc).problem,
            "Invalid field: geometry: it must be a GeoJSON Polygon or MultiPolygon");
}

TEST(OutlineInput, AnUpdateTellsAbsentFromNull) {
  rapidjson::Document doc;
  doc.Parse("{}");
  EXPECT_FALSE(readUpdate(doc).outline.has_value());
  EXPECT_FALSE(readUpdate(doc).area.has_value());
  doc.Parse(R"({"geometry":null,"area_ha":null})");
  const auto cleared = readUpdate(doc);
  ASSERT_TRUE(cleared.outline.has_value() && cleared.area.has_value());
  EXPECT_FALSE(cleared.outline->has_value());
  EXPECT_FALSE(cleared.area->has_value());
  doc.Parse(R"({"geometry":{"type":"Polygon","coordinates":[]}})");
  EXPECT_NE(readUpdate(doc).problem, "");
}

TEST(PointFromRequest, LongitudeFirstAndOnlyAWholeOne) {
  const auto point = [](const std::string& json) {
    rapidjson::Document doc;
    doc.Parse(json.c_str());
    return pointFromRequest(doc);
  };
  EXPECT_EQ(point(R"({"location":{"lat":-22.9,"lng":-47}})"), "POINT(-47.000000 -22.900000)");
  for (const std::string json : {"{}", R"({"location":null})", R"({"location":{"lat":1}})",
                                 R"({"location":{"lat":"1","lng":2}})"}) {
    EXPECT_EQ(point(json), "") << json;
  }
}

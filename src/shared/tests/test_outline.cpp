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
      {R"({"type":"MultiPolygon","coordinates":[[[[0,0],[1,0],[1,1],[0,0]]]]})", "GeoJSON Polygon"},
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

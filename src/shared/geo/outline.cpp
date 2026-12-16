// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "outline.h"

#include <array>
#include <charconv>
#include <cmath>

namespace rdws::geo {

namespace {

Outline refused(std::string problem) {
  return {.wkt = {}, .problem = std::move(problem)};
}

// The shortest text that reads back as the same number
void append(std::string& text, double value) {
  std::array<char, 32> buffer{};
  const auto [end, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  text.append(buffer.data(), end);
}

bool isPosition(const rapidjson::Value& point) {
  if (!point.IsArray() || point.Size() < 2 || point.Size() > 3) {
    return false;
  }
  for (const auto& number : point.GetArray()) {
    if (!number.IsNumber()) {
      return false;
    }
  }
  return true;
}

} // namespace

Outline outlineFromGeoJson(const rapidjson::Value& geometry) {
  if (!geometry.IsObject()) {
    return refused("it must be a GeoJSON Polygon");
  }
  const auto type = geometry.FindMember("type");
  const auto rings = geometry.FindMember("coordinates");
  if (type == geometry.MemberEnd() || !type->value.IsString() ||
      std::string(type->value.GetString()) != "Polygon" || rings == geometry.MemberEnd() ||
      !rings->value.IsArray() || rings->value.Empty()) {
    return refused("it must be a GeoJSON Polygon");
  }

  std::size_t points = 0;
  std::string wkt = "POLYGON(";
  for (const auto& ring : rings->value.GetArray()) {
    if (!ring.IsArray() || ring.Size() < 4) {
      return refused("each ring needs at least 4 points, the last one equal to the first");
    }
    points += ring.Size();
    if (points > kMaxOutlinePoints) {
      return refused("it has more than " + std::to_string(kMaxOutlinePoints) + " points");
    }
    wkt += wkt.back() == '(' ? "(" : ",(";
    for (const auto& point : ring.GetArray()) {
      if (!isPosition(point)) {
        return refused("each point must be [longitude, latitude]");
      }
      const double longitude = point[0].GetDouble();
      const double latitude = point[1].GetDouble();
      if (!(std::abs(longitude) <= 180.0) || !(std::abs(latitude) <= 90.0)) {
        return refused("longitude goes from -180 to 180 and latitude from -90 to 90");
      }
      if (wkt.back() != '(') {
        wkt += ',';
      }
      append(wkt, longitude);
      wkt += ' ';
      append(wkt, latitude);
    }
    const auto& first = ring[0];
    const auto& last = ring[ring.Size() - 1];
    if (first[0].GetDouble() != last[0].GetDouble() || first[1].GetDouble() != last[1].GetDouble()) {
      return refused("it isn't closed: the last point of a ring must be equal to the first");
    }
    wkt += ')';
  }
  return {.wkt = wkt + ")", .problem = {}};
}

} // namespace rdws::geo

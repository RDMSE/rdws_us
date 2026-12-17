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

constexpr auto kNoPolygon = "it must be a GeoJSON Polygon or MultiPolygon";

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

// "((lng lat,...),(...))": the outer ring and then the holes. Counts the points, and returns
// what's wrong, or "".
std::string appendPolygon(std::string& wkt, std::size_t& points, const rapidjson::Value& rings) {
  if (!rings.IsArray() || rings.Empty()) {
    return kNoPolygon;
  }
  wkt += '(';
  for (const auto& ring : rings.GetArray()) {
    if (!ring.IsArray() || ring.Size() < 4) {
      return "each ring needs at least 4 points, the last one equal to the first";
    }
    points += ring.Size();
    if (points > kMaxOutlinePoints) {
      return "it has more than " + std::to_string(kMaxOutlinePoints) + " points";
    }
    wkt += wkt.back() == '(' ? "(" : ",(";
    for (const auto& point : ring.GetArray()) {
      if (!isPosition(point)) {
        return "each point must be [longitude, latitude]";
      }
      const double longitude = point[0].GetDouble();
      const double latitude = point[1].GetDouble();
      if (!(std::abs(longitude) <= 180.0) || !(std::abs(latitude) <= 90.0)) {
        return "longitude goes from -180 to 180 and latitude from -90 to 90";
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
      return "it isn't closed: the last point of a ring must be equal to the first";
    }
    wkt += ')';
  }
  wkt += ')';
  return {};
}

} // namespace

Outline outlineFromGeoJson(const rapidjson::Value& geometry) {
  if (!geometry.IsObject()) {
    return refused(kNoPolygon);
  }
  const auto type = geometry.FindMember("type");
  const auto coordinates = geometry.FindMember("coordinates");
  if (type == geometry.MemberEnd() || !type->value.IsString() ||
      coordinates == geometry.MemberEnd()) {
    return refused(kNoPolygon);
  }

  const std::string name = type->value.GetString();
  std::size_t points = 0;
  std::string wkt;
  std::string problem;
  if (name == "Polygon") {
    wkt = "POLYGON";
    problem = appendPolygon(wkt, points, coordinates->value);
  } else if (name == "MultiPolygon" && coordinates->value.IsArray() &&
             !coordinates->value.Empty()) {
    wkt = "MULTIPOLYGON(";
    for (const auto& polygon : coordinates->value.GetArray()) {
      if (wkt.back() != '(') {
        wkt += ',';
      }
      problem = appendPolygon(wkt, points, polygon);
      if (!problem.empty()) {
        break;
      }
    }
    wkt += ')';
  } else {
    problem = kNoPolygon;
  }
  return problem.empty() ? Outline{.wkt = std::move(wkt), .problem = {}}
                         : refused(std::move(problem));
}

std::string pointFromRequest(const rapidjson::Value& request) {
  const auto location = request.FindMember("location");
  if (location == request.MemberEnd() || !location->value.IsObject()) {
    return {};
  }
  const auto lat = location->value.FindMember("lat");
  const auto lng = location->value.FindMember("lng");
  if (lat == location->value.MemberEnd() || !lat->value.IsNumber() ||
      lng == location->value.MemberEnd() || !lng->value.IsNumber()) {
    return {};
  }
  return "POINT(" + std::to_string(lng->value.GetDouble()) + " " +
         std::to_string(lat->value.GetDouble()) + ")";
}

CreateInput readCreate(const rapidjson::Value& request) {
  CreateInput input;
  if (const auto geometry = request.FindMember("geometry"); geometry != request.MemberEnd()) {
    auto read = outlineFromGeoJson(geometry->value);
    if (!read.problem.empty()) {
      input.problem = "Invalid field: geometry: " + read.problem;
      return input;
    }
    input.outline = std::move(read.wkt);
  }
  if (const auto area = request.FindMember("area_ha");
      area != request.MemberEnd() && area->value.IsNumber()) {
    input.area = std::to_string(area->value.GetDouble());
  }
  return input;
}

UpdateInput readUpdate(const rapidjson::Value& request) {
  UpdateInput input;
  // A key that is there but null clears what it names
  if (const auto geometry = request.FindMember("geometry"); geometry != request.MemberEnd()) {
    if (geometry->value.IsNull()) {
      input.outline.emplace(std::nullopt);
    } else {
      auto read = outlineFromGeoJson(geometry->value);
      if (!read.problem.empty()) {
        input.problem = "Invalid field: geometry: " + read.problem;
        return input;
      }
      input.outline.emplace(std::move(read.wkt));
    }
  }
  if (const auto area = request.FindMember("area_ha"); area != request.MemberEnd()) {
    input.area.emplace(area->value.IsNumber()
                           ? std::optional(std::to_string(area->value.GetDouble()))
                           : std::nullopt);
  }
  return input;
}

} // namespace rdws::geo

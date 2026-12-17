// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "area.h"

#include <rapidjson/document.h>

#include <cstddef>
#include <string>

namespace rdws::geo {

// The most points an outline may have, holes included
inline constexpr std::size_t kMaxOutlinePoints = 5000;

struct Outline {
  std::string wkt;     // "POLYGON(...)" or "MULTIPOLYGON(...)"; empty when there's a problem
  std::string problem; // why it was refused, for the API's answer
};

// Reads a GeoJSON Polygon or MultiPolygon (RFC 7946): longitude first, the outer ring and then
// its holes. An altitude is dropped. Whether rings or parts cross is for PostGIS to say
// (IOutlineChecker).
[[nodiscard]] Outline outlineFromGeoJson(const rapidjson::Value& geometry);

// The "location" of a request, {"lat", "lng"}, as WKT; empty if it isn't there or isn't whole
[[nodiscard]] std::string pointFromRequest(const rapidjson::Value& request);

// The "geometry" and "area_ha" of a create (empty = not given) and of an update. The problem is
// the whole message for the API's answer.
struct CreateInput {
  std::string outline;
  std::string area;
  std::string problem;
};
struct UpdateInput {
  Change outline;
  Change area;
  std::string problem;
};
[[nodiscard]] CreateInput readCreate(const rapidjson::Value& request);
[[nodiscard]] UpdateInput readUpdate(const rapidjson::Value& request);

} // namespace rdws::geo

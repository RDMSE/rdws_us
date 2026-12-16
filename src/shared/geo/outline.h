// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <rapidjson/document.h>

#include <cstddef>
#include <string>

namespace rdws::geo {

// The most points an outline may have, holes included
inline constexpr std::size_t kMaxOutlinePoints = 5000;

struct Outline {
  std::string wkt;     // "POLYGON((lng lat,...),(...))"; empty when there's a problem
  std::string problem; // why it was refused, for the API's answer
};

// Reads a GeoJSON Polygon (RFC 7946): longitude first, the outer ring and then its holes. An
// altitude is dropped. Whether the rings cross is for PostGIS to say (FieldRepository).
[[nodiscard]] Outline outlineFromGeoJson(const rapidjson::Value& geometry);

} // namespace rdws::geo

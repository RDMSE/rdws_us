// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <optional>
#include <string>

// The area rules farms and fields share: with an outline, the area comes from it; without one,
// it can be typed.
namespace rdws::geo {

// A key of a PUT: absent = keep, an empty inner optional (null) = clear
using Change = std::optional<std::optional<std::string>>;

struct OutlineCheck {
  std::string problem; // empty when the outline is fine
  std::string area;    // hectares, measured on the ellipsoid
};

class IOutlineChecker {
public:
  virtual ~IOutlineChecker() = default;
  // Whether PostGIS takes the outline (WKT) for valid polygons, and its area. Writes nothing.
  [[nodiscard]] virtual OutlineCheck checkOutline(const std::string& wkt) = 0;
};

inline constexpr auto kAreaWithOutline =
    "Invalid field: area_ha is calculated from the outline (geometry) and can't be set with it";

// Both set the area when there's an outline, and return why the request is refused (400), or "".
// For a create: empty = not given.
[[nodiscard]] std::string areaFromOutline(IOutlineChecker& checker, const std::string& outline,
                                          std::string& area);
// For an update. An area alone is for the caller to check against the outline already stored.
[[nodiscard]] std::string areaFromOutline(IOutlineChecker& checker, const Change& outline,
                                          Change& area);

} // namespace rdws::geo

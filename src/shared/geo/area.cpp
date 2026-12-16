// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "area.h"

namespace rdws::geo {

namespace {

// What the area columns hold, as in the request schemas
constexpr double kMaxArea = 99999999.0;

} // namespace

std::string areaFromOutline(IOutlineChecker& checker, const std::string& outline,
                            std::string& area) {
  if (outline.empty()) {
    return {};
  }
  if (!area.empty()) {
    return kAreaWithOutline;
  }
  auto [problem, measured] = checker.checkOutline(outline);
  if (problem.empty() && std::stod(measured) > kMaxArea) {
    problem = "its area is too large";
  }
  if (!problem.empty()) {
    return "Invalid field: geometry: " + problem;
  }
  area = std::move(measured);
  return {};
}

std::string areaFromOutline(IOutlineChecker& checker, const Change& outline, Change& area) {
  if (!outline || !*outline) {
    return {};
  }
  if (area) {
    return kAreaWithOutline;
  }
  std::string measured;
  if (auto problem = areaFromOutline(checker, **outline, measured); !problem.empty()) {
    return problem;
  }
  area.emplace(std::move(measured));
  return {};
}

} // namespace rdws::geo

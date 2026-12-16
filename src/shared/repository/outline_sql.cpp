// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "outline_sql.h"

namespace rdws::geo {

OutlineCheck checkOutline(rdws::database::IDatabase& db, const std::string& wkt) {
  // An area only for valid polygons: ST_Area of one that crosses itself means nothing. When
  // each part is fine on its own, what's wrong is how they meet.
  auto rs = db.execQuery(
      "SELECT ST_IsValid(g) AS valid, ST_IsValidReason(g) AS reason, "
      "(SELECT bool_and(ST_IsValid(part.geom)) FROM ST_Dump(g) AS part) AS valid_parts, "
      "CASE WHEN ST_IsValid(g) THEN round((ST_Area(g::geography) / 10000)::numeric, 4)::text "
      "END AS area FROM (SELECT ST_GeomFromText($1, 4326) AS g) AS outline",
      {wkt});
  if (!rs->next()) {
    return {.problem = "it couldn't be checked", .area = {}};
  }
  if (!rs->getBool("valid")) {
    const std::string reason = rs->getString("reason");
    return {.problem = rs->getBool("valid_parts")
                           ? "its parts overlap or share an edge: " + reason
                           : reason,
            .area = {}};
  }
  return {.problem = {}, .area = rs->getString("area")};
}

void appendChanges(std::string& sql, std::vector<std::string>& params, const Change& outline,
                   const Change& area) {
  if (outline) {
    if (*outline) {
      params.push_back(**outline);
      sql += ", geometry=ST_GeomFromText($" + std::to_string(params.size()) + ", 4326)";
    } else {
      sql += ", geometry=NULL";
    }
  }
  if (area) {
    if (*area) {
      params.push_back(**area);
      sql += ", area=$" + std::to_string(params.size());
    } else {
      sql += ", area=NULL";
    }
  }
}

} // namespace rdws::geo

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../database/idatabase.h"
#include "../geo/area.h"

#include <string>
#include <vector>

// The SQL of the geometry and area columns, the same in farms and fields
namespace rdws::geo {

[[nodiscard]] OutlineCheck checkOutline(rdws::database::IDatabase& db, const std::string& wkt);

// Appends the columns that change to the SET of an UPDATE, and their values to params
void appendChanges(std::string& sql, std::vector<std::string>& params, const Change& outline,
                   const Change& area);

} // namespace rdws::geo

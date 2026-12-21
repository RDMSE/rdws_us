// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>
#include <vector>

namespace rdws::database {

// A Postgres array literal, "{a,b}", to bind as one parameter ($1::uuid[]). The values are not
// quoted: only for ids already checked to be UUIDs or numbers.
[[nodiscard]] inline std::string pgArray(const std::vector<std::string>& values) {
  std::string out = "{";
  for (std::size_t i = 0; i < values.size(); ++i) {
    out += (i == 0 ? "" : ",") + values[i];
  }
  return out + "}";
}

} // namespace rdws::database

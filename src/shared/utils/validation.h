// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace rdws::utils {

// IDs use BIGINT in the schema. Invalid values can trigger "invalid input syntax for
// type bigint" in Postgres, resulting in a 500 instead of a 400 that explains the
// invalid field/parameter.
inline bool isNumericId(const std::string& value) {
  if (value.empty()) {
    return false;
  }

  const bool allAsciiDigits =
      std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; });
  if (!allAsciiDigits) {
    return false;
  }

  constexpr std::string_view kMaxBigint = "9223372036854775807";
  const auto firstNonZero = value.find_first_not_of('0');
  const std::string_view normalized =
      (firstNonZero == std::string::npos) ? std::string_view{"0"} : std::string_view{value}.substr(firstNonZero);

  if (normalized.size() < kMaxBigint.size()) {
    return true;
  }
  if (normalized.size() > kMaxBigint.size()) {
    return false;
  }

  return normalized <= kMaxBigint;
}

// Public ids (Phase 13a) are UUIDs in the canonical 8-4-4-4-12 hex form, either case. Checked
// before the query for the same reason as isNumericId: "invalid input syntax for type uuid"
// would otherwise be a 500.
inline bool isUuid(std::string_view value) {
  constexpr size_t kLength = 36;
  if (value.size() != kLength) {
    return false;
  }
  for (size_t i = 0; i < kLength; ++i) {
    const char c = value[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') {
        return false;
      }
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

// A firmware build ID as stations declare it (fw_build) and firmware_images keeps it: 16 lowercase
// hex digits
inline bool isBuildId(std::string_view value) {
  return value.size() == 16 && std::all_of(value.begin(), value.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

// "YYYY-MM-DDTHH:MM:SSZ", each field in its range, so a timestamptz cast doesn't fail into a 500.
// A day past the month's end (Feb 30) still gets through.
inline bool isUtcSeconds(std::string_view value) {
  constexpr std::string_view kShape = "dddd-dd-ddTdd:dd:ddZ";
  if (value.size() != kShape.size()) {
    return false;
  }
  for (size_t i = 0; i < kShape.size(); ++i) {
    const bool ok = kShape[i] == 'd' ? (value[i] >= '0' && value[i] <= '9') : value[i] == kShape[i];
    if (!ok) {
      return false;
    }
  }
  const auto field = [&](size_t at) { return (value[at] - '0') * 10 + (value[at + 1] - '0'); };
  const int month = field(5);
  const int day = field(8);
  return month >= 1 && month <= 12 && day >= 1 && day <= 31 && field(11) < 24 && field(14) < 60 &&
         field(17) < 60;
}

} // namespace rdws::utils

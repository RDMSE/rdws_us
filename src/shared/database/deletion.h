// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "idatabase.h"

#include <cstdint>
#include <optional>
#include <string>

namespace rdws::database {

// What a delete takes with it: every table below cascades (farm → fields → devices → sensors →
// readings, telemetry, credentials, config, firmware). Only the levels below the entity count.
enum class DeletionScope { Farm, Field, Device, Sensor };

struct DeletionCounts {
  std::int64_t fields = 0;
  std::int64_t devices = 0;
  std::int64_t sensors = 0;
  std::int64_t readings = 0;
  std::int64_t telemetry = 0;
};

struct DeletionResult {
  DeletionCounts counts;
  bool deleted = false;
};

// Counts what deleting the entity with this public id takes, and deletes it unless `preview`. In
// one transaction, with the entity and the devices and sensors below it locked, so no reading
// arrives between the count and the delete: the counts are what went. nullopt when there is no
// such entity. Throws DatabaseError like any query.
[[nodiscard]] std::optional<DeletionResult> deleteWithPreview(IDatabase& db, DeletionScope scope,
                                                              const std::string& publicId,
                                                              bool preview);

// `preview` from a request's query string: absent or "true" previews, "false" deletes. nullopt
// for anything else: nothing is deleted by a typo.
[[nodiscard]] std::optional<bool> parsePreview(const std::string& value);

} // namespace rdws::database

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../database/idatabase.h"

#include <optional>
#include <string>
#include <vector>

namespace rdws::sensor_reading {

struct SensorReading {
  std::string id;
  std::string sensorId;
  std::string timestamp;
  std::string value;
  std::string createdAt;
};

// The valid readings of one time bucket. avg/min/max keep the column's six decimals, as text,
// like SensorReading::value
struct ReadingBucket {
  std::string start;
  std::string avg;
  std::string min;
  std::string max;
  int count = 0;
};

class ISensorReadingRepository {
public:
  virtual ~ISensorReadingRepository() = default;

  // A sensor's readings, newest first, at most `limit` of them: with `from` and/or `to` (each
  // optional, both inclusive), the most recent ones inside that range
  [[nodiscard]] virtual std::vector<SensorReading> findBySensorId(const std::string& sensorId,
                                                                  const std::string& from,
                                                                  const std::string& to,
                                                                  int limit) = 0;

  // The same range (both bounds given, both inclusive) aggregated in buckets of `bucketSeconds`
  // counted from 1970-01-01T00:00Z, newest first. Readings flagged out of range are left out,
  // and a bucket with no other reading isn't returned.
  [[nodiscard]] virtual std::vector<ReadingBucket>
  aggregateBySensorId(const std::string& sensorId, const std::string& from, const std::string& to,
                      int bucketSeconds) = 0;

  // A reading only under its own sensor (both internal ids): a reading id is sequential, so
  // looking it up by id alone would let any sensor's path reach any reading
  [[nodiscard]] virtual std::optional<SensorReading>
  findInSensor(const std::string& sensorId, const std::string& id) = 0;

  // Idempotent: relies on the UNIQUE(sensor_id, timestamp) constraint (V8 migration) —
  // a redelivered queue message (ReadingWriterService) no-ops instead of duplicating the row.
  // Returns true when the row was inserted and false when a reading with that sensor and
  // timestamp was already there (a duplicate); a failure throws DatabaseError. `flags` is the
  // SenML fl_ bitmask (V10).
  [[nodiscard]] virtual bool insert(const std::string& sensorId, const std::string& timestamp,
                                    const std::string& value, int flags = 0) = 0;
};

class SensorReadingRepository : public ISensorReadingRepository {
public:
  explicit SensorReadingRepository(rdws::database::IDatabase& db) : db_(db) {}

  [[nodiscard]] std::vector<SensorReading> findBySensorId(const std::string& sensorId,
                                                          const std::string& from,
                                                          const std::string& to,
                                                          int limit) override;

  [[nodiscard]] std::vector<ReadingBucket> aggregateBySensorId(const std::string& sensorId,
                                                               const std::string& from,
                                                               const std::string& to,
                                                               int bucketSeconds) override;

  [[nodiscard]] std::optional<SensorReading> findInSensor(const std::string& sensorId,
                                                          const std::string& id) override;
  [[nodiscard]] bool insert(const std::string& sensorId, const std::string& timestamp,
                            const std::string& value, int flags = 0) override;

private:
  rdws::database::IDatabase& db_;

  [[nodiscard]] static SensorReading readingFromRow(rdws::database::IResultSet& rs);
};

} // namespace rdws::sensor_reading

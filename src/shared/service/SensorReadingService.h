// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include "../repository/SensorReadingRepository.h"
#include "../types/service_result.h"
#include "client/ISensorValidator.h"

namespace rdws::sensor_reading {

// Readings a list returns when the request names no `limit`, and the most it may ask for
inline constexpr int kDefaultReadingLimit = 1000;
inline constexpr int kMaxReadingLimit = 10000;
// The most buckets an aggregated range may span, with or without readings in them
inline constexpr int kMaxReadingBuckets = 10000;

// The API addresses a sensor by its public id; sensor_readings is keyed by the internal one,
// which sensor_service resolves (sensor.ref). An unknown sensor is a 404, not an empty list.
class SensorReadingService {
public:
  SensorReadingService(ISensorReadingRepository& repo,
                       rdws::sensor::ISensorValidator& sensorValidator)
      : repo_(repo), sensorValidator_(sensorValidator) {}

  // Newest first, at most `limit` readings (the query parameter as given; empty means the
  // default): 400 when it isn't a whole number from 1 to kMaxReadingLimit
  [[nodiscard]] rdws::types::ServiceResult<std::vector<SensorReading>>
  findBySensor(const std::string& sensorPublicId, const std::string& from = {},
               const std::string& to = {}, const std::string& limit = {});
  // The range aggregated by `bucket` (5m, 15m, 1h or 6h), newest first. All of it or a 400, never
  // a part: for an unknown bucket, a bound missing or not in UTC ("2026-12-01T00:00:00Z"), a
  // range back to front or of more than kMaxReadingBuckets
  [[nodiscard]] rdws::types::ServiceResult<std::vector<ReadingBucket>>
  aggregateBySensor(const std::string& sensorPublicId, const std::string& from,
                    const std::string& to, const std::string& bucket);
  // 404 when the sensor doesn't exist or the reading isn't one of its readings
  [[nodiscard]] rdws::types::ServiceResult<SensorReading>
  findInSensor(const std::string& sensorPublicId, const std::string& readingId);

private:
  ISensorReadingRepository& repo_;
  rdws::sensor::ISensorValidator& sensorValidator_;

  // The sensor's internal id, or the API error
  [[nodiscard]] rdws::sensor::SensorValidation resolveSensor(const std::string& sensorPublicId);
};

} // namespace rdws::sensor_reading

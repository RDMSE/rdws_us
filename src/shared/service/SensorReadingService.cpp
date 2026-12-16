// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "SensorReadingService.h"

#include "../senml/conversion.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>

namespace rdws::sensor_reading {

using rdws::types::ServiceResult;

namespace {

// Digits only: from_chars takes no sign or spaces, and the whole text must be the number
std::optional<int> parseLimit(const std::string& text) {
  if (text.empty()) {
    return kDefaultReadingLimit;
  }
  int value = 0;
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (ec != std::errc{} || end != text.data() + text.size() || value < 1 ||
      value > kMaxReadingLimit) {
    return std::nullopt;
  }
  return value;
}

std::optional<int> bucketSeconds(const std::string& bucket) {
  if (bucket == "5m") {
    return 5 * 60;
  }
  if (bucket == "15m") {
    return 15 * 60;
  }
  if (bucket == "1h") {
    return 60 * 60;
  }
  if (bucket == "6h") {
    return 6 * 60 * 60;
  }
  return std::nullopt;
}

// Epoch seconds of a real UTC instant from 1970 on. fromIso8601 alone takes a 30th of February,
// and text after the Z; Postgres would refuse both, as a 500.
std::optional<double> parseInstant(const std::string& text) {
  constexpr size_t kToTheSecond = 19; // "2026-12-01T00:00:00"
  if (text.size() <= kToTheSecond || text.size() > kToTheSecond + 8 || // ".123456Z"
      text.find('Z') != text.size() - 1 ||
      !std::all_of(text.begin(), text.end(),
                   [](char c) { return (c >= '0' && c <= '9') || c == '-' || c == 'T' ||
                                       c == ':' || c == '.' || c == 'Z'; })) {
    return std::nullopt;
  }
  const auto epoch = rdws::senml::fromIso8601(text);
  if (!epoch || *epoch < 0 ||
      rdws::senml::toIso8601(std::floor(*epoch)).compare(0, kToTheSecond, text, 0, kToTheSecond) !=
          0) {
    return std::nullopt;
  }
  return epoch;
}

} // namespace

rdws::sensor::SensorValidation
SensorReadingService::resolveSensor(const std::string& sensorPublicId) {
  auto validation = sensorValidator_.resolve(sensorPublicId);
  if (!validation.found) {
    validation.errorMessage = validation.statusCode == 404
                                  ? "Sensor not found for id " + sensorPublicId
                                  : "Sensor validation failed for id " + sensorPublicId + ": " +
                                        validation.errorMessage;
  }
  return validation;
}

ServiceResult<std::vector<SensorReading>>
SensorReadingService::findBySensor(const std::string& sensorPublicId, const std::string& from,
                                   const std::string& to, const std::string& limit) {
  const auto rows = parseLimit(limit);
  if (!rows) {
    return ServiceResult<std::vector<SensorReading>>::error(
        "Invalid query parameter: limit must be a whole number from 1 to " +
            std::to_string(kMaxReadingLimit),
        400);
  }
  const auto sensor = resolveSensor(sensorPublicId);
  if (!sensor.found) {
    return ServiceResult<std::vector<SensorReading>>::error(sensor.errorMessage,
                                                            sensor.statusCode);
  }
  return ServiceResult<std::vector<SensorReading>>::success(
      repo_.findBySensorId(sensor.id, from, to, *rows));
}

ServiceResult<std::vector<ReadingBucket>>
SensorReadingService::aggregateBySensor(const std::string& sensorPublicId, const std::string& from,
                                        const std::string& to, const std::string& bucket) {
  using Result = ServiceResult<std::vector<ReadingBucket>>;
  const auto seconds = bucketSeconds(bucket);
  if (!seconds) {
    return Result::error("Invalid query parameter: bucket must be 5m, 15m, 1h or 6h", 400);
  }
  const auto first = parseInstant(from);
  const auto last = parseInstant(to);
  if (!first || !last) {
    return Result::error(std::string("Invalid query parameter: with bucket, ") +
                             (first ? "to" : "from") +
                             " is required, in UTC, such as 2026-12-01T00:00:00Z",
                         400);
  }
  if (*first > *last) {
    return Result::error("Invalid query parameter: from must not be after to", 400);
  }
  const double buckets = std::floor(*last / *seconds) - std::floor(*first / *seconds) + 1;
  if (buckets > kMaxReadingBuckets) {
    return Result::error("Range too long: more than " + std::to_string(kMaxReadingBuckets) +
                             " buckets of " + bucket + "; use a larger bucket or a shorter range",
                         400);
  }
  const auto sensor = resolveSensor(sensorPublicId);
  if (!sensor.found) {
    return Result::error(sensor.errorMessage, sensor.statusCode);
  }
  return Result::success(repo_.aggregateBySensorId(sensor.id, from, to, *seconds));
}

ServiceResult<SensorReading> SensorReadingService::findInSensor(const std::string& sensorPublicId,
                                                                const std::string& readingId) {
  const auto sensor = resolveSensor(sensorPublicId);
  if (!sensor.found) {
    return ServiceResult<SensorReading>::error(sensor.errorMessage, sensor.statusCode);
  }
  auto reading = repo_.findInSensor(sensor.id, readingId);
  if (!reading) {
    return ServiceResult<SensorReading>::error("Reading not found", 404);
  }
  return ServiceResult<SensorReading>::success(std::move(*reading));
}

} // namespace rdws::sensor_reading

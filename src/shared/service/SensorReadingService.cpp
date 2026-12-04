// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "SensorReadingService.h"

#include <charconv>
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

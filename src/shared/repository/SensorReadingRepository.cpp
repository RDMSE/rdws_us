// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "SensorReadingRepository.h"

#include "../senml/sensor_limits.h"

namespace rdws::sensor_reading {

SensorReading SensorReadingRepository::readingFromRow(rdws::database::IResultSet& rs) {
  SensorReading r;
  r.id = rs.getString("id");
  r.sensorId = rs.getString("sensor_id");
  r.timestamp = rs.getString("timestamp");
  r.value = rs.getString("value");
  r.createdAt = rs.getString("created_at");
  return r;
}

std::vector<SensorReading> SensorReadingRepository::findBySensorId(const std::string& sensorId,
                                                                   const std::string& from,
                                                                   const std::string& to,
                                                                   int limit) {
  std::string query = "SELECT id, sensor_id, timestamp, value::text AS value, created_at "
                      "FROM sensor_readings WHERE sensor_id = $1";
  std::vector<std::string> params = {sensorId};

  if (!from.empty()) {
    params.push_back(from);
    query += " AND timestamp >= $" + std::to_string(params.size());
  }
  if (!to.empty()) {
    params.push_back(to);
    query += " AND timestamp <= $" + std::to_string(params.size());
  }
  params.push_back(std::to_string(limit));
  query += " ORDER BY timestamp DESC LIMIT $" + std::to_string(params.size());

  const auto rs = db_.execQuery(query, params);

  std::vector<SensorReading> readings;
  while (rs->next()) {
    readings.push_back(readingFromRow(*rs));
  }
  return readings;
}

std::vector<ReadingBucket>
SensorReadingRepository::aggregateBySensorId(const std::string& sensorId, const std::string& from,
                                             const std::string& to, int bucketSeconds) {
  const auto rs = db_.execQuery(
      "SELECT date_bin($4::interval, timestamp, 'epoch'::timestamptz) AS start, "
      "round(avg(value), 6)::text AS avg, min(value)::text AS min, max(value)::text AS max, "
      "count(*) AS count "
      "FROM sensor_readings "
      "WHERE sensor_id = $1 AND timestamp >= $2 AND timestamp <= $3 AND flags & $5::int = 0 "
      "GROUP BY 1 ORDER BY 1 DESC",
      {sensorId, from, to, std::to_string(bucketSeconds) + " seconds",
       std::to_string(rdws::senml::kFlagOutOfRange)});

  std::vector<ReadingBucket> buckets;
  while (rs->next()) {
    buckets.push_back({.start = rs->getString("start"),
                       .avg = rs->getString("avg"),
                       .min = rs->getString("min"),
                       .max = rs->getString("max"),
                       .count = rs->getInt("count")});
  }
  return buckets;
}

std::optional<SensorReading> SensorReadingRepository::findInSensor(const std::string& sensorId,
                                                                  const std::string& id) {
  auto rs = db_.execQuery("SELECT id, sensor_id, timestamp, value::text AS value, created_at "
                          "FROM sensor_readings WHERE id = $1 AND sensor_id = $2",
                          {id, sensorId});
  if (!rs->next()) {
    return std::nullopt;
  }
  return readingFromRow(*rs);
}

bool SensorReadingRepository::insert(const std::string& sensorId, const std::string& timestamp,
                                     const std::string& value, int flags) {
  const std::string query =
      "INSERT INTO sensor_readings (sensor_id, timestamp, value, flags) VALUES ($1, $2, $3, $4) "
      "ON CONFLICT (sensor_id, timestamp) DO NOTHING RETURNING 1";
  const std::vector<std::string> params = {sensorId, timestamp, value, std::to_string(flags)};
  // RETURNING gives a row only when the insert happened, none when ON CONFLICT dropped it
  const auto rows = db_.execQuery(query, params);
  return rows && rows->next();
}

} // namespace rdws::sensor_reading

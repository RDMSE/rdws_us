// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "DeviceRepository.h"

#include "../database/pg_array.h"

namespace rdws::device {

static constexpr auto kSelectCols =
    "SELECT id, public_id, field_id, field_public_id, name, type, status, installation_date, "
    "ST_AsText(location) AS location, location_manual, elevation_m, "
    "elevation_source::text AS elevation_source, "
    "is_simulated, created_at, updated_at, updated_by, "
    "liveness.last_seen, liveness.expected_interval_s, liveness.silent, "
    "EXISTS (SELECT 1 FROM device_credentials credential "
    "WHERE credential.device_id = devices.id AND credential.status = 'active') AS has_active_key "
    "FROM devices JOIN device_liveness liveness ON liveness.device_id = devices.id";

Device DeviceRepository::deviceFromRow(rdws::database::IResultSet& rs) {
  Device d;
  d.id = rs.getString("id");
  d.publicId = rs.getString("public_id");
  d.fieldId = rs.getString("field_id");
  d.fieldPublicId = rs.getString("field_public_id");
  if (!rs.isNull("name")) {
    d.name = rs.getString("name");
  }
  d.type = rs.getString("type");
  d.status = rs.getString("status");
  d.installationDate = rs.isNull("installation_date") ? "" : rs.getString("installation_date");
  d.location = rs.isNull("location") ? "" : rs.getString("location");
  d.locationManual = rs.getBool("location_manual");
  if (!rs.isNull("elevation_m")) {
    d.elevationM = rs.getDouble("elevation_m");
    d.elevationSource = rs.getString("elevation_source");
  }
  d.isSimulated = rs.getBool("is_simulated");
  d.createdAt = rs.getString("created_at");
  d.updatedAt = rs.isNull("updated_at") ? "" : rs.getString("updated_at");
  d.updatedBy = rs.isNull("updated_by") ? "" : rs.getString("updated_by");
  if (!rs.isNull("last_seen")) {
    d.lastSeen = rs.getString("last_seen");
  }
  d.expectedIntervalS = rs.getDouble("expected_interval_s");
  d.silent = rs.getBool("silent");
  d.hasActiveKey = rs.getBool("has_active_key");
  return d;
}

std::vector<Device> DeviceRepository::findInFields(const std::vector<std::string>& fieldPublicIds) {
  std::vector<Device> out;
  if (fieldPublicIds.empty()) {
    return out;
  }
  auto rs = db_.execQuery(std::string(kSelectCols) + " WHERE field_public_id = ANY($1::uuid[]) ORDER BY id",
                          {rdws::database::pgArray(fieldPublicIds)});
  while (rs->next()) {
    out.push_back(deviceFromRow(*rs));
  }
  return out;
}

std::vector<Device> DeviceRepository::findAll(const std::string& fieldPublicId) {
  std::string query = std::string(kSelectCols);
  std::vector<std::string> params = {};

  std::unique_ptr<rdws::database::IResultSet> rs;
  if (fieldPublicId.empty()) {
    query += " ORDER BY id";
  } else {
    query += " WHERE field_public_id = $1 ORDER BY id";
    params = {fieldPublicId};
  }
  rs = db_.execQuery(query, params);
  std::vector<Device> devices;
  while (rs->next()) {
    devices.push_back(deviceFromRow(*rs));
  }
  return devices;
}

std::optional<Device> DeviceRepository::findOne(const std::string& column,
                                                const std::string& value) {
  auto rs = db_.execQuery(std::string(kSelectCols) + " WHERE " + column + " = $1", {value});
  if (!rs->next()) {
    return std::nullopt;
  }
  return deviceFromRow(*rs);
}

std::optional<Device> DeviceRepository::findById(const std::string& id) {
  return findOne("id", id);
}

std::optional<Device> DeviceRepository::findByPublicId(const std::string& publicId) {
  return findOne("public_id", publicId);
}

DeviceIds DeviceRepository::create(const DeviceCreate& data) {
  const std::string deviceStatus = data.status.empty() ? "active" : data.status;
  const bool hasInstallationDate = !data.installationDate.empty();

  std::vector<std::string> columns = {"field_id", "field_public_id", "type", "status",
                                      "is_simulated", "updated_by"};
  std::vector<std::string> params = {data.fieldId, data.fieldPublicId, data.type, deviceStatus,
                                     data.isSimulated ? "true" : "false", data.updatedBy};
  std::vector<std::string> placeholders = {"$1", "$2", "$3", "$4", "$5", "$6"};

  if (hasInstallationDate) {
    columns.emplace_back("installation_date");
    params.push_back(data.installationDate);
    placeholders.push_back("$" + std::to_string(params.size()));
  }

  if (data.name) {
    columns.emplace_back("name");
    params.push_back(*data.name);
    placeholders.push_back("$" + std::to_string(params.size()));
  }

  if (!data.locationWkt.empty()) {
    columns.emplace_back("location");
    params.push_back(data.locationWkt);
    placeholders.push_back("ST_GeomFromText($" + std::to_string(params.size()) + ", 4326)");
    columns.emplace_back("location_manual");
    placeholders.emplace_back("true");
  }

  std::string query = "INSERT INTO devices (";
  for (size_t i = 0; i < columns.size(); ++i) {
    query += (i > 0 ? ", " : "") + columns[i];
  }
  query += ") VALUES (";
  for (size_t i = 0; i < placeholders.size(); ++i) {
    query += (i > 0 ? ", " : "") + placeholders[i];
  }
  query += ") RETURNING id, public_id";

  auto rs = db_.execQuery(query, params);
  if (!rs->next()) {
    return {};
  }
  return {.id = rs->getString("id"), .publicId = rs->getString("public_id")};
}

bool DeviceRepository::update(const std::string& publicId, const DeviceUpdate& data) {
  std::vector<std::string> params = {data.type, data.status, data.updatedBy};
  std::string query = "UPDATE devices SET type=$1, status=$2, updated_at=now(), updated_by=$3";
  if (data.elevationM) {
    if (*data.elevationM) {
      params.push_back(std::to_string(**data.elevationM));
      query += ", elevation_m=$" + std::to_string(params.size()) +
               ", elevation_source='manual'";
    } else {
      query += ", elevation_m=NULL, elevation_source=NULL";
    }
  }
  if (data.name) {
    if (*data.name) {
      params.push_back(**data.name);
      query += ", name=$" + std::to_string(params.size());
    } else {
      query += ", name=NULL";
    }
  }
  if (data.location) {
    if (*data.location) {
      params.push_back(**data.location);
      query += ", location=ST_GeomFromText($" + std::to_string(params.size()) +
               ", 4326), location_manual=true";
    } else {
      query += ", location=NULL, location_manual=false";
    }
  }
  params.push_back(publicId);
  query += " WHERE public_id=$" + std::to_string(params.size()) + " RETURNING id";
  // execCommand can't tell "no such device" from success; RETURNING can
  auto rs = db_.execQuery(query, params);
  return rs->next();
}

bool DeviceRepository::updateLocation(const std::string& id, const std::string& locationWkt) {
  const std::string query = "UPDATE devices SET location=ST_SetSRID(ST_GeomFromText($1),4326), "
                            "location_manual=false, updated_at=now() "
                            "WHERE id=$2 AND NOT (location_manual AND location IS NOT NULL) "
                            "RETURNING id";
  const std::vector<std::string> params = {locationWkt, id};
  auto rs = db_.execQuery(query, params);
  return rs->next();
}

bool DeviceRepository::remove(const std::string& publicId) {
  auto rs = db_.execQuery("DELETE FROM devices WHERE public_id = $1 RETURNING id", {publicId});
  return rs->next();
}

std::vector<SimulatedSensor>
DeviceRepository::findSimulatedSensorsByDeviceId(const std::string& deviceId) {
  const std::string query =
      "SELECT d.id AS device_id, s.id AS sensor_id, s.type AS sensor_type, s.unit "
      "FROM devices d JOIN sensors s ON s.device_id = d.id "
      "WHERE d.id = $1 AND d.is_simulated = true ORDER BY s.id";
  const std::vector<std::string> params = {deviceId};

  auto rs = db_.execQuery(query, params);
  std::vector<SimulatedSensor> sensors;
  while (rs->next()) {
    sensors.push_back(SimulatedSensor{
        .deviceId = rs->getString("device_id"),
        .sensorId = rs->getString("sensor_id"),
        .sensorType = rs->getString("sensor_type"),
        .unit = rs->getString("unit"),
    });
  }
  return sensors;
}

} // namespace rdws::device

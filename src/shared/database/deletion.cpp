// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "deletion.h"

#include <string_view>

namespace rdws::database {

namespace {

// The entity's table, and the ids below it as subqueries of $1 (the entity's internal id)
struct Shape {
  std::string_view table;
  std::string_view fields;  // empty: not below this entity
  std::string_view devices;
  std::string_view sensors;
};

Shape shapeOf(DeletionScope scope) {
  switch (scope) {
  case DeletionScope::Farm:
    return {"farms", "SELECT id FROM fields WHERE farm_id = $1",
            "SELECT id FROM devices WHERE field_id IN (SELECT id FROM fields WHERE farm_id = $1)",
            "SELECT id FROM sensors WHERE device_id IN (SELECT id FROM devices WHERE field_id IN "
            "(SELECT id FROM fields WHERE farm_id = $1))"};
  case DeletionScope::Field:
    return {"fields", "", "SELECT id FROM devices WHERE field_id = $1",
            "SELECT id FROM sensors WHERE device_id IN (SELECT id FROM devices WHERE field_id = "
            "$1)"};
  case DeletionScope::Device:
    return {"devices", "", "SELECT $1::bigint AS id",
            "SELECT id FROM sensors WHERE device_id = $1"};
  case DeletionScope::Sensor:
  default:
    return {"sensors", "", "", "SELECT $1::bigint AS id"};
  }
}

std::int64_t count(IDatabase& db, const std::string& sql, const std::string& id) {
  auto rs = db.execQuery("SELECT count(*) AS n FROM (" + sql + ") x", {id});
  return rs->next() ? std::stoll(rs->getString("n")) : 0;
}

// Rolls back unless committed: an exception leaves nothing half done
struct Transaction {
  IDatabase& db;
  bool open = true;
  explicit Transaction(IDatabase& d) : db(d) { db.beginTransaction(); }
  Transaction(const Transaction&) = delete;
  Transaction& operator=(const Transaction&) = delete;
  ~Transaction() {
    if (open) {
      try {
        db.rollbackTransaction();
      } catch (...) { // NOLINT(bugprone-empty-catch): a destructor must not throw
      }
    }
  }
  void commit() {
    db.commitTransaction();
    open = false;
  }
  void rollback() {
    db.rollbackTransaction();
    open = false;
  }
};

} // namespace

std::optional<DeletionResult> deleteWithPreview(IDatabase& db, DeletionScope scope,
                                                const std::string& publicId, bool preview) {
  const Shape s = shapeOf(scope);
  const std::string table(s.table);
  Transaction tx(db);

  auto entity =
      db.execQuery("SELECT id FROM " + table + " WHERE public_id = $1 FOR UPDATE", {publicId});
  if (!entity->next()) {
    return std::nullopt;
  }
  const std::string id = entity->getString("id");

  // A reading or a telemetry row needs a key share on its sensor or device: these locks keep new
  // ones out until the transaction ends
  if (!s.devices.empty()) {
    (void)db.execQuery("SELECT id FROM devices WHERE id IN (" + std::string(s.devices) +
                           ") FOR UPDATE",
                       {id});
  }
  (void)db.execQuery(
      "SELECT id FROM sensors WHERE id IN (" + std::string(s.sensors) + ") FOR UPDATE", {id});

  DeletionResult result;
  auto& c = result.counts;
  if (!s.fields.empty()) {
    c.fields = count(db, std::string(s.fields), id);
  }
  if (!s.devices.empty() && scope != DeletionScope::Device) {
    c.devices = count(db, std::string(s.devices), id);
  }
  if (scope != DeletionScope::Sensor) {
    c.sensors = count(db, std::string(s.sensors), id);
  }
  c.readings = count(db,
                     "SELECT 1 FROM sensor_readings WHERE sensor_id IN (" + std::string(s.sensors) +
                         ")",
                     id);
  if (!s.devices.empty()) {
    c.telemetry = count(db,
                        "SELECT 1 FROM device_telemetry WHERE device_id IN (" +
                            std::string(s.devices) + ")",
                        id);
  }

  if (preview) {
    tx.rollback();
    return result;
  }
  (void)db.execQuery("DELETE FROM " + table + " WHERE id = $1::bigint RETURNING id", {id});
  tx.commit();
  result.deleted = true;
  return result;
}

std::optional<bool> parsePreview(const std::string& value) {
  if (value.empty() || value == "true") {
    return true;
  }
  if (value == "false") {
    return false;
  }
  return std::nullopt;
}

} // namespace rdws::database

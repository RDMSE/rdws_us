// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

// The SQL the readings list sends: which bounds, in which parameter, and the LIMIT. The rows
// themselves come from Postgres, which these tests don't have.

#include "repository/SensorReadingRepository.h"

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using rdws::database::IDatabase;
using rdws::database::IResultSet;
using rdws::sensor_reading::SensorReadingRepository;

namespace {

class EmptyResult : public IResultSet {
public:
  bool next() override { return false; }
  bool previous() override { return false; }
  void reset() override {}
  std::string getString(const std::string&) override { throw std::logic_error("no row"); }
  int getInt(const std::string&) override { throw std::logic_error("no row"); }
  double getDouble(const std::string&) override { throw std::logic_error("no row"); }
  bool getBool(const std::string&) override { throw std::logic_error("no row"); }
  bool isNull(const std::string&) override { throw std::logic_error("no row"); }
  size_t getColumnCount() override { return 0; }
  std::vector<std::string> getColumnNames() const override { return {}; }
  size_t getRowCount() override { return 0; }
};

// Keeps the last query and its parameters
class RecordingDatabase : public IDatabase {
public:
  std::string query;
  std::vector<std::string> params;

  std::unique_ptr<IResultSet> execQuery(const std::string& q,
                                        const std::vector<std::string>& p) override {
    query = q;
    params = p;
    return std::make_unique<EmptyResult>();
  }
  bool execCommand(const std::string&, const std::vector<std::string>&) override { return true; }
  bool execBatch(const std::vector<std::string>&,
                 const std::vector<std::vector<std::string>>&) override {
    return true;
  }
  void beginTransaction() override {}
  void commitTransaction() override {}
  void rollbackTransaction() override {}
  bool isConnected() override { return true; }
  void connect() override {}
  void disconnect() override {}
  std::string getLastError() override { return {}; }
};

bool has(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

struct Fixture {
  RecordingDatabase db;
  SensorReadingRepository repo{db};
};

} // namespace

TEST(SensorReadingRepository, NoBounds_TheLatestUpToTheLimit) {
  Fixture f;
  (void)f.repo.findBySensorId("31", "", "", 1000);
  EXPECT_FALSE(has(f.db.query, "timestamp >="));
  EXPECT_FALSE(has(f.db.query, "timestamp <="));
  EXPECT_TRUE(has(f.db.query, "ORDER BY timestamp DESC LIMIT $2"));
  EXPECT_EQ(f.db.params, (std::vector<std::string>{"31", "1000"}));
}

TEST(SensorReadingRepository, FromOnly_IsALowerBoundWithTheLimit) {
  Fixture f;
  (void)f.repo.findBySensorId("31", "2026-11-01T00:00:00Z", "", 500);
  EXPECT_TRUE(has(f.db.query, "AND timestamp >= $2"));
  EXPECT_FALSE(has(f.db.query, "timestamp <="));
  EXPECT_TRUE(has(f.db.query, "ORDER BY timestamp DESC LIMIT $3"));
  EXPECT_EQ(f.db.params, (std::vector<std::string>{"31", "2026-11-01T00:00:00Z", "500"}));
}

TEST(SensorReadingRepository, ToOnly_IsAnUpperBound) {
  // Before, `to` alone fell into the no-bounds query and was ignored
  Fixture f;
  (void)f.repo.findBySensorId("31", "", "2026-12-01T00:00:00Z", 1000);
  EXPECT_FALSE(has(f.db.query, "timestamp >="));
  EXPECT_TRUE(has(f.db.query, "AND timestamp <= $2"));
  EXPECT_TRUE(has(f.db.query, "ORDER BY timestamp DESC LIMIT $3"));
  EXPECT_EQ(f.db.params, (std::vector<std::string>{"31", "2026-12-01T00:00:00Z", "1000"}));
}

TEST(SensorReadingRepository, BothBounds_AreInclusiveWithTheLimit) {
  Fixture f;
  (void)f.repo.findBySensorId("31", "2026-11-01T00:00:00Z", "2026-12-01T00:00:00Z", 10000);
  EXPECT_TRUE(has(f.db.query, "AND timestamp >= $2 AND timestamp <= $3"));
  EXPECT_TRUE(has(f.db.query, "ORDER BY timestamp DESC LIMIT $4"));
  EXPECT_EQ(f.db.params, (std::vector<std::string>{"31", "2026-11-01T00:00:00Z",
                                                   "2026-12-01T00:00:00Z", "10000"}));
}

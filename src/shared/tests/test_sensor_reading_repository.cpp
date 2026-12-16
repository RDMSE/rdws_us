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

// One row with no columns: what `RETURNING 1` gives back for an insert that happened
class OneRowResult : public EmptyResult {
public:
  bool next() override { return !consumed_ && (consumed_ = true); }
  size_t getRowCount() override { return 1; }

private:
  bool consumed_ = false;
};

// Keeps the last query and its parameters; answers with one row when rowsToReturn is 1
class RecordingDatabase : public IDatabase {
public:
  std::string query;
  std::vector<std::string> params;
  int rowsToReturn = 0;

  std::unique_ptr<IResultSet> execQuery(const std::string& q,
                                        const std::vector<std::string>& p) override {
    query = q;
    params = p;
    if (rowsToReturn == 1) {
      return std::make_unique<OneRowResult>();
    }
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

TEST(SensorReadingRepository, Aggregate_BinsTheRangeWithoutOutOfRangeReadings) {
  Fixture f;
  EXPECT_TRUE(
      f.repo.aggregateBySensorId("31", "2026-11-01T00:00:00Z", "2026-12-01T00:00:00Z", 3600)
          .empty());
  EXPECT_TRUE(has(f.db.query, "date_bin($4::interval, timestamp, 'epoch'::timestamptz)"));
  EXPECT_TRUE(has(f.db.query, "timestamp >= $2 AND timestamp <= $3 AND flags & $5::int = 0"));
  EXPECT_TRUE(has(f.db.query, "GROUP BY 1 ORDER BY 1 DESC"));
  EXPECT_EQ(f.db.params, (std::vector<std::string>{"31", "2026-11-01T00:00:00Z",
                                                   "2026-12-01T00:00:00Z", "3600 seconds",
                                                   "16384"}));
}

// insert: true when the row went in, false when ON CONFLICT dropped it as a duplicate

TEST(SensorReadingRepository, Insert_ARowReturnedMeansInserted) {
  Fixture f;
  f.db.rowsToReturn = 1;
  EXPECT_TRUE(f.repo.insert("31", "2026-12-14T10:00:00Z", "21.5", 0));
  EXPECT_TRUE(has(f.db.query, "ON CONFLICT (sensor_id, timestamp) DO NOTHING RETURNING 1"));
  EXPECT_EQ(f.db.params, (std::vector<std::string>{"31", "2026-12-14T10:00:00Z", "21.5", "0"}));
}

TEST(SensorReadingRepository, Insert_NoRowReturnedIsADuplicate) {
  Fixture f;
  f.db.rowsToReturn = 0;
  EXPECT_FALSE(f.repo.insert("31", "2026-12-14T10:00:00Z", "21.5", 0));
}

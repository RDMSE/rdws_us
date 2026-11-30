// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

// A database that isn't reachable: constructing doesn't throw, and each operation fails with
// DatabaseError (what the services already handle) and tries again. With Postgres up, the e2e
// tests cover the rest.

#include "postgresql_database.h"

#include <gtest/gtest.h>

#include <cstdlib>

using rdws::database::DatabaseError;
using rdws::database::PostgreSQLDatabase;

namespace {

class Unreachable : public ::testing::Test {
protected:
  void SetUp() override {
    // A port nothing listens on: refused at once, no timeout to wait for
    setenv("DB_HOST", "127.0.0.1", 1);
    setenv("DB_PORT", "1", 1);
    setenv("DB_NAME", "nothing", 1);
    setenv("DB_USER", "nobody", 1);
    setenv("DB_PASSWORD", "x", 1);
  }
};

} // namespace

TEST_F(Unreachable, ConstructingDoesntThrow) {
  EXPECT_NO_THROW({ PostgreSQLDatabase db; });
  PostgreSQLDatabase db;
  EXPECT_FALSE(db.isConnected());
  EXPECT_FALSE(db.getLastError().empty());
}

TEST_F(Unreachable, EachOperationFailsWithDatabaseError) {
  PostgreSQLDatabase db;
  EXPECT_THROW((void)db.execQuery("SELECT 1"), DatabaseError);
  EXPECT_THROW((void)db.execCommand("SELECT 1"), DatabaseError);
  EXPECT_THROW((void)db.execQuery("SELECT 1"), DatabaseError); // and keeps trying
  EXPECT_FALSE(db.isConnected());
}

TEST_F(Unreachable, AnExplicitConnectStillThrows) {
  PostgreSQLDatabase db;
  EXPECT_THROW(db.connect(), DatabaseError);
}

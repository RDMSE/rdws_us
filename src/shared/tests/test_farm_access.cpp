// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "utils/farm_access.h"

#include <gtest/gtest.h>

using rdws::utils::callerOf;
using rdws::utils::FarmRole;
using rdws::utils::farmRoleFromString;
using rdws::utils::requireFarmRole;

namespace {

rapidjson::Document parse(const char* text) {
  rapidjson::Document d;
  d.Parse(text);
  return d;
}

int statusOf(const std::optional<rapidjson::Document>& denied) {
  return denied ? (*denied)["statusCode"].GetInt() : 0;
}

std::string errorOf(const std::optional<rapidjson::Document>& denied) {
  return denied ? (*denied)["error"].GetString() : "";
}

} // namespace

TEST(FarmAccess, RolesFromText) {
  EXPECT_EQ(farmRoleFromString("viewer"), FarmRole::Viewer);
  EXPECT_EQ(farmRoleFromString("operator"), FarmRole::Operator);
  EXPECT_EQ(farmRoleFromString("admin"), FarmRole::Admin);
  EXPECT_EQ(farmRoleFromString(""), FarmRole::None);
  EXPECT_EQ(farmRoleFromString("Admin"), FarmRole::None);
  EXPECT_EQ(rdws::utils::toString(FarmRole::Operator), "operator");
  EXPECT_EQ(rdws::utils::toString(FarmRole::None), "");
}

TEST(FarmAccess, CallerFromToken) {
  const auto admin = callerOf(parse(
      R"({"lambdaContext":{"identity":{"subject":"1","claims":{"sub":"1","role":"admin"}}}})"));
  EXPECT_TRUE(admin.http);
  EXPECT_TRUE(admin.admin);
  EXPECT_EQ(admin.userId, "1");

  const auto viewer = callerOf(parse(
      R"({"lambdaContext":{"identity":{"subject":"7","claims":{"sub":"7","role":"viewer"}}}})"));
  EXPECT_TRUE(viewer.http);
  EXPECT_FALSE(viewer.admin);
  EXPECT_EQ(viewer.userId, "7");
}

TEST(FarmAccess, ApiKeyIsNoUser) {
  // An API key's subject is its label; even "admin" as a label isn't the admin role
  const auto key = callerOf(parse(R"({"lambdaContext":{"identity":{"subject":"admin","claims":{}}}})"));
  EXPECT_TRUE(key.http);
  EXPECT_FALSE(key.admin);
  EXPECT_TRUE(key.userId.empty());

  const auto odd = callerOf(
      parse(R"({"lambdaContext":{"identity":{"subject":"x","claims":{"sub":"1 OR 1=1"}}}})"));
  EXPECT_TRUE(odd.userId.empty());
}

TEST(FarmAccess, NoIdentityIsAnotherService) {
  const auto caller = callerOf(parse(R"({"capability":"farm.get"})"));
  EXPECT_FALSE(caller.http);
  EXPECT_FALSE(caller.admin);
}

TEST(FarmAccess, RoleChecks) {
  EXPECT_FALSE(requireFarmRole(FarmRole::Viewer, FarmRole::Viewer));
  EXPECT_FALSE(requireFarmRole(FarmRole::Operator, FarmRole::Viewer));
  EXPECT_FALSE(requireFarmRole(FarmRole::Admin, FarmRole::Operator));

  const auto none = requireFarmRole(FarmRole::None, FarmRole::Viewer);
  EXPECT_EQ(statusOf(none), 403);
  EXPECT_EQ(errorOf(none), "Forbidden: no access to this farm");

  const auto viewer = requireFarmRole(FarmRole::Viewer, FarmRole::Operator);
  EXPECT_EQ(statusOf(viewer), 403);
  EXPECT_EQ(errorOf(viewer), "Forbidden: admin or operator role required");

  const auto operatorOnly = requireFarmRole(FarmRole::Operator, FarmRole::Admin);
  EXPECT_EQ(errorOf(operatorOnly), "Forbidden: admin role required");
}

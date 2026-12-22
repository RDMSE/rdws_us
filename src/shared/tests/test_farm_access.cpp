// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "utils/farm_access.h"

#include <gtest/gtest.h>

#include <map>
#include <utility>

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

constexpr auto kFarmA = "11111111-1111-4111-8111-111111111111";
constexpr auto kFarmB = "22222222-2222-4222-8222-222222222222";

// farm_service stand-in: user 7 is operator on A, user 8 viewer on B; any other farm is unknown
class FakeAccess : public rdws::farm::IFarmAccess {
public:
  int asked = 0;
  int failWith = 0; // when set, every answer is that error

  rdws::types::ServiceResult<std::string> roleOf(const std::string& userId,
                                                 const std::string& farm) override {
    ++asked;
    if (failWith != 0) {
      return rdws::types::ServiceResult<std::string>::error("farm service down", failWith);
    }
    if (farm != kFarmA && farm != kFarmB) {
      return rdws::types::ServiceResult<std::string>::error("Farm not found", 404);
    }
    const auto it = rows_.find({userId, farm});
    return rdws::types::ServiceResult<std::string>::success(it == rows_.end() ? "" : it->second);
  }

  rdws::types::ServiceResult<std::vector<std::string>> farmsOf(const std::string& userId) override {
    ++asked;
    if (failWith != 0) {
      return rdws::types::ServiceResult<std::vector<std::string>>::error("farm service down",
                                                                         failWith);
    }
    std::vector<std::string> out;
    for (const auto& [key, role] : rows_) {
      if (key.first == userId) {
        out.push_back(key.second);
      }
    }
    return rdws::types::ServiceResult<std::vector<std::string>>::success(std::move(out));
  }

private:
  std::map<std::pair<std::string, std::string>, std::string> rows_ = {
      {{"7", kFarmA}, "operator"}, {{"8", kFarmB}, "viewer"}};
};

rapidjson::Document user(const char* sub, const char* role) {
  return parse((std::string(R"({"lambdaContext":{"identity":{"subject":")") + sub +
                R"(","claims":{"sub":")" + sub + R"(","role":")" + role + R"("}}}})")
                   .c_str());
}

} // namespace

TEST(FarmAccess, RolesFromText) {
  EXPECT_EQ(farmRoleFromString("viewer"), FarmRole::Viewer);
  EXPECT_EQ(farmRoleFromString("operator"), FarmRole::Operator);
  EXPECT_EQ(farmRoleFromString("owner"), FarmRole::Owner);
  EXPECT_EQ(farmRoleFromString("admin"), FarmRole::Admin);
  EXPECT_EQ(farmRoleFromString(""), FarmRole::None);
  EXPECT_EQ(farmRoleFromString("Admin"), FarmRole::None);
  EXPECT_EQ(rdws::utils::toString(FarmRole::Operator), "operator");
  EXPECT_EQ(rdws::utils::toString(FarmRole::Owner), "owner");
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

  // An owner passes what an operator passes, and not what only an admin does
  EXPECT_FALSE(requireFarmRole(FarmRole::Owner, FarmRole::Operator));
  EXPECT_FALSE(requireFarmRole(FarmRole::Owner, FarmRole::Owner));
  EXPECT_EQ(errorOf(requireFarmRole(FarmRole::Owner, FarmRole::Admin)),
            "Forbidden: admin role required");
  EXPECT_EQ(errorOf(requireFarmRole(FarmRole::Operator, FarmRole::Owner)),
            "Forbidden: admin or farm owner role required");
}

TEST(FarmCheck, AnotherServiceAndAdminAreNotAsked) {
  FakeAccess access;
  EXPECT_FALSE(rdws::utils::checkFarm(parse("{}"), access, kFarmA, FarmRole::Operator));
  EXPECT_FALSE(rdws::utils::checkFarm(user("1", "admin"), access, kFarmA, FarmRole::Operator));
  EXPECT_EQ(access.asked, 0);
  EXPECT_TRUE(rdws::utils::unrestricted(parse("{}")));
  EXPECT_TRUE(rdws::utils::unrestricted(user("1", "admin")));
  EXPECT_FALSE(rdws::utils::unrestricted(user("7", "operator")));
}

TEST(FarmCheck, RoleOnTheFarmDecides) {
  FakeAccess access;
  // The token's role is not what counts: user 7 is operator on A and nothing on B
  const auto op = user("7", "viewer");
  EXPECT_FALSE(rdws::utils::checkFarm(op, access, kFarmA, FarmRole::Operator));
  const auto onB = rdws::utils::checkFarm(op, access, kFarmB, FarmRole::Viewer);
  EXPECT_EQ(statusOf(onB), 403);
  EXPECT_EQ(errorOf(onB), "Forbidden: no access to this farm");

  const auto viewer = user("8", "operator");
  EXPECT_FALSE(rdws::utils::checkFarm(viewer, access, kFarmB, FarmRole::Viewer));
  const auto write = rdws::utils::checkFarm(viewer, access, kFarmB, FarmRole::Operator);
  EXPECT_EQ(statusOf(write), 403);
  EXPECT_EQ(errorOf(write), "Forbidden: admin or operator role required");
}

TEST(FarmCheck, LookupFailuresKeepTheirStatus) {
  FakeAccess access;
  const auto unknown = rdws::utils::checkFarm(user("7", "operator"), access,
                                              "33333333-3333-4333-8333-333333333333",
                                              FarmRole::Viewer);
  EXPECT_EQ(statusOf(unknown), 404);
  access.failWith = 503;
  EXPECT_EQ(statusOf(rdws::utils::checkFarm(user("7", "operator"), access, kFarmA,
                                            FarmRole::Viewer)),
            503);
}

TEST(FarmCheck, ApiKeyHasNoFarm) {
  FakeAccess access;
  const auto key = parse(R"({"lambdaContext":{"identity":{"subject":"ci","claims":{}}}})");
  EXPECT_EQ(statusOf(rdws::utils::checkFarm(key, access, kFarmA, FarmRole::Viewer)), 403);
  const auto scope = rdws::utils::farmScopeOf(key, access);
  ASSERT_TRUE(scope.isSuccess());
  EXPECT_FALSE(scope.getData().all);
  EXPECT_TRUE(scope.getData().farms.empty());
  EXPECT_EQ(access.asked, 0);
}

TEST(FarmScope, AdminAndServicesSeeAllMembersTheirFarms) {
  FakeAccess access;
  EXPECT_TRUE(rdws::utils::farmScopeOf(parse("{}"), access).getData().all);
  EXPECT_TRUE(rdws::utils::farmScopeOf(user("1", "admin"), access).getData().all);

  const auto seven = rdws::utils::farmScopeOf(user("7", "operator"), access);
  ASSERT_TRUE(seven.isSuccess());
  EXPECT_FALSE(seven.getData().all);
  EXPECT_EQ(seven.getData().farms, std::vector<std::string>{kFarmA});

  const auto nobody = rdws::utils::farmScopeOf(user("9", "viewer"), access);
  EXPECT_TRUE(nobody.getData().farms.empty());

  access.failWith = 502;
  EXPECT_EQ(rdws::utils::farmScopeOf(user("7", "operator"), access).getStatusCode(), 502);
}

TEST(FarmScope, UuidListOnlyTakesUuids) {
  const auto ok = rdws::utils::uuidList(
      parse(R"({"farm_ids":["11111111-1111-4111-8111-111111111111"]})"), "farm_ids");
  ASSERT_TRUE(ok);
  EXPECT_EQ(ok->size(), 1U);
  EXPECT_TRUE(rdws::utils::uuidList(parse(R"({"farm_ids":[]})"), "farm_ids")->empty());
  EXPECT_FALSE(rdws::utils::uuidList(parse(R"({"farm_ids":["1"]})"), "farm_ids"));
  EXPECT_FALSE(rdws::utils::uuidList(parse(R"({"farm_ids":"x"})"), "farm_ids"));
  EXPECT_FALSE(rdws::utils::uuidList(parse(R"({})"), "farm_ids"));
}

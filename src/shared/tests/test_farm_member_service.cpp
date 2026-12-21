// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "service/FarmMemberService.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using rdws::auth::IUserDirectory;
using rdws::auth::UserRef;
using rdws::farm::Farm;
using rdws::farm::FarmCreate;
using rdws::farm::FarmMember;
using rdws::farm::FarmMemberService;
using rdws::farm::FarmUpdate;
using rdws::farm::IFarmMemberRepository;
using rdws::farm::IFarmRepository;
using rdws::farm::Membership;
using rdws::utils::Caller;
using rdws::utils::FarmRole;

namespace {

constexpr auto kFarmA = "3f2b8c1e-9d4a-4b7e-8a21-0c5d6e7f8a9b";
constexpr auto kFarmB = "9a1c2d3e-4f5a-4b6c-8d7e-1f2a3b4c5d6e";
constexpr auto kUnknownFarm = "00000000-0000-4000-8000-000000000000";

// Two farms, A and B
class FakeFarms : public IFarmRepository {
public:
  std::vector<Farm> findAll() override {
    return {Farm{.id = "1", .publicId = kFarmA}, Farm{.id = "2", .publicId = kFarmB}};
  }
  std::vector<Farm> findForMember(const std::string& userId) override {
    memberAsked = userId;
    return {Farm{.id = "1", .publicId = kFarmA, .access = "operator"}};
  }
  std::optional<Farm> findById(const std::string&) override { return std::nullopt; }
  std::optional<Farm> findByPublicId(const std::string& publicId) override {
    if (publicId != kFarmA && publicId != kFarmB) {
      return std::nullopt;
    }
    return Farm{.publicId = publicId};
  }
  rdws::geo::OutlineCheck checkOutline(const std::string&) override { return {}; }
  std::string create(const FarmCreate&) override { return {}; }
  bool update(const std::string&, const FarmUpdate&) override { return false; }
  bool remove(const std::string&) override { return false; }
  bool isKnownTimezone(const std::string&) override { return true; }

  std::string memberAsked;
};

// farm_members as a map: (farm, user id) → role
class FakeMembers : public IFarmMemberRepository {
public:
  std::map<std::pair<std::string, std::string>, std::string> rows;

  std::optional<std::string> roleOf(const std::string& farm, const std::string& user) override {
    const auto it = rows.find({farm, user});
    return it == rows.end() ? std::nullopt : std::optional(it->second);
  }
  std::vector<Membership> farmsOf(const std::string&) override { return {}; }
  std::vector<FarmMember> members(const std::string& farm) override {
    std::vector<FarmMember> out;
    for (const auto& [key, role] : rows) {
      if (key.first == farm) {
        out.push_back({.userId = key.second, .role = role, .updatedAt = "t", .updatedBy = "b"});
      }
    }
    return out;
  }
  std::optional<FarmMember> set(const std::string& farm, const std::string& user,
                                const std::string& role, const std::string& by) override {
    rows[{farm, user}] = role;
    return FarmMember{.userId = user, .role = role, .updatedAt = "now", .updatedBy = by};
  }
  bool remove(const std::string& farm, const std::string& user) override {
    return rows.erase({farm, user}) > 0;
  }
};

// Users 1 (rdias, admin), 7 (ana, operator), 8 (bia, viewer, inactive)
class FakeUsers : public IUserDirectory {
public:
  bool down = false;
  std::vector<UserRef> users = {{.id = "1", .username = "rdias", .role = "admin", .active = true},
                                {.id = "7", .username = "ana", .role = "operator", .active = true},
                                {.id = "8", .username = "bia", .role = "viewer", .active = false}};

  rdws::types::ServiceResult<std::vector<UserRef>> byUsername(const std::string& name) override {
    if (down) {
      return rdws::types::ServiceResult<std::vector<UserRef>>::error("Not connected", 503);
    }
    std::vector<UserRef> out;
    for (const auto& u : users) {
      if (u.username == name) {
        out.push_back(u);
      }
    }
    return rdws::types::ServiceResult<std::vector<UserRef>>::success(out);
  }
  rdws::types::ServiceResult<std::vector<UserRef>>
  byIds(const std::vector<std::string>& ids) override {
    if (down) {
      return rdws::types::ServiceResult<std::vector<UserRef>>::error("Not connected", 503);
    }
    std::vector<UserRef> out;
    for (const auto& u : users) {
      if (std::find(ids.begin(), ids.end(), u.id) != ids.end()) {
        out.push_back(u);
      }
    }
    return rdws::types::ServiceResult<std::vector<UserRef>>::success(out);
  }
};

const Caller kService{};
const Caller kAdmin{.http = true, .admin = true, .userId = "1"};
const Caller kAna{.http = true, .admin = false, .userId = "7"};
const Caller kApiKey{.http = true, .admin = false, .userId = ""};

class FarmMemberServiceTest : public ::testing::Test {
protected:
  FakeFarms farms;
  FakeMembers members;
  FakeUsers users;
  FarmMemberService svc{farms, members, users};
};

} // namespace

TEST_F(FarmMemberServiceTest, AdminAndServicesHaveEveryFarm) {
  EXPECT_EQ(svc.access(kFarmA, kAdmin), FarmRole::Admin);
  EXPECT_EQ(svc.access(kFarmB, kService), FarmRole::Admin);
}

TEST_F(FarmMemberServiceTest, MemberHasTheRoleOfTheirRow) {
  members.rows[{kFarmA, "7"}] = "operator";
  members.rows[{kFarmB, "7"}] = "viewer";
  EXPECT_EQ(svc.access(kFarmA, kAna), FarmRole::Operator);
  EXPECT_EQ(svc.access(kFarmB, kAna), FarmRole::Viewer);
}

TEST_F(FarmMemberServiceTest, NoRowNoAccess) {
  members.rows[{kFarmA, "7"}] = "operator";
  EXPECT_EQ(svc.access(kFarmB, kAna), FarmRole::None);
  EXPECT_EQ(svc.access(kFarmA, kApiKey), FarmRole::None);
}

TEST_F(FarmMemberServiceTest, VisibleFarms) {
  const auto all = svc.visibleFarms(kAdmin);
  ASSERT_EQ(all.size(), 2U);
  EXPECT_EQ(all[0].access, "admin");

  const auto forService = svc.visibleFarms(kService);
  ASSERT_EQ(forService.size(), 2U);
  EXPECT_TRUE(forService[0].access.empty());

  const auto mine = svc.visibleFarms(kAna);
  EXPECT_EQ(farms.memberAsked, "7");
  ASSERT_EQ(mine.size(), 1U);
  EXPECT_EQ(mine[0].access, "operator");

  EXPECT_TRUE(svc.visibleFarms(kApiKey).empty());
}

TEST_F(FarmMemberServiceTest, ListShowsNamesSortedWithoutIds) {
  members.rows[{kFarmA, "8"}] = "viewer";
  members.rows[{kFarmA, "7"}] = "operator";
  const auto result = svc.list(kFarmA);
  ASSERT_TRUE(result.isSuccess());
  const auto& list = result.getData();
  ASSERT_EQ(list.size(), 2U);
  EXPECT_EQ(list[0].username, "ana");
  EXPECT_EQ(list[0].role, "operator");
  EXPECT_TRUE(list[0].active);
  EXPECT_EQ(list[1].username, "bia");
  EXPECT_FALSE(list[1].active); // kept while deactivated
}

TEST_F(FarmMemberServiceTest, ListUnknownFarm) {
  EXPECT_EQ(svc.list(kUnknownFarm).getStatusCode(), 404);
}

TEST_F(FarmMemberServiceTest, ListWhenAuthIsDown) {
  members.rows[{kFarmA, "7"}] = "operator";
  users.down = true;
  EXPECT_EQ(svc.list(kFarmA).getStatusCode(), 503);
}

TEST_F(FarmMemberServiceTest, SetAddsThenChanges) {
  auto added = svc.set(kFarmA, "ana", "viewer", "rdias");
  ASSERT_TRUE(added.isSuccess());
  EXPECT_EQ(added.getData().username, "ana");
  EXPECT_EQ(added.getData().role, "viewer");
  EXPECT_EQ(added.getData().updatedBy, "rdias");
  EXPECT_EQ(members.rows.at({kFarmA, "7"}), "viewer");

  ASSERT_TRUE(svc.set(kFarmA, "ana", "operator", "rdias").isSuccess());
  EXPECT_EQ(members.rows.at({kFarmA, "7"}), "operator");
  EXPECT_EQ(members.rows.size(), 1U);
}

TEST_F(FarmMemberServiceTest, SetAnInactiveUser) {
  const auto result = svc.set(kFarmB, "bia", "viewer", "rdias");
  ASSERT_TRUE(result.isSuccess());
  EXPECT_FALSE(result.getData().active);
}

TEST_F(FarmMemberServiceTest, SetRefusals) {
  const auto admin = svc.set(kFarmA, "rdias", "operator", "rdias");
  EXPECT_EQ(admin.getStatusCode(), 400);
  EXPECT_EQ(admin.getErrorMessage(), "Invalid field: username is an admin, who already sees every farm");

  const auto role = svc.set(kFarmA, "ana", "admin", "rdias");
  EXPECT_EQ(role.getStatusCode(), 400);
  EXPECT_EQ(role.getErrorMessage(), "Invalid field: role must be operator or viewer");

  const auto user = svc.set(kFarmA, "nobody", "viewer", "rdias");
  EXPECT_EQ(user.getStatusCode(), 404);
  EXPECT_EQ(user.getErrorMessage(), "User not found");

  EXPECT_EQ(svc.set(kUnknownFarm, "ana", "viewer", "rdias").getStatusCode(), 404);
  EXPECT_TRUE(members.rows.empty());
}

TEST_F(FarmMemberServiceTest, Remove) {
  members.rows[{kFarmA, "7"}] = "operator";
  EXPECT_TRUE(svc.remove(kFarmA, "ana").isSuccess());
  EXPECT_TRUE(members.rows.empty());

  const auto again = svc.remove(kFarmA, "ana");
  EXPECT_EQ(again.getStatusCode(), 404);
  EXPECT_EQ(again.getErrorMessage(), "Member not found");
  EXPECT_EQ(svc.remove(kFarmA, "nobody").getStatusCode(), 404);
  EXPECT_EQ(svc.remove(kUnknownFarm, "ana").getStatusCode(), 404);
}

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

// Users 1 (rdias, admin), 7 (ana, operator), 8 (bia, viewer, inactive), 9 (caio), 10 (dora)
class FakeUsers : public IUserDirectory {
public:
  bool down = false;
  std::vector<UserRef> users = {{.id = "1", .username = "rdias", .role = "admin", .active = true},
                                {.id = "7", .username = "ana", .role = "operator", .active = true},
                                {.id = "8", .username = "bia", .role = "viewer", .active = false},
                                {.id = "9", .username = "caio", .role = "viewer", .active = true},
                                {.id = "10", .username = "dora", .role = "viewer", .active = true}};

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
const Caller kCaio{.http = true, .admin = false, .userId = "9"};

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
  const auto result = svc.list(kFarmA, kAdmin);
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
  EXPECT_EQ(svc.list(kUnknownFarm, kAdmin).getStatusCode(), 404);
}

TEST_F(FarmMemberServiceTest, ListWhenAuthIsDown) {
  members.rows[{kFarmA, "7"}] = "operator";
  users.down = true;
  EXPECT_EQ(svc.list(kFarmA, kAdmin).getStatusCode(), 503);
}

TEST_F(FarmMemberServiceTest, SetAddsThenChanges) {
  auto added = svc.set(kFarmA, "ana", "viewer", kAdmin, "rdias");
  ASSERT_TRUE(added.isSuccess());
  EXPECT_EQ(added.getData().username, "ana");
  EXPECT_EQ(added.getData().role, "viewer");
  EXPECT_EQ(added.getData().updatedBy, "rdias");
  EXPECT_EQ(members.rows.at({kFarmA, "7"}), "viewer");

  ASSERT_TRUE(svc.set(kFarmA, "ana", "operator", kAdmin, "rdias").isSuccess());
  EXPECT_EQ(members.rows.at({kFarmA, "7"}), "operator");
  EXPECT_EQ(members.rows.size(), 1U);
}

TEST_F(FarmMemberServiceTest, SetAnInactiveUser) {
  const auto result = svc.set(kFarmB, "bia", "viewer", kAdmin, "rdias");
  ASSERT_TRUE(result.isSuccess());
  EXPECT_FALSE(result.getData().active);
}

TEST_F(FarmMemberServiceTest, SetRefusals) {
  const auto admin = svc.set(kFarmA, "rdias", "operator", kAdmin, "rdias");
  EXPECT_EQ(admin.getStatusCode(), 400);
  EXPECT_EQ(admin.getErrorMessage(), "Invalid field: username is an admin, who already sees every farm");

  const auto role = svc.set(kFarmA, "ana", "admin", kAdmin, "rdias");
  EXPECT_EQ(role.getStatusCode(), 400);
  EXPECT_EQ(role.getErrorMessage(), "Invalid field: role must be owner, operator or viewer");

  const auto user = svc.set(kFarmA, "nobody", "viewer", kAdmin, "rdias");
  EXPECT_EQ(user.getStatusCode(), 404);
  EXPECT_EQ(user.getErrorMessage(), "User not found");

  EXPECT_EQ(svc.set(kUnknownFarm, "ana", "viewer", kAdmin, "rdias").getStatusCode(), 404);
  EXPECT_TRUE(members.rows.empty());
}

TEST_F(FarmMemberServiceTest, Remove) {
  members.rows[{kFarmA, "7"}] = "operator";
  EXPECT_TRUE(svc.remove(kFarmA, "ana", kAdmin).isSuccess());
  EXPECT_TRUE(members.rows.empty());

  const auto again = svc.remove(kFarmA, "ana", kAdmin);
  EXPECT_EQ(again.getStatusCode(), 404);
  EXPECT_EQ(again.getErrorMessage(), "Member not found");
  EXPECT_EQ(svc.remove(kFarmA, "nobody", kAdmin).getStatusCode(), 404);
  EXPECT_EQ(svc.remove(kUnknownFarm, "ana", kAdmin).getStatusCode(), 404);
}

TEST_F(FarmMemberServiceTest, AnOwnerIsAnOperatorWhoManagesMembers) {
  members.rows[{kFarmA, "9"}] = "owner";
  EXPECT_EQ(svc.access(kFarmA, kCaio), FarmRole::Owner);
  EXPECT_GE(svc.access(kFarmA, kCaio), FarmRole::Operator);
  EXPECT_LT(svc.access(kFarmA, kCaio), FarmRole::Admin);
}

TEST_F(FarmMemberServiceTest, AnOwnerManagesOperatorsAndViewersOfTheirFarm) {
  members.rows[{kFarmA, "9"}] = "owner";
  const auto added = svc.set(kFarmA, "ana", "viewer", kCaio, "caio");
  ASSERT_TRUE(added.isSuccess()) << added.getErrorMessage();
  EXPECT_EQ(added.getData().updatedBy, "caio");
  ASSERT_TRUE(svc.set(kFarmA, "ana", "operator", kCaio, "caio").isSuccess());
  EXPECT_EQ(members.rows.at({kFarmA, "7"}), "operator");

  const auto list = svc.list(kFarmA, kCaio);
  ASSERT_TRUE(list.isSuccess());
  EXPECT_EQ(list.getData().size(), 2U);

  EXPECT_TRUE(svc.remove(kFarmA, "ana", kCaio).isSuccess());
  EXPECT_FALSE(members.rows.contains({kFarmA, "7"}));
}

TEST_F(FarmMemberServiceTest, OnlyAnAdminNamesOrChangesAnOwner) {
  members.rows[{kFarmA, "9"}] = "owner";
  members.rows[{kFarmA, "10"}] = "owner";
  members.rows[{kFarmA, "7"}] = "viewer";

  const auto naming = svc.set(kFarmA, "ana", "owner", kCaio, "caio");
  EXPECT_EQ(naming.getStatusCode(), 403);
  EXPECT_EQ(naming.getErrorMessage(), "Forbidden: only an admin names a farm owner");
  EXPECT_EQ(members.rows.at({kFarmA, "7"}), "viewer");

  const auto demoting = svc.set(kFarmA, "dora", "viewer", kCaio, "caio");
  EXPECT_EQ(demoting.getStatusCode(), 403);
  EXPECT_EQ(demoting.getErrorMessage(), "Forbidden: only an admin changes a farm owner");
  EXPECT_EQ(svc.remove(kFarmA, "dora", kCaio).getStatusCode(), 403);
  EXPECT_EQ(members.rows.at({kFarmA, "10"}), "owner");

  // The admin does all of it
  EXPECT_TRUE(svc.set(kFarmA, "ana", "owner", kAdmin, "rdias").isSuccess());
  EXPECT_TRUE(svc.set(kFarmA, "dora", "viewer", kAdmin, "rdias").isSuccess());
  EXPECT_TRUE(svc.remove(kFarmA, "caio", kAdmin).isSuccess());
}

TEST_F(FarmMemberServiceTest, AnOwnerLeavesTheirOwnRowAlone) {
  members.rows[{kFarmA, "9"}] = "owner";
  const auto self = svc.set(kFarmA, "caio", "viewer", kCaio, "caio");
  EXPECT_EQ(self.getStatusCode(), 403);
  EXPECT_EQ(self.getErrorMessage(), "Forbidden: an owner can't change their own membership");
  EXPECT_EQ(svc.remove(kFarmA, "caio", kCaio).getStatusCode(), 403);
  EXPECT_EQ(members.rows.at({kFarmA, "9"}), "owner");
}

TEST_F(FarmMemberServiceTest, MembersAreForAnAdminOrTheFarmsOwner) {
  members.rows[{kFarmA, "9"}] = "owner";
  members.rows[{kFarmB, "9"}] = "operator";
  members.rows[{kFarmB, "7"}] = "viewer";

  // An operator of the farm, and the owner of another, get 403 before any user is looked up
  users.down = true;
  const auto list = svc.list(kFarmB, kCaio);
  EXPECT_EQ(list.getStatusCode(), 403);
  EXPECT_EQ(list.getErrorMessage(), "Forbidden: admin or farm owner role required");
  EXPECT_EQ(svc.set(kFarmB, "ana", "operator", kCaio, "caio").getStatusCode(), 403);
  EXPECT_EQ(svc.remove(kFarmB, "ana", kCaio).getStatusCode(), 403);
  EXPECT_EQ(members.rows.at({kFarmB, "7"}), "viewer");

  const auto stranger = svc.list(kFarmA, kAna);
  EXPECT_EQ(stranger.getStatusCode(), 403);
  EXPECT_EQ(stranger.getErrorMessage(), "Forbidden: no access to this farm");
  EXPECT_EQ(svc.list(kFarmA, kApiKey).getStatusCode(), 403);

  // An unknown farm is 404 first, as on every other route
  EXPECT_EQ(svc.list(kUnknownFarm, kCaio).getStatusCode(), 404);
}

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "service/FarmService.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

using rdws::farm::Farm;
using rdws::farm::FarmCreate;
using rdws::farm::FarmService;
using rdws::farm::FarmUpdate;
using rdws::farm::IFarmRepository;

namespace {

constexpr auto kKnownFarm = "3f2b8c1e-9d4a-4b7e-8a21-0c5d6e7f8a9b";

constexpr auto kParts = "MULTIPOLYGON(((0 0,1 0,1 1,0 0)),((5 5,6 5,6 6,5 5)))";
constexpr auto kShared = "MULTIPOLYGON(((0 0,1 0,1 1,0 0)),((0 0,1 0,1 -1,0 0)))";

// pg_timezone_names stand-in: knows two names; one farm exists (kKnownFarm)
class FakeFarmRepo : public IFarmRepository {
public:
  std::optional<FarmCreate> created;
  std::optional<FarmUpdate> updated;
  std::string currentOutline;

  std::vector<Farm> findAll() override { return {}; }
  std::vector<Farm> findForMember(const std::string&) override { return {}; }
  std::optional<Farm> findById(const std::string&) override { return std::nullopt; }
  std::optional<Farm> findByPublicId(const std::string& publicId) override {
    if (publicId != kKnownFarm) {
      return std::nullopt;
    }
    return Farm{.publicId = kKnownFarm, .geometry = currentOutline};
  }
  rdws::geo::OutlineCheck checkOutline(const std::string& wkt) override {
    if (wkt == kShared) {
      return {.problem = "its parts overlap or share an edge", .area = {}};
    }
    return {.problem = {}, .area = "12.5000"};
  }
  std::string create(const FarmCreate& data) override {
    created = data;
    return kKnownFarm;
  }
  bool update(const std::string& publicId, const FarmUpdate& data) override {
    if (publicId != kKnownFarm) {
      return false;
    }
    updated = data;
    return true;
  }
  bool remove(const std::string& publicId) override { return publicId == kKnownFarm; }
  bool isKnownTimezone(const std::string& name) override {
    return name == "America/Sao_Paulo" || name == "Europe/Vienna";
  }
};

} // namespace

TEST(FarmService, Create_KnownTimezoneStored) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  const auto result = svc.create({.name = "f", .timezone = "Europe/Vienna", .updatedBy = "t"});
  ASSERT_TRUE(result.isSuccess()) << result.getErrorMessage();
  EXPECT_EQ(result.getData(), kKnownFarm); // the public id, not the internal one
  EXPECT_EQ(result.getStatusCode(), 201);
  EXPECT_EQ(repo.created->timezone, "Europe/Vienna");
}

TEST(FarmService, Create_WithoutTimezoneUsesTheDefault) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  ASSERT_TRUE(svc.create({.name = "f", .updatedBy = "t"}).isSuccess());
  EXPECT_TRUE(repo.created->timezone.empty()); // the column default applies
}

TEST(FarmService, Create_UnknownTimezoneIs400AndNothingWritten) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  const auto result = svc.create({.name = "f", .timezone = "Mars/Olympus", .updatedBy = "t"});
  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 400);
  EXPECT_NE(result.getErrorMessage().find("Mars/Olympus"), std::string::npos);
  EXPECT_FALSE(repo.created.has_value());
}

TEST(FarmService, Update_UnknownTimezoneIs400AndNothingWritten) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  const auto result = svc.update(kKnownFarm, {.name = "f", .timezone = "UTC+3", .updatedBy = "t"});
  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 400);
  EXPECT_FALSE(repo.updated.has_value());
}

TEST(FarmService, Update_KeepsTimezoneWhenNotGiven) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  ASSERT_TRUE(svc.update(kKnownFarm, {.name = "f", .updatedBy = "t"}).isSuccess());
  EXPECT_TRUE(repo.updated->timezone.empty()); // repository leaves the column as is
}

TEST(FarmService, Update_UnknownFarmIs404) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  const auto result =
      svc.update("00000000-0000-4000-8000-000000000000", {.name = "f", .updatedBy = "t"});
  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 404);
}

TEST(FarmService, Remove_ReportsWhetherTheFarmExisted) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  EXPECT_TRUE(svc.remove(kKnownFarm));
  EXPECT_FALSE(svc.remove("00000000-0000-4000-8000-000000000000"));
}

TEST(FarmService, TheAreaComesFromTheOutline) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  ASSERT_TRUE(svc.create({.name = "f", .outline = kParts}).isSuccess());
  EXPECT_EQ(repo.created->outline, kParts);
  EXPECT_EQ(repo.created->area, "12.5000");
  FarmUpdate change{.name = "f"};
  change.outline.emplace(kParts);
  ASSERT_TRUE(svc.update(kKnownFarm, change).isSuccess());
  EXPECT_EQ(repo.updated->area->value(), "12.5000");
}

TEST(FarmService, ABadOutlineOrAnAreaWithOneIs400AndNothingWritten) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  EXPECT_EQ(svc.create({.name = "f", .outline = kShared}).getStatusCode(), 400);
  EXPECT_EQ(svc.create({.name = "f", .area = "3", .outline = kParts}).getStatusCode(), 400);
  FarmUpdate change{.name = "f"};
  change.outline.emplace(kShared);
  EXPECT_EQ(svc.update(kKnownFarm, change).getStatusCode(), 400);
  change.outline.emplace(kParts);
  change.area.emplace("3");
  EXPECT_EQ(svc.update(kKnownFarm, change).getStatusCode(), 400);
  EXPECT_FALSE(repo.created.has_value());
  EXPECT_FALSE(repo.updated.has_value());
}

TEST(FarmService, AnAreaAloneNeedsAFarmWithoutOutline) {
  FakeFarmRepo repo;
  FarmService svc(repo);
  FarmUpdate change{.name = "f"};
  change.area.emplace("3");
  EXPECT_EQ(svc.update("00000000-0000-4000-8000-000000000000", change).getStatusCode(), 404);
  repo.currentOutline = kParts;
  EXPECT_EQ(svc.update(kKnownFarm, change).getStatusCode(), 400);
  EXPECT_FALSE(repo.updated.has_value());
  change.outline.emplace(std::nullopt); // removed in the same change
  ASSERT_TRUE(svc.update(kKnownFarm, change).isSuccess());
  EXPECT_EQ(repo.updated->area->value(), "3");
  repo.currentOutline.clear();
  change.outline.reset();
  EXPECT_TRUE(svc.update(kKnownFarm, change).isSuccess());
}

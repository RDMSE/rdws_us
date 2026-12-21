// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "service/FieldService.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

using rdws::farm::FarmValidation;
using rdws::farm::IFarmValidator;
using rdws::field::Field;
using rdws::field::FieldCreate;
using rdws::field::FieldService;
using rdws::field::FieldUpdate;
using rdws::field::IFieldRepository;
using rdws::geo::OutlineCheck;

namespace {

constexpr auto kFarm = "3f2b8c1e-9d4a-4b7e-8a21-0c5d6e7f8a9b";  // internal id 3
constexpr auto kField = "9b8a7f6e-5d4c-4b3a-8291-0f1e2d3c4b5a"; // an existing field
constexpr auto kUnknown = "00000000-0000-4000-8000-000000000000";

constexpr auto kOutline = "POLYGON((0 0,1 0,1 1,0 0))";
constexpr auto kCrossed = "POLYGON((0 0,1 1,1 0,0 1,0 0))";
constexpr auto kHuge = "POLYGON((0 0,90 0,90 80,0 0))";

// farm_service stand-in: knows kFarm (internal id 3)
class FakeFarmValidator : public IFarmValidator {
public:
  int statusWhenMissing = 404;
  std::vector<std::string> asked;

  FarmValidation resolve(const std::string& farmPublicId) override {
    asked.push_back(farmPublicId);
    if (farmPublicId == kFarm) {
      return {.found = true, .id = "3"};
    }
    return {.found = false, .statusCode = statusWhenMissing, .errorMessage = "gateway down"};
  }
};

class FakeFieldRepo : public IFieldRepository {
public:
  std::optional<FieldCreate> created;
  std::optional<std::string> listedFarm;
  std::optional<FieldUpdate> updated;
  std::string currentOutline;

  std::vector<Field> findAll(const std::string& farmPublicId) override {
    listedFarm = farmPublicId;
    return {};
  }
  std::vector<std::string> listedFarms;
  std::vector<Field> findInFarms(const std::vector<std::string>& farmPublicIds) override {
    listedFarms = farmPublicIds;
    return {};
  }
  std::optional<Field> findById(const std::string&) override { return std::nullopt; }
  std::optional<Field> findByPublicId(const std::string& publicId) override {
    if (publicId != kField) {
      return std::nullopt;
    }
    return Field{.publicId = kField, .geometry = currentOutline};
  }
  OutlineCheck checkOutline(const std::string& wkt) override {
    if (wkt == kCrossed) {
      return {.problem = "Self-intersection[0.5 0.5]", .area = {}};
    }
    return {.problem = {}, .area = wkt == kHuge ? "100000000.0000" : "12.5000"};
  }
  std::string create(const FieldCreate& data) override {
    created = data;
    return kField;
  }
  bool update(const std::string& publicId, const FieldUpdate& data) override {
    updated = data;
    return publicId == kField;
  }
  bool remove(const std::string& publicId) override { return publicId == kField; }
};

} // namespace

TEST(FieldService, Create_StoresTheFarmsInternalAndPublicIds) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  const auto result = svc.create({.farmPublicId = kFarm, .name = "talhão", .updatedBy = "t"});
  ASSERT_TRUE(result.isSuccess()) << result.getErrorMessage();
  EXPECT_EQ(result.getStatusCode(), 201);
  EXPECT_EQ(result.getData(), kField); // the field's public id
  ASSERT_TRUE(repo.created.has_value());
  EXPECT_EQ(repo.created->farmId, "3"); // resolved: the FK needs the internal id
  EXPECT_EQ(repo.created->farmPublicId, kFarm);
}

TEST(FieldService, Create_UnknownFarmIs404AndNothingWritten) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  const auto result = svc.create({.farmPublicId = kUnknown, .name = "x", .updatedBy = "t"});
  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 404);
  EXPECT_NE(result.getErrorMessage().find(kUnknown), std::string::npos);
  EXPECT_FALSE(repo.created.has_value());
}

TEST(FieldService, Create_FarmServiceDownKeepsItsStatus) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  farms.statusWhenMissing = 503;
  FieldService svc(repo, farms);
  const auto result = svc.create({.farmPublicId = kUnknown, .name = "x", .updatedBy = "t"});
  EXPECT_EQ(result.getStatusCode(), 503); // not misreported as 404
  EXPECT_NE(result.getErrorMessage().find("gateway down"), std::string::npos);
  EXPECT_FALSE(repo.created.has_value());
}

TEST(FieldService, Create_MissingFarmIs400WithoutAskingTheFarmService) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  EXPECT_EQ(svc.create({.name = "x", .updatedBy = "t"}).getStatusCode(), 400);
  EXPECT_TRUE(farms.asked.empty());
}

TEST(FieldService, FindAll_FiltersByTheFarmsPublicId) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  ASSERT_TRUE(svc.findAll(kFarm).isSuccess());
  EXPECT_EQ(repo.listedFarm, kFarm);
}

TEST(FieldService, FindAll_UnknownFarmIs404NotAnEmptyList) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  EXPECT_EQ(svc.findAll(kUnknown).getStatusCode(), 404);
  EXPECT_FALSE(repo.listedFarm.has_value());
}

TEST(FieldService, FindAll_WithoutFarmListsEverythingWithoutAsking) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  ASSERT_TRUE(svc.findAll().isSuccess());
  EXPECT_TRUE(farms.asked.empty());
}

TEST(FieldService, UpdateAndRemove_UnknownFieldIsNotFound) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  EXPECT_TRUE(svc.update(kField, {.name = "n", .updatedBy = "t"}).isSuccess());
  const auto missing = svc.update(kUnknown, {.name = "n", .updatedBy = "t"});
  EXPECT_FALSE(missing.isSuccess());
  EXPECT_EQ(missing.getStatusCode(), 404);
  EXPECT_TRUE(svc.remove(kField));
  EXPECT_FALSE(svc.remove(kUnknown));
}

TEST(FieldService, Create_TakesTheAreaFromTheOutline) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  ASSERT_TRUE(svc.create({.farmPublicId = kFarm, .name = "x", .outline = kOutline}).isSuccess());
  EXPECT_EQ(repo.created->outline, kOutline);
  EXPECT_EQ(repo.created->area, "12.5000");
}

TEST(FieldService, Create_RefusesABadOutlineOrAnAreaWithOne) {
  const std::vector<FieldCreate> cases = {
      {.farmPublicId = kFarm, .name = "x", .outline = kCrossed},
      {.farmPublicId = kFarm, .name = "x", .outline = kHuge},
      {.farmPublicId = kFarm, .name = "x", .area = "3", .outline = kOutline}};
  for (const auto& data : cases) {
    FakeFieldRepo repo;
    FakeFarmValidator farms;
    FieldService svc(repo, farms);
    EXPECT_EQ(svc.create(data).getStatusCode(), 400) << data.outline;
    EXPECT_FALSE(repo.created.has_value());
  }
}

TEST(FieldService, Update_OnlyTheNameKeepsTheOutlineAndTheArea) {
  FakeFieldRepo repo;
  repo.currentOutline = kOutline;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  ASSERT_TRUE(svc.update(kField, {.name = "y"}).isSuccess());
  EXPECT_FALSE(repo.updated->outline.has_value());
  EXPECT_FALSE(repo.updated->area.has_value());
}

TEST(FieldService, Update_ANewOutlineBringsItsArea) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  FieldUpdate data{.name = "y"};
  data.outline.emplace(kOutline);
  ASSERT_TRUE(svc.update(kField, data).isSuccess());
  EXPECT_EQ(repo.updated->outline->value(), kOutline);
  EXPECT_EQ(repo.updated->area->value(), "12.5000");
}

TEST(FieldService, Update_RemovingTheOutlineKeepsTheAreaOrTakesANewOne) {
  FakeFieldRepo repo;
  repo.currentOutline = kOutline;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  FieldUpdate data{.name = "y"};
  data.outline.emplace(std::nullopt);
  ASSERT_TRUE(svc.update(kField, data).isSuccess());
  EXPECT_FALSE(repo.updated->outline->has_value());
  EXPECT_FALSE(repo.updated->area.has_value());
  data.area.emplace("7");
  ASSERT_TRUE(svc.update(kField, data).isSuccess());
  EXPECT_EQ(repo.updated->area->value(), "7");
}

TEST(FieldService, Update_AnAreaOnlyWithoutAnOutline) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  FieldUpdate data{.name = "y"};
  data.area.emplace("7");
  EXPECT_TRUE(svc.update(kField, data).isSuccess());
  EXPECT_EQ(svc.update(kUnknown, data).getStatusCode(), 404);

  repo.updated.reset();
  repo.currentOutline = kOutline;
  EXPECT_EQ(svc.update(kField, data).getStatusCode(), 400);
  data.outline.emplace(kOutline);
  EXPECT_EQ(svc.update(kField, data).getStatusCode(), 400);
  EXPECT_FALSE(repo.updated.has_value());
}

TEST(FieldService, Update_ABadOutlineChangesNothing) {
  FakeFieldRepo repo;
  FakeFarmValidator farms;
  FieldService svc(repo, farms);
  FieldUpdate data{.name = "y"};
  data.outline.emplace(kCrossed);
  const auto result = svc.update(kField, data);
  EXPECT_EQ(result.getStatusCode(), 400);
  EXPECT_NE(result.getErrorMessage().find("Self-intersection"), std::string::npos);
  EXPECT_FALSE(repo.updated.has_value());
}

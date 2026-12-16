// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "service/SensorReadingService.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

using rdws::sensor::ISensorValidator;
using rdws::sensor::SensorValidation;
using rdws::sensor_reading::ISensorReadingRepository;
using rdws::sensor_reading::ReadingBucket;
using rdws::sensor_reading::SensorReading;
using rdws::sensor_reading::SensorReadingService;

namespace {

constexpr auto kSensor31 = "5f745c54-0b97-46ca-94ae-97b08aeaf2c9"; // internal id 31
constexpr auto kSensor32 = "7e09d17c-88e2-4592-919f-4eeb659e6577"; // internal id 32
constexpr auto kUnknown = "00000000-0000-4000-8000-000000000000";

// sensor_service stand-in: knows sensors 31 and 32
class FakeSensorValidator : public ISensorValidator {
public:
  int statusWhenMissing = 404;

  SensorValidation resolve(const std::string& sensorPublicId) override {
    if (sensorPublicId == kSensor31) {
      return {.found = true, .id = "31"};
    }
    if (sensorPublicId == kSensor32) {
      return {.found = true, .id = "32"};
    }
    return {.found = false, .statusCode = statusWhenMissing, .errorMessage = "gateway down"};
  }
};

// Reading 1000 belongs to sensor 31
class FakeReadingRepo : public ISensorReadingRepository {
public:
  std::optional<std::string> listedSensor;
  std::string listedFrom;
  std::string listedTo;
  int listedLimit = 0;
  int listedBucket = 0;

  std::vector<SensorReading> findBySensorId(const std::string& sensorId, const std::string& from,
                                            const std::string& to, int limit) override {
    listedSensor = sensorId;
    listedFrom = from;
    listedTo = to;
    listedLimit = limit;
    return {};
  }
  std::vector<ReadingBucket> aggregateBySensorId(const std::string& sensorId,
                                                 const std::string& from, const std::string& to,
                                                 int bucketSeconds) override {
    listedSensor = sensorId;
    listedFrom = from;
    listedTo = to;
    listedBucket = bucketSeconds;
    return {{.start = from, .avg = "2.000000", .min = "1.000000", .max = "3.000000", .count = 2}};
  }
  std::optional<SensorReading> findInSensor(const std::string& sensorId,
                                            const std::string& id) override {
    if (sensorId == "31" && id == "1000") {
      return SensorReading{.id = "1000", .sensorId = "31", .value = "21.5"};
    }
    return std::nullopt;
  }
  bool insert(const std::string&, const std::string&, const std::string&, int) override {
    return true;
  }
};

struct Fixture {
  FakeReadingRepo repo;
  FakeSensorValidator sensors;
  SensorReadingService svc{repo, sensors};
};

} // namespace

TEST(SensorReadingService, FindBySensor_ListsByTheInternalId) {
  Fixture f;
  ASSERT_TRUE(f.svc.findBySensor(kSensor31).isSuccess());
  EXPECT_EQ(f.repo.listedSensor, "31"); // sensor_readings is keyed by the internal id
}

TEST(SensorReadingService, FindBySensor_UnknownSensorIs404NotAnEmptyList) {
  Fixture f;
  const auto result = f.svc.findBySensor(kUnknown);
  EXPECT_EQ(result.getStatusCode(), 404);
  EXPECT_NE(result.getErrorMessage().find(kUnknown), std::string::npos);
  EXPECT_FALSE(f.repo.listedSensor.has_value());
}

TEST(SensorReadingService, FindBySensor_SensorServiceDownKeepsItsStatus) {
  Fixture f;
  f.sensors.statusWhenMissing = 503;
  EXPECT_EQ(f.svc.findBySensor(kUnknown).getStatusCode(), 503);
}

TEST(SensorReadingService, FindBySensor_PassesTheBoundsAsGiven) {
  Fixture f;
  ASSERT_TRUE(f.svc.findBySensor(kSensor31, "", "2026-12-01T00:00:00Z").isSuccess());
  EXPECT_EQ(f.repo.listedFrom, "");
  EXPECT_EQ(f.repo.listedTo, "2026-12-01T00:00:00Z");
}

TEST(SensorReadingService, FindBySensor_WithoutLimitUsesTheDefault) {
  Fixture f;
  ASSERT_TRUE(f.svc.findBySensor(kSensor31, "2026-11-01T00:00:00Z", "").isSuccess());
  EXPECT_EQ(f.repo.listedLimit, rdws::sensor_reading::kDefaultReadingLimit);
}

TEST(SensorReadingService, FindBySensor_TakesALimitUpToTheMaximum) {
  Fixture f;
  ASSERT_TRUE(f.svc.findBySensor(kSensor31, "", "", "1").isSuccess());
  EXPECT_EQ(f.repo.listedLimit, 1);
  ASSERT_TRUE(f.svc.findBySensor(kSensor31, "", "", "10000").isSuccess());
  EXPECT_EQ(f.repo.listedLimit, 10000);
}

TEST(SensorReadingService, FindBySensor_InvalidLimitIs400AndReadsNothing) {
  for (const std::string limit : {"abc", "0", "-1", "10001", "+5", " 5", "5 ", "12abc", "1.5",
                                  "99999999999999999999"}) {
    Fixture f;
    const auto result = f.svc.findBySensor(kSensor31, "", "", limit);
    EXPECT_EQ(result.getStatusCode(), 400) << "limit=\"" << limit << "\"";
    EXPECT_FALSE(f.repo.listedSensor.has_value()) << "limit=\"" << limit << "\"";
  }
}

TEST(SensorReadingService, AggregateBySensor_EachBucketSize) {
  const std::vector<std::pair<std::string, int>> sizes = {
      {"5m", 300}, {"15m", 900}, {"1h", 3600}, {"6h", 21600}};
  for (const auto& [bucket, seconds] : sizes) {
    Fixture f;
    const auto result =
        f.svc.aggregateBySensor(kSensor31, "2026-12-01T00:00:00Z", "2026-12-02T00:00:00Z", bucket);
    ASSERT_TRUE(result.isSuccess()) << result.getErrorMessage();
    EXPECT_EQ(result.getData().size(), 1U);
    EXPECT_EQ(f.repo.listedSensor, "31");
    EXPECT_EQ(f.repo.listedFrom, "2026-12-01T00:00:00Z");
    EXPECT_EQ(f.repo.listedTo, "2026-12-02T00:00:00Z");
    EXPECT_EQ(f.repo.listedBucket, seconds);
  }
}

TEST(SensorReadingService, AggregateBySensor_UnknownBucketIs400) {
  for (const std::string bucket : {"", "1d", "60", "1H", "5m ", "0m"}) {
    Fixture f;
    const auto result =
        f.svc.aggregateBySensor(kSensor31, "2026-12-01T00:00:00Z", "2026-12-02T00:00:00Z", bucket);
    EXPECT_EQ(result.getStatusCode(), 400) << "bucket=\"" << bucket << "\"";
    EXPECT_FALSE(f.repo.listedSensor.has_value());
  }
}

TEST(SensorReadingService, AggregateBySensor_MissingOrInvalidBoundIs400) {
  const std::string good = "2026-12-01T00:00:00Z";
  for (const std::string bad :
       {"", "abc", "2026-12-01", "2026-12-01T00:00:00", "2026-12-01T00:00:00+01:00",
        "2026-02-30T00:00:00Z", "2026-13-01T00:00:00Z", "2026-12-01T24:00:00Z",
        "2026-12-01T00:00:60Z", "2026-12-01T00:00:00Z'", "2026-12-01T00:00:00ZZ",
        "2026-12-01T00:00:nanZ", "2026-12-01T00:00:00.1.2Z", "2026-12-01T00:00:00.1234567Z",
        "0000-01-01T00:00:00Z", " 2026-12-01T00:00:00Z", "2026-12- 1T00:00:00Z"}) {
    Fixture f;
    const auto from = f.svc.aggregateBySensor(kSensor31, bad, good, "1h");
    EXPECT_EQ(from.getStatusCode(), 400) << "from=\"" << bad << "\"";
    EXPECT_NE(from.getErrorMessage().find("from is required"), std::string::npos);
    const auto to = f.svc.aggregateBySensor(kSensor31, good, bad, "1h");
    EXPECT_EQ(to.getStatusCode(), 400) << "to=\"" << bad << "\"";
    EXPECT_NE(to.getErrorMessage().find("to is required"), std::string::npos);
    EXPECT_FALSE(f.repo.listedSensor.has_value());
  }
}

TEST(SensorReadingService, AggregateBySensor_TakesFractionsOfASecond) {
  Fixture f;
  EXPECT_TRUE(f.svc
                  .aggregateBySensor(kSensor31, "2026-12-01T00:00:00.000Z",
                                     "2026-12-01T23:59:59.999999Z", "1h")
                  .isSuccess());
}

TEST(SensorReadingService, AggregateBySensor_RangeBackToFrontIs400) {
  Fixture f;
  EXPECT_EQ(
      f.svc.aggregateBySensor(kSensor31, "2026-12-02T00:00:00Z", "2026-12-01T00:00:00Z", "1h")
          .getStatusCode(),
      400);
  EXPECT_TRUE(
      f.svc.aggregateBySensor(kSensor31, "2026-12-01T00:00:00Z", "2026-12-01T00:00:00Z", "1h")
          .isSuccess());
}

TEST(SensorReadingService, AggregateBySensor_UpToTheMostBuckets) {
  // 10000 hours from 2026-01-01T00:00Z end right before 2027-02-21T16:00Z, which opens one more
  Fixture f;
  EXPECT_TRUE(
      f.svc.aggregateBySensor(kSensor31, "2026-01-01T00:00:00Z", "2027-02-21T15:59:59Z", "1h")
          .isSuccess());
  Fixture g;
  const auto result =
      g.svc.aggregateBySensor(kSensor31, "2026-01-01T00:00:00Z", "2027-02-21T16:00:00Z", "1h");
  EXPECT_EQ(result.getStatusCode(), 400);
  EXPECT_NE(result.getErrorMessage().find("10000 buckets of 1h"), std::string::npos);
  EXPECT_FALSE(g.repo.listedSensor.has_value());
}

TEST(SensorReadingService, AggregateBySensor_UnknownSensorIs404) {
  Fixture f;
  EXPECT_EQ(
      f.svc.aggregateBySensor(kUnknown, "2026-12-01T00:00:00Z", "2026-12-02T00:00:00Z", "1h")
          .getStatusCode(),
      404);
  EXPECT_FALSE(f.repo.listedSensor.has_value());
}

TEST(SensorReadingService, FindInSensor_ReadingOfThatSensor) {
  Fixture f;
  const auto result = f.svc.findInSensor(kSensor31, "1000");
  ASSERT_TRUE(result.isSuccess()) << result.getErrorMessage();
  EXPECT_EQ(result.getData().value, "21.5");
}

TEST(SensorReadingService, FindInSensor_ReadingOfAnotherSensorIs404) {
  Fixture f;
  // Reading 1000 is sensor 31's: under sensor 32's path it doesn't exist (the IDOR before)
  EXPECT_EQ(f.svc.findInSensor(kSensor32, "1000").getStatusCode(), 404);
}

TEST(SensorReadingService, FindInSensor_UnknownSensorIs404) {
  Fixture f;
  EXPECT_EQ(f.svc.findInSensor(kUnknown, "1000").getStatusCode(), 404);
}

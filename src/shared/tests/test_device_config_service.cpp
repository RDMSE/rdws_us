// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "service/DeviceConfigService.h"

#include <gtest/gtest.h>
#include <rapidjson/document.h>

#include <functional>
#include <optional>
#include <vector>
#include <string>

using rdws::device_config::DeviceConfig;
using rdws::device_config::DeviceConfigService;
using rdws::device_config::DeviceConfigUpdate;
using rdws::device_config::IDeviceConfigRepository;
using rdws::sensor::ISensorRepository;
using rdws::sensor::Sensor;

namespace {

class FakeRepo : public IDeviceConfigRepository {
public:
  std::optional<DeviceConfig> stored;
  std::optional<std::string> written;

  std::optional<DeviceConfig> findByDevicePublicId(const std::string& /*devicePublicId*/) override {
    return stored;
  }
  std::optional<DeviceConfig> findByDeviceId(const std::string& /*deviceId*/) override {
    return stored;
  }
  // Someone else's change, landing between the service's read and its write
  std::function<void(FakeRepo&)> beforeWrite;
  std::optional<int> update(const std::string& /*deviceId*/,
                            const DeviceConfigUpdate& data) override {
    if (beforeWrite) {
      beforeWrite(*this);
    }
    if (!stored || (data.expectedVersion && *data.expectedVersion != stored->version)) {
      return std::nullopt;
    }
    written = data.configJson;
    return stored->version + 1;
  }
};

// What device_service would answer through the gateway (device.diagnostics)
class FakeDeclaredSource : public rdws::device_config::IDeclaredConfigSource {
public:
  rdws::device_config::DeclaredLookup answer;
  std::optional<std::string> askedFor;
  rdws::device_config::DeclaredLookup declared(const std::string& deviceId) override {
    askedFor = deviceId;
    return answer;
  }
};

// Station 12's public id in these tests
constexpr auto kStation12 = "4884a5f7-0e3a-4976-a1d6-662908f185fa";

// Public ids of device 12's sensors, and of one that belongs to another device
const std::string kTemp = "aaaaaaaa-0000-4000-8000-000000000031";
const std::string kHumidity = "aaaaaaaa-0000-4000-8000-000000000032";
const std::string kPress = "aaaaaaaa-0000-4000-8000-000000000033";
const std::string kElsewhere = "aaaaaaaa-0000-4000-8000-000000000099";

// Sensors of device 12: 31 temperature, 32 humidity, 33 pressure. Listed by the device's public
// id. The config is stored with the internal ids and shown with the public ones.
class FakeSensorRepo : public ISensorRepository {
public:
  std::vector<Sensor> findAll(const std::string& devicePublicId) override {
    if (devicePublicId != kStation12) {
      return {};
    }
    return {sensor("31", kTemp, "temperature"), sensor("32", kHumidity, "humidity"),
            sensor("33", kPress, "pressure")};
  }
  std::vector<Sensor> findInDevices(const std::vector<std::string>&) override { return {}; }
  std::optional<Sensor> findById(const std::string&) override { return std::nullopt; }
  std::optional<Sensor> findByPublicId(const std::string&) override { return std::nullopt; }
  std::string create(const rdws::sensor::SensorCreate&) override { return {}; }
  bool update(const std::string&, const rdws::sensor::SensorUpdate&) override { return false; }
  bool remove(const std::string&) override { return false; }

private:
  static Sensor sensor(const std::string& id, const std::string& publicId,
                       const std::string& type) {
    Sensor s;
    s.id = id;
    s.publicId = publicId;
    s.deviceId = "12";
    s.type = type;
    return s;
  }
};

DeviceConfig device(const std::string& type, bool simulated, const std::string& config = "{}") {
  DeviceConfig c;
  c.deviceId = "12";
  c.devicePublicId = kStation12;
  c.config = config;
  c.version = 1;
  c.deviceType = type;
  c.isSimulated = simulated;
  return c;
}

} // namespace

TEST(DeviceConfigService, WeatherStation_ValidConfigIsStored) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto result = svc.update(
      "12", {.configJson = R"({"agg_window_s":600,"onboard":[
               {"chan":"temp","sensor_id":")" + kTemp + R"("}]})",
             .updatedBy = "test"});

  EXPECT_TRUE(result.isSuccess()) << result.getErrorMessage();
  ASSERT_TRUE(repo.written);
}

TEST(DeviceConfigService, WeatherStation_UnknownKeyRejected) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto result =
      svc.update("12", {.configJson = R"({"agg_windows":600})", .updatedBy = "test"});

  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 400);
  EXPECT_FALSE(repo.written); // nothing stored
}

TEST(DeviceConfigService, WeatherStation_ValidatesTheMergedResult) {
  FakeRepo repo;
  // Already invalid in the DB (e.g. from before V12): a patch that doesn't touch the bad
  // key still yields an invalid merged config, so it's rejected.
  repo.stored = device("weather_station", false, R"({"bogus":1})");
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  EXPECT_FALSE(svc.update("12", {.configJson = R"({"agg_window_s":600})", .updatedBy = "t"})
                   .isSuccess());
  // Removing it with a merge-patch null fixes it.
  EXPECT_TRUE(svc.update("12", {.configJson = R"({"bogus":null})", .updatedBy = "t"})
                  .isSuccess());
}

TEST(DeviceConfigService, WeatherStation_OutOfRangeRejected) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  EXPECT_FALSE(svc.update("12", {.configJson = R"({"agg_window_s":5})", .updatedBy = "t"})
                   .isSuccess());
  EXPECT_FALSE(svc.update("12", {.configJson = R"({"onboard":[{"chan":"press","enabled":true}]})",
                                 .updatedBy = "t"})
                   .isSuccess());
}

TEST(DeviceConfigService, SimulatedWeatherStation_NotValidated) {
  FakeRepo repo;
  repo.stored = device("weather_station", true);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  EXPECT_TRUE(svc.update("9", {.configJson = R"({"sampling_interval_s":30})", .updatedBy = "t"})
                  .isSuccess());
}

TEST(DeviceConfigService, OtherTypes_NotValidated) {
  FakeRepo repo;
  repo.stored = device("single_sensor", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  EXPECT_TRUE(svc.update("5", {.configJson = R"({"anything":true})", .updatedBy = "t"})
                  .isSuccess());
}

TEST(DeviceConfigService, WeatherStation_ChipNameNotAccepted) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  // onboard[] names the quantity only; the chip is a firmware detail
  EXPECT_FALSE(svc.update("12", {.configJson = R"({"onboard":[{"source":"hts221",
                                   "chan":"temp","sensor_id":")" + kTemp + R"("}]})",
                                 .updatedBy = "t"})
                   .isSuccess());
}

TEST(DeviceConfigService, WeatherStation_EnabledFlag) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  EXPECT_TRUE(svc.update("12", {.configJson = R"({"onboard":[
                                  {"chan":"temp","sensor_id":")" + kTemp + R"(","enabled":false},
                                  {"chan":"press","sensor_id":")" + kPress + R"("}]})",
                                .updatedBy = "t"})
                  .isSuccess());
  EXPECT_FALSE(svc.update("12", {.configJson = R"({"onboard":[
                                   {"chan":"temp","sensor_id":")" + kTemp + R"(","enabled":"no"}]})",
                                 .updatedBy = "t"})
                   .isSuccess());
}

TEST(DeviceConfigService, WeatherStation_SwappedSensorIdsRejected) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  // press -> 32 (humidity) and humidity -> 33 (pressure): the mix-up seen in QA
  const auto result = svc.update("12", {.configJson = R"({"onboard":[
                                          {"chan":"temp","sensor_id":")" + kTemp + R"("},
                                          {"chan":"press","sensor_id":")" + kHumidity + R"("},
                                          {"chan":"humidity","sensor_id":")" + kPress + R"("}]})",
                                        .updatedBy = "t"});
  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 400);
  EXPECT_NE(result.getErrorMessage().find("sensor " + kHumidity +
                                          " is humidity, chan press needs pressure"),
            std::string::npos)
      << result.getErrorMessage();
  EXPECT_FALSE(repo.written);
}

TEST(DeviceConfigService, WeatherStation_SensorOfAnotherDeviceRejected) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto result = svc.update(
      "12", {.configJson = R"({"onboard":[{"chan":"temp","sensor_id":")" + kElsewhere +
                           R"("}]})",
             .updatedBy = "t"});
  EXPECT_FALSE(result.isSuccess());
  // The device by its public id: the error goes back to the API client
  EXPECT_NE(result.getErrorMessage().find("sensor " + kElsewhere + " is not a sensor of device " +
                                          kStation12),
            std::string::npos)
      << result.getErrorMessage();
}

TEST(DeviceConfigService, WeatherStation_DisabledChannelStillChecked) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  // a disabled channel keeps its sensor_id for later, so it must be right too
  EXPECT_FALSE(svc.update("12", {.configJson = R"({"onboard":[
                                   {"chan":"press","sensor_id":")" + kTemp + R"(","enabled":false}]})",
                                 .updatedBy = "t"})
                   .isSuccess());
}

namespace {

// A station with the three channels, ready to take triggers through a merge patch
constexpr char kStation[] =
    R"({"agg_window_s":600,"onboard":[{"chan":"temp","sensor_id":31},)"
    R"({"chan":"humidity","sensor_id":32},{"chan":"press","sensor_id":33,"enabled":false}]})";

bool acceptsTriggers(const std::string& triggers, std::string* error = nullptr,
                     const std::string& base = kStation) {
  FakeRepo repo;
  repo.stored = device("weather_station", false, base);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);
  const auto result =
      svc.update("12", {.configJson = R"({"triggers":)" + triggers + "}", .updatedBy = "t"});
  if (error != nullptr) {
    *error = result.getErrorMessage();
  }
  return result.isSuccess();
}

} // namespace

TEST(DeviceConfigService, Triggers_LevelAndTrendAccepted) {
  EXPECT_TRUE(acceptsTriggers(R"([{"chan":"temp","op":"lt","thr":5.0}])"));
  EXPECT_TRUE(acceptsTriggers(R"([{"chan":"temp","op":"lte","thr":-2.5,"hys":1}])"));
  EXPECT_TRUE(acceptsTriggers(R"([{"chan":"humidity","op":"rise","thr":10,"win_s":3600}])"));
}

TEST(DeviceConfigService, Triggers_ShapeRejected) {
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"eq","thr":5}])"));          // unknown op
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"lt"}])"));                  // no thr
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"lt","thr":5,"hys":-1}])")); // hys < 0
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"wind","op":"lt","thr":5}])"));          // unknown chan
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"lt","thr":5,"x":1}])"));    // unknown key
}

TEST(DeviceConfigService, Triggers_WinSOnlyOnTrendOperators) {
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"fall","thr":2}])"));
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"lt","thr":5,"win_s":600}])"));
}

TEST(DeviceConfigService, Triggers_TrendThresholdMustBePositive) {
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"fall","thr":0,"win_s":600}])"));
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"rise","thr":-1,"win_s":600}])"));
}

TEST(DeviceConfigService, Triggers_AtMostEight) {
  std::string rules = "[";
  for (int i = 0; i < 9; ++i) {
    rules += std::string(i > 0 ? "," : "") + R"({"chan":"temp","op":"lt","thr":5})";
  }
  EXPECT_FALSE(acceptsTriggers(rules + "]"));
}

TEST(DeviceConfigService, Triggers_ChannelMustBeSampled) {
  std::string error;
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"press","op":"lt","thr":90}])", &error)); // disabled
  EXPECT_NE(error.find("triggers[0]"), std::string::npos);
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"lt","thr":5}])", nullptr, "{}"));
}

TEST(DeviceConfigService, Triggers_WinSMustBeMultipleOfTheWindow) {
  EXPECT_TRUE(acceptsTriggers(R"([{"chan":"temp","op":"fall","thr":2,"win_s":10800}])"));
  std::string error;
  EXPECT_FALSE(acceptsTriggers(R"([{"chan":"temp","op":"fall","thr":2,"win_s":900}])", &error));
  EXPECT_NE(error.find("multiple of agg_window_s"), std::string::npos);
}

TEST(DeviceConfigService, Triggers_WindowDefaultsTo600WithoutTheKey) {
  constexpr char kNoWindow[] = R"({"onboard":[{"chan":"temp","sensor_id":31}]})";
  EXPECT_TRUE(
      acceptsTriggers(R"([{"chan":"temp","op":"fall","thr":2,"win_s":1200}])", nullptr, kNoWindow));
  EXPECT_FALSE(
      acceptsTriggers(R"([{"chan":"temp","op":"fall","thr":2,"win_s":300}])", nullptr, kNoWindow));
}

TEST(DeviceConfigService, Triggers_ChangingTheWindowRevalidatesStoredRules) {
  FakeRepo repo;
  repo.stored = device("weather_station", false,
                       R"({"agg_window_s":600,"onboard":[{"chan":"temp","sensor_id":31}],)"
                       R"("triggers":[{"chan":"temp","op":"fall","thr":2,"win_s":1200}]})");
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);
  EXPECT_FALSE(
      svc.update("12", {.configJson = R"({"agg_window_s":900})", .updatedBy = "t"}).isSuccess());
  EXPECT_FALSE(repo.written.has_value());
  EXPECT_TRUE(
      svc.update("12", {.configJson = R"({"agg_window_s":300})", .updatedBy = "t"}).isSuccess());
}

TEST(DeviceConfigService, SimulatedStation_TriggersNotValidated) {
  FakeRepo repo;
  repo.stored = device("weather_station", true);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);
  EXPECT_TRUE(
      svc.update("12", {.configJson = R"({"triggers":"anything"})", .updatedBy = "t"}).isSuccess());
}

// ─── Sensor ids: public in the API, internal in the stored config ────────────

namespace {

constexpr char kStoredStation[] =
    R"({"agg_window_s":600,"onboard":[{"chan":"temp","sensor_id":31},)"
    R"({"chan":"press","sensor_id":33,"enabled":false}]})";

void expectSameJson(const std::string& actual, const std::string& expected) {
  rapidjson::Document a;
  rapidjson::Document b;
  a.Parse(actual.c_str());
  b.Parse(expected.c_str());
  EXPECT_TRUE(a == b) << actual << "\nexpected: " << expected;
}

} // namespace

TEST(DeviceConfigSensorIds, ShownByPublicIdAndStoredByNumber) {
  FakeRepo repo;
  repo.stored = device("weather_station", false, kStoredStation);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto shown = svc.findByDevicePublicId(kStation12);
  ASSERT_TRUE(shown);
  expectSameJson(shown->config, R"({"agg_window_s":600,"onboard":[{"chan":"temp","sensor_id":")" +
                                    kTemp + R"("},{"chan":"press","sensor_id":")" + kPress +
                                    R"(","enabled":false}]})");

  // What the station is sent
  const auto stored = svc.findStored(kStation12);
  ASSERT_TRUE(stored);
  EXPECT_EQ(stored->config, kStoredStation);
}

TEST(DeviceConfigSensorIds, SendingBackWhatWasReadChangesNothing) {
  FakeRepo repo;
  repo.stored = device("weather_station", false, kStoredStation);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto shown = svc.findByDevicePublicId(kStation12);
  ASSERT_TRUE(shown);
  const auto result = svc.update(kStation12, {.configJson = shown->config, .updatedBy = "t"});
  ASSERT_TRUE(result.isSuccess()) << result.getErrorMessage();
  ASSERT_TRUE(repo.written);
  expectSameJson(*repo.written, kStoredStation);
}

TEST(DeviceConfigSensorIds, PatchOfAnotherKeyKeepsTheNumbers) {
  FakeRepo repo;
  repo.stored = device("weather_station", false, kStoredStation);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  ASSERT_TRUE(svc.update(kStation12, {.configJson = R"({"agg_window_s":300})", .updatedBy = "t"})
                  .isSuccess());
  ASSERT_TRUE(repo.written);
  expectSameJson(*repo.written, R"({"agg_window_s":300,"onboard":[{"chan":"temp","sensor_id":31},)"
                                R"({"chan":"press","sensor_id":33,"enabled":false}]})");
}

TEST(DeviceConfigSensorIds, UpperCaseUuidAccepted) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto result = svc.update(
      kStation12,
      {.configJson =
           R"({"onboard":[{"chan":"temp","sensor_id":"AAAAAAAA-0000-4000-8000-000000000031"}]})",
       .updatedBy = "t"});
  ASSERT_TRUE(result.isSuccess()) << result.getErrorMessage();
  expectSameJson(*repo.written, R"({"onboard":[{"chan":"temp","sensor_id":31}]})");
}

TEST(DeviceConfigSensorIds, NumberOrMalformedIdRejected) {
  for (const std::string id : {"31", "\"31\"", "\"not-a-uuid\"", "null", "{}"}) {
    FakeRepo repo;
    repo.stored = device("weather_station", false);
    FakeSensorRepo sensors;
    FakeDeclaredSource declared;
    DeviceConfigService svc(repo, sensors, declared);

    const auto result = svc.update(
        kStation12, {.configJson = R"({"onboard":[{"chan":"temp","sensor_id":)" + id + "}]}",
                     .updatedBy = "t"});
    EXPECT_EQ(result.getStatusCode(), 400) << id;
    EXPECT_FALSE(repo.written) << id;
  }
}

// The sensor was deleted after the config was written
TEST(DeviceConfigSensorIds, MissingSensorIsNullAndMustBeReplaced) {
  FakeRepo repo;
  repo.stored = device("weather_station", false, R"({"onboard":[{"chan":"temp","sensor_id":77}]})");
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto shown = svc.findByDevicePublicId(kStation12);
  ASSERT_TRUE(shown);
  expectSameJson(shown->config, R"({"onboard":[{"chan":"temp","sensor_id":null}]})");

  const auto refused =
      svc.update(kStation12, {.configJson = R"({"agg_window_s":300})", .updatedBy = "t"});
  EXPECT_EQ(refused.getStatusCode(), 400);
  EXPECT_EQ(refused.getErrorMessage().find("77"), std::string::npos) << refused.getErrorMessage();
  EXPECT_TRUE(svc.update(kStation12, {.configJson = R"({"onboard":[{"chan":"temp","sensor_id":")" +
                                                    kTemp + R"("}]})",
                                      .updatedBy = "t"})
                  .isSuccess());
}

TEST(DeviceConfigSensorIds, OtherDevicesKeepTheirConfigUntouched) {
  constexpr char kFree[] = R"({"onboard":[{"sensor_id":31}]})";
  FakeRepo repo;
  repo.stored = device("weather_station", true, kFree);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  EXPECT_EQ(svc.findByDevicePublicId(kStation12)->config, kFree);
  ASSERT_TRUE(svc.update(kStation12, {.configJson = kFree, .updatedBy = "t"}).isSuccess());
  expectSameJson(*repo.written, kFree);
}

// ─── Version check ───────────────────────────────────────────────────────────

TEST(DeviceConfigVersion, MatchingOrAbsentVersionIsWritten) {
  for (const std::optional<int> sent : {std::optional<int>{}, std::optional<int>{7}}) {
    FakeRepo repo;
    repo.stored = device("weather_station", false);
    repo.stored->version = 7;
    FakeSensorRepo sensors;
    FakeDeclaredSource declared;
    DeviceConfigService svc(repo, sensors, declared);

    const auto result = svc.update(kStation12, {.configJson = R"({"agg_window_s":300})",
                                                .updatedBy = "t",
                                                .expectedVersion = sent});
    ASSERT_TRUE(result.isSuccess()) << result.getErrorMessage();
    EXPECT_EQ(result.version, 8);
    EXPECT_TRUE(repo.written);
  }
}

// Even an invalid patch is a conflict first: it was written against another config
TEST(DeviceConfigVersion, StaleVersionIsAConflict) {
  for (const std::string patch : {R"({"agg_window_s":300})", R"({"bogus":1})"}) {
    FakeRepo repo;
    repo.stored = device("weather_station", false);
    repo.stored->version = 7;
    FakeSensorRepo sensors;
    FakeDeclaredSource declared;
    DeviceConfigService svc(repo, sensors, declared);

    const auto result =
        svc.update(kStation12, {.configJson = patch, .updatedBy = "t", .expectedVersion = 6});
    EXPECT_EQ(result.getStatusCode(), 409);
    EXPECT_EQ(result.version, 7);
    EXPECT_FALSE(repo.written);
  }
}

TEST(DeviceConfigVersion, ChangeBetweenReadAndWriteIsAConflict) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  repo.stored->version = 7;
  repo.beforeWrite = [](FakeRepo& r) { r.stored->version = 8; };
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  const auto result = svc.update(
      kStation12,
      {.configJson = R"({"agg_window_s":300})", .updatedBy = "t", .expectedVersion = 7});
  EXPECT_EQ(result.getStatusCode(), 409);
  EXPECT_EQ(result.version, 8);
  EXPECT_FALSE(repo.written);
}

TEST(DeviceConfigVersion, DeviceDeletedBeforeTheWriteIs404) {
  for (const std::optional<int> sent : {std::optional<int>{}, std::optional<int>{1}}) {
    FakeRepo repo;
    repo.stored = device("weather_station", false);
    repo.beforeWrite = [](FakeRepo& r) { r.stored.reset(); };
    FakeSensorRepo sensors;
    FakeDeclaredSource declared;
    DeviceConfigService svc(repo, sensors, declared);

    const auto result = svc.update(kStation12, {.configJson = R"({"agg_window_s":300})",
                                                .updatedBy = "t",
                                                .expectedVersion = sent});
    EXPECT_EQ(result.getStatusCode(), 404);
    EXPECT_FALSE(result.version);
  }
}

// ─── Config status (GET /devices/{id}/config/status) ─────────────────────────

TEST(ConfigState, FourStates) {
  using rdws::device_config::configState;
  EXPECT_EQ(configState(24, std::nullopt, std::nullopt), "unknown");
  EXPECT_EQ(configState(24, 24, std::nullopt), "applied");
  EXPECT_EQ(configState(24, 23, 24), "rejected");
  EXPECT_EQ(configState(24, 23, std::nullopt), "pending");
}

// cfg_rej names the version it refused: an older refusal doesn't reject the current one.
TEST(ConfigState, OlderRejectionMeansPending) {
  EXPECT_EQ(rdws::device_config::configState(25, 23, 24), "pending");
}

TEST(DeviceConfigService, Status_FromTheLatestDeclaration) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  repo.stored->version = 24;
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  declared.answer.declared = rdws::device_config::DeclaredConfig{
      .declared = 23, .rejected = 24, .declaredAt = "2026-11-11T09:00:00Z"};
  DeviceConfigService svc(repo, sensors, declared);

  const auto result = svc.status("12");
  ASSERT_TRUE(result.isSuccess());
  const auto& status = result.getData();
  EXPECT_EQ(status.version, 24);
  EXPECT_EQ(status.declared, 23);
  EXPECT_EQ(status.rejected, 24);
  EXPECT_EQ(status.declaredAt, "2026-11-11T09:00:00Z");
  EXPECT_EQ(status.state, "rejected");
}

TEST(DeviceConfigService, Status_AsksDeviceServiceByThePublicId) {
  FakeRepo repo;
  repo.stored = device("weather_station", false); // internal device id 12
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);

  constexpr auto kDevice = "4884a5f7-0e3a-4976-a1d6-662908f185fa";
  ASSERT_TRUE(svc.status(kDevice).isSuccess());
  EXPECT_EQ(declared.askedFor, kDevice); // device.diagnostics takes the UUID, not "12"
}

TEST(DeviceConfigService, Status_NeverDeclaredIsUnknown) {
  FakeRepo repo;
  repo.stored = device("weather_station", true);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared; // 200, nothing declared
  DeviceConfigService svc(repo, sensors, declared);

  const auto result = svc.status("12");
  ASSERT_TRUE(result.isSuccess());
  EXPECT_FALSE(result.getData().declared.has_value());
  EXPECT_TRUE(result.getData().declaredAt.empty());
  EXPECT_EQ(result.getData().state, "unknown");
}

TEST(DeviceConfigService, Status_UnknownDeviceIs404) {
  FakeRepo repo; // no stored config
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  DeviceConfigService svc(repo, sensors, declared);
  const auto result = svc.status("999");
  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 404);
}

// Gateway down or timeout must not read as "never declared"
TEST(DeviceConfigService, Status_LookupFailurePassesThrough) {
  FakeRepo repo;
  repo.stored = device("weather_station", false);
  FakeSensorRepo sensors;
  FakeDeclaredSource declared;
  declared.answer.statusCode = 503;
  declared.answer.errorMessage = "Not connected to gateway";
  DeviceConfigService svc(repo, sensors, declared);

  const auto result = svc.status("12");
  EXPECT_FALSE(result.isSuccess());
  EXPECT_EQ(result.getStatusCode(), 503);
}

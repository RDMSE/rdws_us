// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

// Rollouts end to end over fakes (Plano_OTA.md O17): creating, releasing a wave at a time, the stop
// on a rejection, saving what the evaluation found.

#include "service/FirmwareRolloutService.h"

#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

using namespace rdws::firmware;
using namespace std::chrono_literals;
using rdws::database::DatabaseError;

namespace {

constexpr auto kImage = "11111111-1111-4111-8111-111111111111";
constexpr auto kBench = "22222222-2222-4222-8222-222222222222";
constexpr auto kCanary = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
constexpr auto kSecond = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
constexpr auto kUnknown = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";
constexpr auto kBuild = "88617c1940aa8b12";
constexpr auto kOldBuild = "72f575bdff9e4d9c";
constexpr auto kClass = "ef76f59e-3be9-481e-9223-71239633d8e3";

const RolloutTime kT0{std::chrono::sys_days{std::chrono::year{2026} / 12 / 4}};

class FakeFirmware : public IFirmwareRepository {
public:
  std::map<std::string, FirmwareImage> images;   // by public id
  std::map<std::string, DeviceFirmware> devices; // by public id

  std::vector<FirmwareImage> findImages() override { return {}; }
  std::optional<FirmwareImage> findImage(const std::string& id) override {
    const auto it = images.find(id);
    return it == images.end() ? std::nullopt : std::optional(it->second);
  }
  std::optional<FirmwareImage> findImageByIdentity(const std::string&,
                                                   const std::string&) override {
    return std::nullopt;
  }
  std::string createImage(const FirmwareImageCreate&) override { return ""; }
  bool withdrawImage(const std::string&, const std::string&) override { return false; }
  std::optional<DeviceFirmware> findDevice(const std::string& id) override {
    const auto it = devices.find(id);
    return it == devices.end() ? std::nullopt : std::optional(it->second);
  }
  bool setOtaEnabled(const std::string&, bool, const std::string&) override { return true; }
  void setTarget(const std::string&, const std::optional<std::string>&, bool,
                 const std::string&) override {}
  std::optional<int> retryTarget(const std::string&) override { return std::nullopt; }

  // What set_firmware_target does to a device of a released wave
  void target(const std::string& deviceId, const std::string& imageId) {
    for (auto& [publicId, device] : devices) {
      if (device.deviceId != deviceId) {
        continue;
      }
      for (const auto& [id, image] : images) {
        if (image.id == imageId) {
          device.target = DeviceFirmware::Target{.image = image, .attempt = 1};
        }
      }
    }
  }
};

class FakeRollouts : public IFirmwareRolloutRepository {
public:
  explicit FakeRollouts(FakeFirmware& firmware, RolloutTime& now)
      : firmware_(firmware), now_(now) {}

  std::optional<Rollout> stored;
  std::vector<RolloutMember> members;
  std::vector<std::vector<std::string>> createdWaves; // internal ids
  std::map<std::string, std::string> activeOf;        // device id → rollout public id
  std::optional<std::string> throwOnWrite;            // SQLSTATE
  bool loseTheEndRace = false;
  int ends = 0;

  std::string createRollout(const RolloutCreate& data) override {
    if (throwOnWrite) {
      throw DatabaseError("refused", *throwOnWrite);
    }
    createdWaves = data.waves;
    Rollout r{.id = "5", .publicId = "r-5", .allowBench = data.allowBench,
              .soak = std::chrono::seconds{data.soakSeconds}, .createdBy = data.createdBy};
    for (const auto& [publicId, image] : firmware_.images) {
      if (image.id == data.imageId) {
        r.image.publicId = publicId;
      }
    }
    members.clear();
    for (size_t w = 0; w < data.waves.size(); ++w) {
      r.waves.push_back({.ordinal = static_cast<int>(w + 1)});
      for (const auto& id : data.waves[w]) {
        for (const auto& [publicId, device] : firmware_.devices) {
          if (device.deviceId == id) {
            members.push_back({.wave = static_cast<int>(w + 1), .devicePublicId = publicId});
          }
        }
      }
    }
    stored = r;
    return r.publicId;
  }
  std::optional<Rollout> findRollout(const std::string& id) override {
    return stored && stored->publicId == id ? stored : std::nullopt;
  }
  std::vector<Rollout> findRollouts() override {
    return stored ? std::vector{*stored} : std::vector<Rollout>{};
  }
  std::vector<RolloutMember> findMembers(const std::string&) override { return members; }
  std::optional<std::string> findActiveRolloutOf(const std::string& deviceId) override {
    const auto it = activeOf.find(deviceId);
    return it == activeOf.end() ? std::nullopt : std::optional(it->second);
  }
  void releaseWave(const std::string&, int ordinal, const std::string& by) override {
    if (throwOnWrite) {
      throw DatabaseError("refused", *throwOnWrite);
    }
    auto& wave = stored->waves[static_cast<size_t>(ordinal - 1)];
    wave.releasedAt = now_;
    wave.releasedBy = by;
    for (const auto& m : members) {
      if (m.wave == ordinal) {
        firmware_.target(firmware_.devices[m.devicePublicId].deviceId, stored->image.id.empty()
                                                                           ? imageId()
                                                                           : stored->image.id);
      }
    }
  }
  bool endRollout(const std::string&, RolloutState state, const std::string& reason,
                  const std::string& by) override {
    ends++;
    if (loseTheEndRace) {
      stored->state = RolloutState::Stopped;
      stored->stopReason = "stopped by someone else";
      return false;
    }
    if (stored->state != RolloutState::Active) {
      return false;
    }
    stored->state = state;
    stored->stopReason = reason;
    stored->endedBy = by;
    return true;
  }

private:
  FakeFirmware& firmware_;
  RolloutTime& now_;

  std::string imageId() const { return firmware_.images.at(stored->image.publicId).id; }
};

class FakeDeclared : public IDeclaredFirmwareSource {
public:
  std::map<std::string, DeclaredFirmware> declared;
  std::map<std::string, std::string> firstSeen; // device → time
  int failWith = 200;
  std::vector<std::string> sinceAsked;

  DeclaredFirmwareLookup declaredFirmware(const std::string& device) override {
    if (failWith != 200) {
      return {.statusCode = failWith, .errorMessage = "device_service unavailable", .declared = {}};
    }
    const auto it = declared.find(device);
    return {.statusCode = 200,
            .errorMessage = "",
            .declared = it == declared.end() ? std::nullopt : std::optional(it->second)};
  }
  FirstDeclarationLookup firstDeclared(const std::string& device, const std::string&,
                                       const std::string& since) override {
    sinceAsked.push_back(since);
    const auto it = firstSeen.find(device);
    return {.statusCode = 200,
            .errorMessage = "",
            .firstSeen = it == firstSeen.end() ? std::nullopt : std::optional(it->second)};
  }
};

class FirmwareRolloutServiceTest : public ::testing::Test {
protected:
  RolloutTime now = kT0;
  FakeFirmware firmware;
  FakeRollouts rollouts{firmware, now};
  FakeDeclared declared;
  FirmwareRolloutService svc{firmware, rollouts, declared, [this] { return now; }};

  void SetUp() override {
    firmware.images[kImage] = FirmwareImage{
        .id = "10", .publicId = kImage, .buildId = kBuild, .boardClass = kClass, .variant = "field"};
    firmware.images[kBench] = FirmwareImage{.id = "11",
                                            .publicId = kBench,
                                            .buildId = "0000000000000001",
                                            .boardClass = kClass,
                                            .variant = "bench"};
    for (const auto& [publicId, id] : {std::pair{kCanary, "1"}, std::pair{kSecond, "2"}}) {
      firmware.devices[publicId] =
          DeviceFirmware{.deviceId = id, .devicePublicId = publicId, .otaEnabled = true};
      declared.declared[publicId] = DeclaredFirmware{.build = kOldBuild, .boardClass = kClass};
    }
  }

  RolloutRequest request(int soak = 86400) {
    return {.imagePublicId = kImage, .waves = {{kCanary}, {kSecond}}, .soakSeconds = soak};
  }

  // The device runs the image since `at`, as device_service would tell
  void runs(const std::string& device, RolloutTime at) {
    declared.declared[device].build = kBuild;
    declared.firstSeen[device] = formatUtc(at);
  }
};

} // namespace

TEST(RolloutTime, FormatsAndParsesUtcSeconds) {
  const auto t = kT0 + 13h + 5min + 9s;
  EXPECT_EQ(formatUtc(t), "2026-12-04T13:05:09Z");
  EXPECT_EQ(parseUtc("2026-12-04T13:05:09Z"), t);
  EXPECT_FALSE(parseUtc("2026-02-30T00:00:00Z").has_value());
  EXPECT_FALSE(parseUtc("2026-12-04 13:05:09").has_value());
}

TEST_F(FirmwareRolloutServiceTest, Create_RefusesABadRequest) {
  auto r = request(-1);
  EXPECT_EQ(svc.create(r, "admin").getStatusCode(), 400);
  r = request(kMaxRolloutSoakSeconds + 1);
  EXPECT_EQ(svc.create(r, "admin").getStatusCode(), 400);
  r = request();
  r.waves = {};
  EXPECT_EQ(svc.create(r, "admin").getStatusCode(), 400);
  r.waves = {{kCanary}, {}};
  EXPECT_EQ(svc.create(r, "admin").getStatusCode(), 400);
  r.waves = {{kCanary}, {kSecond, kCanary}};
  const auto repeated = svc.create(r, "admin");
  EXPECT_EQ(repeated.getStatusCode(), 400);
  EXPECT_NE(repeated.getErrorMessage().find(kCanary), std::string::npos);
  EXPECT_FALSE(rollouts.stored.has_value());
}

TEST_F(FirmwareRolloutServiceTest, Create_ChecksTheImageAndTheDevices) {
  auto r = request();
  r.imagePublicId = kUnknown;
  EXPECT_EQ(svc.create(r, "admin").getStatusCode(), 404);

  r = request();
  r.imagePublicId = kBench;
  EXPECT_EQ(svc.create(r, "admin").getStatusCode(), 409); // bench without allowBench

  firmware.images[kImage].withdrawnAt = "2026-12-01";
  EXPECT_EQ(svc.create(request(), "admin").getStatusCode(), 409);
  firmware.images[kImage].withdrawnAt.clear();

  r = request();
  r.waves = {{kCanary}, {kUnknown}};
  EXPECT_EQ(svc.create(r, "admin").getStatusCode(), 404);

  rollouts.activeOf["2"] = "r-other";
  auto busy = svc.create(request(), "admin");
  EXPECT_EQ(busy.getStatusCode(), 409);
  EXPECT_NE(busy.getErrorMessage().find("r-other"), std::string::npos);
  rollouts.activeOf.clear();

  declared.declared[kSecond].boardClass = "8a4b6d65-0647-47df-ae44-bd64f3a6fd17";
  EXPECT_EQ(svc.create(request(), "admin").getStatusCode(), 409);
  EXPECT_FALSE(rollouts.stored.has_value());
}

TEST_F(FirmwareRolloutServiceTest, Create_NothingReleased) {
  declared.declared[kSecond].boardClass.reset();
  const auto created = svc.create(request(), "admin");
  ASSERT_TRUE(created.isSuccess()) << created.getErrorMessage();
  EXPECT_EQ(created.getStatusCode(), 201);
  const auto& view = created.getData();
  EXPECT_EQ(rollouts.createdWaves, (std::vector<std::vector<std::string>>{{"1"}, {"2"}}));
  EXPECT_EQ(view.rollout.image.buildId, kBuild);
  EXPECT_EQ(view.evaluation.nextWave, 1);
  EXPECT_TRUE(view.evaluation.canRelease);
  ASSERT_EQ(view.warnings.size(), 1u); // the second doesn't declare its class
  EXPECT_NE(view.warnings[0].find(kSecond), std::string::npos);
  EXPECT_FALSE(firmware.devices[kCanary].target.has_value());
}

TEST_F(FirmwareRolloutServiceTest, Create_LostRace_Conflict) {
  rollouts.throwOnWrite = "23514";
  EXPECT_EQ(svc.create(request(), "admin").getStatusCode(), 409);
}

TEST_F(FirmwareRolloutServiceTest, Release_OneWaveAtATime_AfterTheSoak) {
  ASSERT_TRUE(svc.create(request(), "admin").isSuccess());

  auto released = svc.release("r-5", "admin");
  ASSERT_TRUE(released.isSuccess()) << released.getErrorMessage();
  EXPECT_EQ(firmware.devices[kCanary].target->image.id, "10");
  EXPECT_FALSE(firmware.devices[kSecond].target.has_value());
  EXPECT_EQ(released.getData().evaluation.nextWave, 2);
  EXPECT_FALSE(released.getData().evaluation.canRelease);

  // The canary took it an hour later: wave 2 waits out the soak
  runs(kCanary, kT0 + 1h);
  now = kT0 + 24h;
  const auto early = svc.release("r-5", "admin");
  EXPECT_EQ(early.getStatusCode(), 409);
  EXPECT_NE(early.getErrorMessage().find(kCanary), std::string::npos);
  EXPECT_EQ(declared.sinceAsked.back(), "2026-12-04T00:00:00Z"); // from the wave's release
  EXPECT_FALSE(firmware.devices[kSecond].target.has_value());

  now = kT0 + 25h;
  released = svc.release("r-5", "admin");
  ASSERT_TRUE(released.isSuccess()) << released.getErrorMessage();
  EXPECT_EQ(firmware.devices[kSecond].target->image.id, "10");
  EXPECT_FALSE(released.getData().evaluation.nextWave.has_value());

  EXPECT_EQ(svc.release("r-5", "admin").getStatusCode(), 409); // nothing left to release
}

TEST_F(FirmwareRolloutServiceTest, Release_LostRace_Conflict) {
  ASSERT_TRUE(svc.create(request(), "admin").isSuccess());
  rollouts.throwOnWrite = "23514";
  EXPECT_EQ(svc.release("r-5", "admin").getStatusCode(), 409);
}

TEST_F(FirmwareRolloutServiceTest, Rejection_StopsAndIsSaved) {
  ASSERT_TRUE(svc.create(request(0), "admin").isSuccess());
  ASSERT_TRUE(svc.release("r-5", "admin").isSuccess());
  declared.declared[kCanary].rejected = std::string(kBuild) + "/1/boot";

  const auto read = svc.get("r-5");
  ASSERT_TRUE(read.isSuccess());
  EXPECT_EQ(read.getData().rollout.state, RolloutState::Stopped);
  EXPECT_EQ(rollouts.stored->state, RolloutState::Stopped);
  EXPECT_EQ(rollouts.stored->endedBy, FirmwareRolloutService::kSystemActor);
  EXPECT_NE(rollouts.stored->stopReason.find(kCanary), std::string::npos);

  const auto refused = svc.release("r-5", "admin");
  EXPECT_EQ(refused.getStatusCode(), 409);
  EXPECT_NE(refused.getErrorMessage().find("boot"), std::string::npos);
  EXPECT_FALSE(firmware.devices[kSecond].target.has_value());
}

TEST_F(FirmwareRolloutServiceTest, LastWaveApplied_DoneIsSaved) {
  auto r = request(0);
  r.waves = {{kCanary}};
  ASSERT_TRUE(svc.create(r, "admin").isSuccess());
  ASSERT_TRUE(svc.release("r-5", "admin").isSuccess());
  runs(kCanary, kT0);
  const auto read = svc.get("r-5");
  ASSERT_TRUE(read.isSuccess());
  EXPECT_EQ(read.getData().rollout.state, RolloutState::Done);
  EXPECT_EQ(rollouts.stored->state, RolloutState::Done);
  EXPECT_EQ(rollouts.ends, 1);
  ASSERT_TRUE(svc.get("r-5").isSuccess());
  EXPECT_EQ(rollouts.ends, 1); // final: not saved again
}

TEST_F(FirmwareRolloutServiceTest, EndedByAnotherRequestFirst_ItsStateWins) {
  ASSERT_TRUE(svc.create(request(0), "admin").isSuccess());
  ASSERT_TRUE(svc.release("r-5", "admin").isSuccess());
  declared.declared[kCanary].rejected = std::string(kBuild) + "/1/boot";
  rollouts.loseTheEndRace = true;
  const auto read = svc.get("r-5");
  ASSERT_TRUE(read.isSuccess());
  EXPECT_EQ(read.getData().rollout.stopReason, "stopped by someone else");
}

TEST_F(FirmwareRolloutServiceTest, Stop_ByAnAdmin) {
  ASSERT_TRUE(svc.create(request(), "admin").isSuccess());
  const auto stopped = svc.stop("r-5", "admin");
  ASSERT_TRUE(stopped.isSuccess()) << stopped.getErrorMessage();
  EXPECT_EQ(stopped.getData().rollout.state, RolloutState::Stopped);
  EXPECT_EQ(rollouts.stored->stopReason, "stopped by admin");
  EXPECT_EQ(svc.stop("r-5", "admin").getStatusCode(), 409);
  EXPECT_EQ(svc.release("r-5", "admin").getStatusCode(), 409);
}

TEST_F(FirmwareRolloutServiceTest, UnknownRollout_NotFound) {
  EXPECT_EQ(svc.get("r-9").getStatusCode(), 404);
  EXPECT_EQ(svc.release("r-9", "admin").getStatusCode(), 404);
  EXPECT_EQ(svc.stop("r-9", "admin").getStatusCode(), 404);
}

TEST_F(FirmwareRolloutServiceTest, DeviceServiceDown_NoGuessing) {
  ASSERT_TRUE(svc.create(request(0), "admin").isSuccess());
  ASSERT_TRUE(svc.release("r-5", "admin").isSuccess());
  declared.failWith = 503;
  EXPECT_EQ(svc.get("r-5").getStatusCode(), 503);
  EXPECT_EQ(svc.release("r-5", "admin").getStatusCode(), 503);
  EXPECT_FALSE(firmware.devices[kSecond].target.has_value());
}

TEST_F(FirmwareRolloutServiceTest, List_FinalRolloutsWithoutTheDevices) {
  ASSERT_TRUE(svc.create(request(), "admin").isSuccess());
  ASSERT_TRUE(svc.stop("r-5", "admin").isSuccess());
  declared.failWith = 503; // not asked for a stopped one
  const auto listed = svc.list();
  ASSERT_TRUE(listed.isSuccess()) << listed.getErrorMessage();
  ASSERT_EQ(listed.getData().size(), 1u);
  EXPECT_EQ(listed.getData()[0].rollout.state, RolloutState::Stopped);
  EXPECT_TRUE(listed.getData()[0].evaluation.devices.empty());
}

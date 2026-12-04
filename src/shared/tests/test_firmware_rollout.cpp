// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

// Rollout waves (Plano_OTA.md O17): when the next wave may go out, and when a rollout stops or ends.

#include "service/FirmwareRollout.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

using namespace rdws::firmware;
using namespace std::chrono_literals;

namespace {

constexpr auto kImageBuild = "88617c1940aa8b12";
constexpr auto kOldBuild = "72f575bdff9e4d9c";

const RolloutTime kT0{std::chrono::sys_days{std::chrono::year{2026} / 12 / 4}};

FirmwareImage image(const std::string& id, const std::string& build) {
  return FirmwareImage{.id = id, .publicId = "img-" + id, .buildId = build};
}

// Two waves: the canary "d1", then "d2" and "d3"; soak 24 h
Rollout rollout() {
  return Rollout{.id = "1",
                 .publicId = "r-1",
                 .image = image("10", kImageBuild),
                 .soak = 24h,
                 .waves = {{.ordinal = 1}, {.ordinal = 2}}};
}

// A device of `wave` whose target is the rollout's image (when `targeted`), running `running`
RolloutDevice device(const std::string& id, int wave, bool targeted, const std::string& running,
                     bool enabled = true) {
  RolloutDevice d{.wave = wave};
  d.firmware.deviceId = id;
  d.firmware.devicePublicId = id;
  d.firmware.otaEnabled = enabled;
  if (targeted) {
    d.firmware.target = DeviceFirmware::Target{.image = image("10", kImageBuild), .attempt = 1};
  }
  d.declared = DeclaredFirmware{.build = running};
  return d;
}

void release(Rollout& r, int wave, RolloutTime at) {
  r.waves[static_cast<std::size_t>(wave - 1)].releasedAt = at;
}

const RolloutDeviceStatus& statusOf(const RolloutEvaluation& e, const std::string& id) {
  for (const auto& d : e.devices) {
    if (d.devicePublicId == id) {
      return d;
    }
  }
  throw std::runtime_error("no device " + id);
}

} // namespace

TEST(FirmwareRollout, NothingReleased_TheCanaryMayGo) {
  const auto r = rollout();
  const auto e = evaluateRollout(r,
                                 {device("d1", 1, false, kOldBuild), device("d2", 2, false, kOldBuild)},
                                 kT0);
  EXPECT_EQ(e.state, RolloutState::Active);
  EXPECT_FALSE(e.changed);
  EXPECT_EQ(e.nextWave, 1);
  EXPECT_TRUE(e.canRelease);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Waiting);
}

TEST(FirmwareRollout, CanaryPending_NextWaveWaits) {
  auto r = rollout();
  release(r, 1, kT0);
  const auto e = evaluateRollout(
      r, {device("d1", 1, true, kOldBuild), device("d2", 2, false, kOldBuild)}, kT0 + 1h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Pending);
  EXPECT_EQ(statusOf(e, "d2").state, RolloutDeviceState::Waiting);
  EXPECT_EQ(e.nextWave, 2);
  EXPECT_FALSE(e.canRelease);
  EXPECT_EQ(e.blocking, std::vector<std::string>{"d1"});
}

TEST(FirmwareRollout, CanaryDownloading_NextWaveWaits) {
  auto r = rollout();
  release(r, 1, kT0);
  auto d1 = device("d1", 1, true, kOldBuild);
  d1.declared->percent = 49;
  const auto e = evaluateRollout(r, {d1}, kT0 + 1h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Downloading);
  EXPECT_FALSE(e.canRelease);
}

TEST(FirmwareRollout, CanaryWithinTheSoak_NextWaveWaitsUntilItEnds) {
  auto r = rollout();
  release(r, 1, kT0);
  auto d1 = device("d1", 1, true, kImageBuild);
  d1.appliedSince = kT0 + 1h;

  auto e = evaluateRollout(r, {d1, device("d2", 2, false, kOldBuild)}, kT0 + 1h + 23h + 59min);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Soaking);
  EXPECT_EQ(statusOf(e, "d1").soakEnds, kT0 + 25h);
  EXPECT_FALSE(e.canRelease);

  e = evaluateRollout(r, {d1, device("d2", 2, false, kOldBuild)}, kT0 + 25h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Applied);
  EXPECT_TRUE(e.canRelease);
  EXPECT_EQ(e.nextWave, 2);
}

TEST(FirmwareRollout, AppliedWithoutAKnownStart_CountsAsSoaking) {
  // device_service couldn't tell when it started: the wave waits rather than going early
  auto r = rollout();
  release(r, 1, kT0);
  const auto e = evaluateRollout(r, {device("d1", 1, true, kImageBuild)}, kT0 + 48h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Soaking);
  EXPECT_FALSE(statusOf(e, "d1").soakEnds.has_value());
  EXPECT_FALSE(e.canRelease);
}

TEST(FirmwareRollout, NoSoak_AppliedIsEnough) {
  auto r = rollout();
  r.soak = 0s;
  release(r, 1, kT0);
  auto d1 = device("d1", 1, true, kImageBuild);
  d1.appliedSince = kT0 + 5min;
  const auto e = evaluateRollout(r, {d1}, kT0 + 5min);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Applied);
  EXPECT_TRUE(e.canRelease);
}

TEST(FirmwareRollout, DisabledDevice_BlocksTheNextWave) {
  // Releasing doesn't enable OTA (O17): the admin has to
  auto r = rollout();
  release(r, 1, kT0);
  const auto e = evaluateRollout(r, {device("d1", 1, true, kOldBuild, false)}, kT0 + 1h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Disabled);
  EXPECT_FALSE(e.canRelease);
  EXPECT_EQ(e.blocking, std::vector<std::string>{"d1"});
}

TEST(FirmwareRollout, Rejection_StopsTheRolloutForGood) {
  auto r = rollout();
  release(r, 1, kT0);
  auto d1 = device("d1", 1, true, kOldBuild);
  d1.declared->rejected = std::string(kImageBuild) + "/1/boot";
  const auto e = evaluateRollout(r, {d1, device("d2", 2, false, kOldBuild)}, kT0 + 1h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Rejected);
  EXPECT_EQ(statusOf(e, "d1").rejection, "88617c1940aa8b12/1/boot");
  EXPECT_EQ(e.state, RolloutState::Stopped);
  EXPECT_TRUE(e.changed);
  EXPECT_EQ(e.stopReason, "rejected by device d1 (88617c1940aa8b12/1/boot)");
  EXPECT_FALSE(e.canRelease);
  EXPECT_FALSE(e.nextWave.has_value());
}

TEST(FirmwareRollout, RejectionOfAnEarlierAttempt_DoesntStopIt) {
  // A retry (O18) raised the attempt: the old rejection no longer counts
  auto r = rollout();
  release(r, 1, kT0);
  auto d1 = device("d1", 1, true, kOldBuild);
  d1.firmware.target->attempt = 2;
  d1.declared->rejected = std::string(kImageBuild) + "/1/crash";
  const auto e = evaluateRollout(r, {d1}, kT0 + 1h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Pending);
  EXPECT_EQ(e.state, RolloutState::Active);
}

TEST(FirmwareRollout, StoppedStaysStopped) {
  auto r = rollout();
  release(r, 1, kT0);
  r.state = RolloutState::Stopped;
  r.stopReason = "stopped by admin";
  auto d1 = device("d1", 1, true, kImageBuild);
  d1.appliedSince = kT0;
  const auto e = evaluateRollout(r, {d1, device("d2", 2, false, kOldBuild)}, kT0 + 48h);
  EXPECT_EQ(e.state, RolloutState::Stopped);
  EXPECT_EQ(e.stopReason, "stopped by admin");
  EXPECT_FALSE(e.changed);
  EXPECT_FALSE(e.canRelease);
}

TEST(FirmwareRollout, DeviceLeft_NeitherBlocksNorCounts) {
  // An admin set another target by hand, or cleared it: the device left the rollout
  auto r = rollout();
  release(r, 1, kT0);
  auto other = device("d1", 1, true, kOldBuild);
  other.firmware.target->image = image("11", kOldBuild);
  auto cleared = device("d4", 1, false, kOldBuild);
  auto d5 = device("d5", 1, true, kImageBuild);
  d5.appliedSince = kT0;
  const auto e = evaluateRollout(r, {other, cleared, d5}, kT0 + 24h);
  EXPECT_EQ(statusOf(e, "d1").state, RolloutDeviceState::Left);
  EXPECT_EQ(statusOf(e, "d4").state, RolloutDeviceState::Left);
  EXPECT_TRUE(e.canRelease);
}

TEST(FirmwareRollout, LastWaveApplied_Done) {
  auto r = rollout();
  release(r, 1, kT0);
  release(r, 2, kT0 + 25h);
  auto d1 = device("d1", 1, true, kImageBuild);
  d1.appliedSince = kT0;
  auto d2 = device("d2", 2, true, kImageBuild);
  d2.appliedSince = kT0 + 26h;
  auto d3 = device("d3", 2, true, kOldBuild);

  auto e = evaluateRollout(r, {d1, d2, d3}, kT0 + 27h);
  EXPECT_EQ(e.state, RolloutState::Active); // d3 hasn't taken it
  EXPECT_FALSE(e.nextWave.has_value());
  EXPECT_FALSE(e.canRelease);

  d3.declared->build = kImageBuild;
  d3.appliedSince = kT0 + 27h;
  e = evaluateRollout(r, {d1, d2, d3}, kT0 + 27h); // the last wave needs no soak to be done
  EXPECT_EQ(e.state, RolloutState::Done);
  EXPECT_TRUE(e.changed);
}

TEST(FirmwareRollout, DoneStaysDone) {
  auto r = rollout();
  release(r, 1, kT0);
  release(r, 2, kT0 + 25h);
  r.state = RolloutState::Done;
  auto d1 = device("d1", 1, true, kOldBuild);
  d1.declared->rejected = std::string(kImageBuild) + "/1/crash";
  const auto e = evaluateRollout(r, {d1}, kT0 + 48h);
  EXPECT_EQ(e.state, RolloutState::Done);
  EXPECT_FALSE(e.changed);
}

TEST(FirmwareRollout, DevicesComeOutInWaveOrder) {
  auto r = rollout();
  const auto e = evaluateRollout(
      r, {device("d2", 2, false, kOldBuild), device("d1", 1, false, kOldBuild)}, kT0);
  ASSERT_EQ(e.devices.size(), 2u);
  EXPECT_EQ(e.devices[0].devicePublicId, "d1");
  EXPECT_EQ(e.devices[1].devicePublicId, "d2");
}

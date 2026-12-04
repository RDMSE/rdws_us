// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "FirmwareService.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace rdws::firmware {

// Rollout waves (docs/Plano_OTA.md O17, phase 8): one image, an ordered list of waves of devices;
// the first is the canary. A wave goes out only by an admin's release, once every device of the
// released waves has run the image for the soak; a rejection stops the rollout for good. Pure
// logic: the caller brings what the stations declared (FirmwareService, device_service).

using RolloutTime = std::chrono::sys_seconds;

// "YYYY-MM-DDTHH:MM:SSZ", how the rollout's times travel (device.firmware_since, the REST answers)
[[nodiscard]] std::string formatUtc(RolloutTime time);
// nullopt when it isn't in that form, or names a day that doesn't exist
[[nodiscard]] std::optional<RolloutTime> parseUtc(const std::string& text);

enum class RolloutState {
  Active,
  Stopped, // a device rejected the image, or an admin stopped it; final
  Done,    // every wave released and every device of them applied; final
};

[[nodiscard]] std::string toString(RolloutState state);

struct RolloutWave {
  int ordinal = 1; // 1 = the canary
  std::optional<RolloutTime> releasedAt;
  std::string releasedBy;
};

struct Rollout {
  std::string id; // internal
  std::string publicId;
  FirmwareImage image;
  bool allowBench = false;
  std::chrono::seconds soak{86400};
  RolloutState state = RolloutState::Active; // as stored
  std::string stopReason;
  std::vector<RolloutWave> waves; // in order
  std::string createdAt;
  std::string createdBy;
  std::string endedAt;
  std::string endedBy;
};

// One device of a rollout, with what is known of it now
struct RolloutDevice {
  int wave = 1;
  DeviceFirmware firmware;                 // its permission and current target
  std::optional<DeclaredFirmware> declared; // its latest declaration
  // When it first declared the rollout's build after its wave went out; empty when it hasn't, or
  // when that couldn't be found out
  std::optional<RolloutTime> appliedSince;
};

enum class RolloutDeviceState {
  Waiting,     // its wave isn't released
  Left,        // its target is no longer the rollout's image (set or cleared by hand)
  Disabled,    // no permission (O17): an admin has to enable it
  Pending,     // waiting for the station
  Downloading, // the station reports progress
  Soaking,     // runs the image, for less than the soak
  Applied,     // runs the image for the soak or longer
  Rejected,    // the station rejected the image
};

[[nodiscard]] std::string toString(RolloutDeviceState state);

struct RolloutDeviceStatus {
  std::string devicePublicId;
  int wave = 1;
  RolloutDeviceState state = RolloutDeviceState::Waiting;
  std::string rejection; // fw_rej, when rejected
  std::optional<RolloutTime> soakEnds; // while soaking
};

struct RolloutEvaluation {
  RolloutState state = RolloutState::Active;
  std::string stopReason;
  bool changed = false; // state differs from the stored one: the caller saves it
  std::vector<RolloutDeviceStatus> devices;
  std::optional<int> nextWave; // the first wave not released, while active
  bool canRelease = false;
  std::vector<std::string> blocking; // public ids of the devices that keep the next wave back
};

[[nodiscard]] RolloutEvaluation evaluateRollout(const Rollout& rollout,
                                                const std::vector<RolloutDevice>& devices,
                                                RolloutTime now);

} // namespace rdws::firmware

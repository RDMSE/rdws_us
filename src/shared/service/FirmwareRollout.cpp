// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "FirmwareRollout.h"

#include "../utils/validation.h"

#include <algorithm>
#include <cstdio>

namespace rdws::firmware {

std::string formatUtc(RolloutTime time) {
  const auto day = std::chrono::floor<std::chrono::days>(time);
  const std::chrono::year_month_day date{day};
  const std::chrono::hh_mm_ss clock{time - day};
  char text[32];
  std::snprintf(text, sizeof text, "%04d-%02u-%02uT%02d:%02d:%02dZ", static_cast<int>(date.year()),
                static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                static_cast<int>(clock.hours().count()), static_cast<int>(clock.minutes().count()),
                static_cast<int>(clock.seconds().count()));
  return text;
}

std::optional<RolloutTime> parseUtc(const std::string& text) {
  if (!rdws::utils::isUtcSeconds(text)) {
    return std::nullopt;
  }
  const auto number = [&](size_t at, size_t length) { return std::stoi(text.substr(at, length)); };
  const std::chrono::year_month_day date{std::chrono::year{number(0, 4)},
                                         std::chrono::month{static_cast<unsigned>(number(5, 2))},
                                         std::chrono::day{static_cast<unsigned>(number(8, 2))}};
  if (!date.ok()) {
    return std::nullopt;
  }
  return std::chrono::sys_days{date} + std::chrono::hours{number(11, 2)} +
         std::chrono::minutes{number(14, 2)} + std::chrono::seconds{number(17, 2)};
}

std::string toString(RolloutState state) {
  switch (state) {
  case RolloutState::Active:
    return "active";
  case RolloutState::Stopped:
    return "stopped";
  case RolloutState::Done:
    return "done";
  }
  return "unknown";
}

std::string toString(RolloutDeviceState state) {
  switch (state) {
  case RolloutDeviceState::Waiting:
    return "waiting";
  case RolloutDeviceState::Left:
    return "left";
  case RolloutDeviceState::Disabled:
    return "disabled";
  case RolloutDeviceState::Pending:
    return "pending";
  case RolloutDeviceState::Downloading:
    return "downloading";
  case RolloutDeviceState::Soaking:
    return "soaking";
  case RolloutDeviceState::Applied:
    return "applied";
  case RolloutDeviceState::Rejected:
    return "rejected";
  }
  return "unknown";
}

namespace {

bool released(const Rollout& rollout, int wave) {
  const auto it = std::find_if(rollout.waves.begin(), rollout.waves.end(),
                               [wave](const RolloutWave& w) { return w.ordinal == wave; });
  return it != rollout.waves.end() && it->releasedAt.has_value();
}

RolloutDeviceStatus deviceStatus(const Rollout& rollout, const RolloutDevice& device,
                                 RolloutTime now) {
  RolloutDeviceStatus status{.devicePublicId = device.firmware.devicePublicId, .wave = device.wave};
  if (!released(rollout, device.wave)) {
    status.state = RolloutDeviceState::Waiting;
    return status;
  }
  const auto& target = device.firmware.target;
  if (!target || target->image.id != rollout.image.id) {
    status.state = RolloutDeviceState::Left;
    return status;
  }
  // The same rules as GET /devices/{id}/firmware-status
  switch (deriveState(device.firmware, device.declared)) {
  case UpdateState::Rejected:
    status.state = RolloutDeviceState::Rejected;
    status.rejection = device.declared ? device.declared->rejected.value_or("") : "";
    break;
  case UpdateState::Applied:
    // Without the time it started, it hasn't soaked yet: the wave waits rather than going early
    if (device.appliedSince && now - *device.appliedSince >= rollout.soak) {
      status.state = RolloutDeviceState::Applied;
    } else {
      status.state = RolloutDeviceState::Soaking;
      if (device.appliedSince) {
        status.soakEnds = *device.appliedSince + rollout.soak;
      }
    }
    break;
  case UpdateState::Disabled:
    status.state = RolloutDeviceState::Disabled;
    break;
  case UpdateState::Downloading:
    status.state = RolloutDeviceState::Downloading;
    break;
  case UpdateState::Pending:
    status.state = RolloutDeviceState::Pending;
    break;
  case UpdateState::None: // not with a target; kept apart for the switch to be complete
    status.state = RolloutDeviceState::Left;
    break;
  }
  return status;
}

} // namespace

RolloutEvaluation evaluateRollout(const Rollout& rollout, const std::vector<RolloutDevice>& devices,
                                  RolloutTime now) {
  RolloutEvaluation result{.state = rollout.state, .stopReason = rollout.stopReason};
  for (const auto& device : devices) {
    result.devices.push_back(deviceStatus(rollout, device, now));
  }
  std::stable_sort(result.devices.begin(), result.devices.end(),
                   [](const RolloutDeviceStatus& a, const RolloutDeviceStatus& b) {
                     return a.wave < b.wave;
                   });

  // Stopped and done are final
  if (rollout.state != RolloutState::Active) {
    return result;
  }

  const auto rejected =
      std::find_if(result.devices.begin(), result.devices.end(), [](const RolloutDeviceStatus& d) {
        return d.state == RolloutDeviceState::Rejected;
      });
  if (rejected != result.devices.end()) {
    result.state = RolloutState::Stopped;
    result.stopReason = "rejected by device " + rejected->devicePublicId + " (" +
                        rejected->rejection + ")";
    result.changed = true;
    return result;
  }

  const auto next = std::find_if(rollout.waves.begin(), rollout.waves.end(),
                                 [](const RolloutWave& w) { return !w.releasedAt.has_value(); });
  bool allTaken = true; // every device of the released waves runs the image (soaked or not)
  for (const auto& device : result.devices) {
    if (device.state == RolloutDeviceState::Waiting || device.state == RolloutDeviceState::Left) {
      continue;
    }
    if (device.state != RolloutDeviceState::Applied) {
      result.blocking.push_back(device.devicePublicId);
    }
    if (device.state != RolloutDeviceState::Applied && device.state != RolloutDeviceState::Soaking) {
      allTaken = false;
    }
  }

  if (next == rollout.waves.end()) {
    if (allTaken) {
      result.state = RolloutState::Done;
      result.changed = true;
    }
    result.blocking.clear();
    return result;
  }
  result.nextWave = next->ordinal;
  result.canRelease = result.blocking.empty();
  return result;
}

} // namespace rdws::firmware

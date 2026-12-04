// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "FirmwareRolloutService.h"

#include <algorithm>
#include <set>

namespace rdws::firmware {

using rdws::types::ServiceResult;

namespace {

// Raised by create_firmware_rollout and release_firmware_rollout_wave (V24) when another request
// came first
constexpr auto kCheckViolation = "23514";

std::string joined(const std::vector<std::string>& items) {
  std::string text;
  for (const auto& item : items) {
    text += (text.empty() ? "" : ", ") + item;
  }
  return text;
}

} // namespace

ServiceResult<Rollout> FirmwareRolloutService::load(const std::string& publicId) {
  auto rollout = rollouts_.findRollout(publicId);
  if (!rollout) {
    return ServiceResult<Rollout>::error("Rollout not found", 404);
  }
  auto image = firmware_.findImage(rollout->image.publicId);
  if (!image) {
    return ServiceResult<Rollout>::error("The rollout's image is gone", 500);
  }
  rollout->image = std::move(*image);
  return ServiceResult<Rollout>::success(std::move(*rollout));
}

ServiceResult<RolloutView> FirmwareRolloutService::view(Rollout rollout, bool devices) {
  using Result = ServiceResult<RolloutView>;
  if (!devices && rollout.state != RolloutState::Active) {
    RolloutEvaluation stored{.state = rollout.state, .stopReason = rollout.stopReason};
    return Result::success(
        {.rollout = std::move(rollout), .evaluation = std::move(stored), .warnings = {}});
  }

  std::vector<RolloutDevice> members;
  for (const auto& member : rollouts_.findMembers(rollout.id)) {
    auto firmware = firmware_.findDevice(member.devicePublicId);
    if (!firmware) {
      continue; // deleted meanwhile; the cascade takes it out of the rollout
    }
    RolloutDevice device{.wave = member.wave, .firmware = std::move(*firmware)};
    auto declared = declared_.declaredFirmware(member.devicePublicId);
    if (declared.statusCode != 200) {
      return Result::error(declared.errorMessage, declared.statusCode);
    }
    device.declared = std::move(declared.declared);

    // Since when it runs the image: only worth asking when it does, after its wave went out
    const auto& wave = rollout.waves;
    const auto released = std::find_if(wave.begin(), wave.end(), [&](const RolloutWave& w) {
      return w.ordinal == device.wave && w.releasedAt;
    });
    if (released != wave.end() && device.declared &&
        device.declared->build == rollout.image.buildId) {
      const auto since = declared_.firstDeclared(member.devicePublicId, rollout.image.buildId,
                                                 formatUtc(*released->releasedAt));
      if (since.statusCode != 200) {
        return Result::error(since.errorMessage, since.statusCode);
      }
      if (since.firstSeen) {
        device.appliedSince = parseUtc(*since.firstSeen);
      }
    }
    members.push_back(std::move(device));
  }

  auto evaluation = evaluateRollout(rollout, members, clock_());
  if (evaluation.changed) {
    if (!rollouts_.endRollout(rollout.id, evaluation.state, evaluation.stopReason, kSystemActor)) {
      // Another request ended it first: what it saved is final
      auto current = load(rollout.publicId);
      if (!current.isSuccess()) {
        return Result::error(current.getErrorMessage(), current.getStatusCode());
      }
      return view(current.getData(), devices);
    }
    rollout.state = evaluation.state;
    rollout.stopReason = evaluation.stopReason;
    rollout.endedAt = formatUtc(clock_());
    rollout.endedBy = kSystemActor;
    evaluation.changed = false;
  }
  return Result::success(
      {.rollout = std::move(rollout), .evaluation = std::move(evaluation), .warnings = {}});
}

ServiceResult<RolloutView> FirmwareRolloutService::create(const RolloutRequest& request,
                                                          const std::string& by) {
  using Result = ServiceResult<RolloutView>;
  if (request.soakSeconds < 0 || request.soakSeconds > kMaxRolloutSoakSeconds) {
    return Result::error("Invalid field: soakSeconds must be from 0 to " +
                             std::to_string(kMaxRolloutSoakSeconds),
                         400);
  }
  if (request.waves.empty() || request.waves.size() > kMaxRolloutWaves) {
    return Result::error("Invalid field: waves must have 1 to " + std::to_string(kMaxRolloutWaves) +
                             " waves",
                         400);
  }
  std::set<std::string> seen;
  for (const auto& wave : request.waves) {
    if (wave.empty()) {
      return Result::error("Invalid field: every wave needs at least one device", 400);
    }
    for (const auto& device : wave) {
      if (!seen.insert(device).second) {
        return Result::error("Invalid field: device " + device + " is in more than one wave", 400);
      }
    }
  }
  if (seen.size() > kMaxRolloutDevices) {
    return Result::error("Invalid field: at most " + std::to_string(kMaxRolloutDevices) +
                             " devices in a rollout",
                         400);
  }

  const auto image = firmware_.findImage(request.imagePublicId);
  if (!image) {
    return Result::error("Image not found", 404);
  }
  if (!image->withdrawnAt.empty()) {
    return Result::error("The image is withdrawn", 409);
  }
  if (image->variant == "bench" && !request.allowBench) {
    return Result::error("Bench image (it has destructive console commands): set allowBench to "
                         "confirm",
                         409);
  }

  RolloutCreate data{.imageId = image->id,
                     .allowBench = image->variant == "bench" && request.allowBench,
                     .soakSeconds = request.soakSeconds,
                     .waves = {},
                     .createdBy = by};
  std::vector<std::string> warnings;
  for (const auto& wave : request.waves) {
    auto& ids = data.waves.emplace_back();
    for (const auto& publicId : wave) {
      const auto device = firmware_.findDevice(publicId);
      if (!device) {
        return Result::error("Device not found: " + publicId, 404);
      }
      if (const auto other = rollouts_.findActiveRolloutOf(device->deviceId)) {
        return Result::error("Device " + publicId + " is in active rollout " + *other, 409);
      }
      // As for one device's target: the station's own class, when it declares one (O7)
      const auto lookup = declared_.declaredFirmware(publicId);
      if (lookup.statusCode != 200) {
        return Result::error(lookup.errorMessage, lookup.statusCode);
      }
      if (!lookup.declared || !lookup.declared->boardClass) {
        warnings.push_back(publicId);
      } else if (*lookup.declared->boardClass != image->boardClass) {
        return Result::error("Device " + publicId + " is of another board class", 409);
      }
      ids.push_back(device->deviceId);
    }
  }

  std::string publicId;
  try {
    publicId = rollouts_.createRollout(data);
  } catch (const rdws::database::DatabaseError& e) {
    if (e.sqlstate() != kCheckViolation) {
      throw;
    }
    return Result::error("A device joined another rollout, or the image was withdrawn, meanwhile",
                         409);
  }
  auto rollout = load(publicId);
  if (!rollout.isSuccess()) {
    return Result::error(rollout.getErrorMessage(), rollout.getStatusCode());
  }
  auto result = view(rollout.getData());
  if (!result.isSuccess()) {
    return result;
  }
  auto created = result.getData();
  if (!warnings.empty()) {
    created.warnings.push_back("Devices that don't declare their board class, not checked here: " +
                               joined(warnings));
  }
  return Result::success(std::move(created), 201);
}

ServiceResult<std::vector<RolloutView>> FirmwareRolloutService::list() {
  using Result = ServiceResult<std::vector<RolloutView>>;
  std::vector<RolloutView> views;
  for (auto& stored : rollouts_.findRollouts()) {
    auto image = firmware_.findImage(stored.image.publicId);
    if (!image) {
      return Result::error("The image of rollout " + stored.publicId + " is gone", 500);
    }
    stored.image = std::move(*image);
    auto evaluated = view(std::move(stored), false);
    if (!evaluated.isSuccess()) {
      return Result::error(evaluated.getErrorMessage(), evaluated.getStatusCode());
    }
    views.push_back(evaluated.getData());
  }
  return Result::success(std::move(views));
}

ServiceResult<RolloutView> FirmwareRolloutService::get(const std::string& publicId) {
  auto rollout = load(publicId);
  if (!rollout.isSuccess()) {
    return ServiceResult<RolloutView>::error(rollout.getErrorMessage(), rollout.getStatusCode());
  }
  return view(rollout.getData());
}

ServiceResult<RolloutView> FirmwareRolloutService::release(const std::string& publicId,
                                                           const std::string& by) {
  using Result = ServiceResult<RolloutView>;
  auto current = get(publicId);
  if (!current.isSuccess()) {
    return current;
  }
  const auto& [rollout, evaluation, warnings] = current.getData();
  if (rollout.state != RolloutState::Active) {
    return Result::error("The rollout is " + toString(rollout.state) +
                             (rollout.stopReason.empty() ? "" : ": " + rollout.stopReason),
                         409);
  }
  if (!evaluation.nextWave) {
    return Result::error("Every wave is already released", 409);
  }
  if (!evaluation.canRelease) {
    return Result::error("Wave " + std::to_string(*evaluation.nextWave) +
                             " waits for these devices to run the image for the soak: " +
                             joined(evaluation.blocking),
                         409);
  }
  try {
    rollouts_.releaseWave(rollout.id, *evaluation.nextWave, by);
  } catch (const rdws::database::DatabaseError& e) {
    if (e.sqlstate() != kCheckViolation) {
      throw;
    }
    return Result::error("The rollout changed meanwhile: read it again", 409);
  }
  return get(publicId);
}

ServiceResult<RolloutView> FirmwareRolloutService::stop(const std::string& publicId,
                                                        const std::string& by) {
  using Result = ServiceResult<RolloutView>;
  // A rejection found now stops it with its own reason
  auto current = get(publicId);
  if (!current.isSuccess()) {
    return current;
  }
  const auto& rollout = current.getData().rollout;
  if (rollout.state != RolloutState::Active ||
      !rollouts_.endRollout(rollout.id, RolloutState::Stopped, "stopped by " + by, by)) {
    const auto now = get(publicId);
    return Result::error("The rollout is already " +
                             (now.isSuccess() ? toString(now.getData().rollout.state) : "ended"),
                         409);
  }
  return get(publicId);
}

} // namespace rdws::firmware

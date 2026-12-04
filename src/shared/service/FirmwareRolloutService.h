// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../repository/FirmwareRepository.h"
#include "../repository/FirmwareRolloutRepository.h"
#include "../types/service_result.h"
#include "FirmwareRollout.h"
#include "client/IDeclaredFirmwareSource.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace rdws::firmware {

constexpr int kMaxRolloutSoakSeconds = 30 * 86400;
constexpr std::size_t kMaxRolloutWaves = 20;
constexpr std::size_t kMaxRolloutDevices = 1000;

struct RolloutRequest {
  std::string imagePublicId;
  std::vector<std::vector<std::string>> waves; // device public ids, the canary first
  bool allowBench = false;
  int soakSeconds = 86400;
};

// A rollout as stored, and what it is now
struct RolloutView {
  Rollout rollout;
  RolloutEvaluation evaluation; // without devices for a stopped or done rollout in a list
  std::vector<std::string> warnings;
};

// Rollout waves (docs/Plano_OTA.md O17). Whether a rollout stopped or ended is found out when it is
// read or released, and saved then.
class FirmwareRolloutService {
public:
  using Clock = std::function<RolloutTime()>;

  FirmwareRolloutService(IFirmwareRepository& firmware, IFirmwareRolloutRepository& rollouts,
                         IDeclaredFirmwareSource& declared, Clock clock = systemClock)
      : firmware_(firmware), rollouts_(rollouts), declared_(declared), clock_(std::move(clock)) {}

  // Nothing released: the canary goes out by release() too
  [[nodiscard]] rdws::types::ServiceResult<RolloutView> create(const RolloutRequest& request,
                                                               const std::string& by);
  [[nodiscard]] rdws::types::ServiceResult<std::vector<RolloutView>> list();
  [[nodiscard]] rdws::types::ServiceResult<RolloutView> get(const std::string& publicId);
  // The next wave, once every device of the released ones ran the image for the soak
  [[nodiscard]] rdws::types::ServiceResult<RolloutView> release(const std::string& publicId,
                                                                const std::string& by);
  // Leaves the targets already set as they are
  [[nodiscard]] rdws::types::ServiceResult<RolloutView> stop(const std::string& publicId,
                                                             const std::string& by);

  static RolloutTime systemClock() {
    return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  }

  // ended_by of a rollout stopped by a rejection, or done
  static constexpr auto kSystemActor = "firmware_service";

private:
  IFirmwareRepository& firmware_;
  IFirmwareRolloutRepository& rollouts_;
  IDeclaredFirmwareSource& declared_;
  Clock clock_;

  // The rollout with its image, or the error
  [[nodiscard]] rdws::types::ServiceResult<Rollout> load(const std::string& publicId);
  // Evaluates and saves a change of state; `devices` false skips the stations of a final rollout
  [[nodiscard]] rdws::types::ServiceResult<RolloutView> view(Rollout rollout, bool devices = true);
};

} // namespace rdws::firmware

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../database/idatabase.h"
#include "../service/FirmwareRollout.h"

#include <optional>
#include <string>
#include <vector>

namespace rdws::firmware {

// A new rollout: internal ids, the waves in order (V24 create_firmware_rollout)
struct RolloutCreate {
  std::string imageId;
  bool allowBench = false;
  int soakSeconds = 86400;
  std::vector<std::vector<std::string>> waves; // device ids
  std::string createdBy;
};

// A device of a rollout and its wave
struct RolloutMember {
  int wave = 1;
  std::string devicePublicId;
};

class IFirmwareRolloutRepository {
public:
  virtual ~IFirmwareRolloutRepository() = default;

  // The new rollout's public id. DatabaseError check_violation when the function refuses it.
  [[nodiscard]] virtual std::string createRollout(const RolloutCreate& data) = 0;
  // Rollout::image carries only its public id: the caller reads the image
  [[nodiscard]] virtual std::optional<Rollout> findRollout(const std::string& publicId) = 0;
  // Newest first
  [[nodiscard]] virtual std::vector<Rollout> findRollouts() = 0;
  // In wave order
  [[nodiscard]] virtual std::vector<RolloutMember> findMembers(const std::string& rolloutId) = 0;
  // The public id of the active rollout the device is in, if any
  [[nodiscard]] virtual std::optional<std::string>
  findActiveRolloutOf(const std::string& deviceId) = 0;
  // DatabaseError check_violation when the rollout isn't active or that isn't its next wave
  virtual void releaseWave(const std::string& rolloutId, int ordinal, const std::string& by) = 0;
  // Stopped or done, only while still active: false when it no longer was
  [[nodiscard]] virtual bool endRollout(const std::string& rolloutId, RolloutState state,
                                        const std::string& reason, const std::string& by) = 0;
};

class FirmwareRolloutRepository : public IFirmwareRolloutRepository {
public:
  explicit FirmwareRolloutRepository(rdws::database::IDatabase& db) : db_(db) {}

  [[nodiscard]] std::string createRollout(const RolloutCreate& data) override;
  [[nodiscard]] std::optional<Rollout> findRollout(const std::string& publicId) override;
  [[nodiscard]] std::vector<Rollout> findRollouts() override;
  [[nodiscard]] std::vector<RolloutMember> findMembers(const std::string& rolloutId) override;
  [[nodiscard]] std::optional<std::string>
  findActiveRolloutOf(const std::string& deviceId) override;
  void releaseWave(const std::string& rolloutId, int ordinal, const std::string& by) override;
  [[nodiscard]] bool endRollout(const std::string& rolloutId, RolloutState state,
                                const std::string& reason, const std::string& by) override;

private:
  rdws::database::IDatabase& db_;

  [[nodiscard]] Rollout rolloutFromRow(rdws::database::IResultSet& rs);
};

} // namespace rdws::firmware

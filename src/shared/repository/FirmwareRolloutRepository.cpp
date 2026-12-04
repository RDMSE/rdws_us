// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "FirmwareRolloutRepository.h"

namespace rdws::firmware {

namespace {

// Times in UTC, "YYYY-MM-DDTHH:MM:SSZ" (parseUtc)
constexpr auto kSelectRollout =
    "SELECT r.id, r.public_id, i.public_id AS image_public_id, r.allow_bench, r.soak_seconds, "
    "r.state, coalesce(r.stop_reason, '') AS stop_reason, "
    "to_char(r.created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, "
    "r.created_by, "
    "coalesce(to_char(r.ended_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), '') "
    "AS ended_at, coalesce(r.ended_by, '') AS ended_by "
    "FROM firmware_rollouts r JOIN firmware_images i ON i.id = r.image_id";

constexpr auto kSelectWaves =
    "SELECT ordinal, "
    "to_char(released_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS released_at, "
    "coalesce(released_by, '') AS released_by "
    "FROM firmware_rollout_waves WHERE rollout_id = $1 ORDER BY ordinal";

RolloutState stateOf(const std::string& text) {
  if (text == "stopped") {
    return RolloutState::Stopped;
  }
  return text == "done" ? RolloutState::Done : RolloutState::Active;
}

} // namespace

Rollout FirmwareRolloutRepository::rolloutFromRow(rdws::database::IResultSet& rs) {
  Rollout r;
  r.id = rs.getString("id");
  r.publicId = rs.getString("public_id");
  r.image.publicId = rs.getString("image_public_id");
  r.allowBench = rs.getBool("allow_bench");
  r.soak = std::chrono::seconds{rs.getInt("soak_seconds")};
  r.state = stateOf(rs.getString("state"));
  r.stopReason = rs.getString("stop_reason");
  r.createdAt = rs.getString("created_at");
  r.createdBy = rs.getString("created_by");
  r.endedAt = rs.getString("ended_at");
  r.endedBy = rs.getString("ended_by");

  auto waves = db_.execQuery(kSelectWaves, {r.id});
  while (waves->next()) {
    RolloutWave w{.ordinal = waves->getInt("ordinal")};
    if (!waves->isNull("released_at")) {
      w.releasedAt = parseUtc(waves->getString("released_at"));
      w.releasedBy = waves->getString("released_by");
    }
    r.waves.push_back(std::move(w));
  }
  return r;
}

std::string FirmwareRolloutRepository::createRollout(const RolloutCreate& data) {
  // [[1], [2, 3]]: the ids are numbers
  std::string waves = "[";
  for (const auto& wave : data.waves) {
    waves += waves.size() > 1 ? ",[" : "[";
    for (size_t i = 0; i < wave.size(); ++i) {
      waves += (i > 0 ? "," : "") + wave[i];
    }
    waves += "]";
  }
  waves += "]";
  auto rs = db_.execQuery("SELECT create_firmware_rollout($1::bigint, $2::boolean, $3::integer, "
                          "$4::jsonb, $5) AS public_id",
                          {data.imageId, data.allowBench ? "true" : "false",
                           std::to_string(data.soakSeconds), waves, data.createdBy});
  return rs->next() ? rs->getString("public_id") : "";
}

std::optional<Rollout> FirmwareRolloutRepository::findRollout(const std::string& publicId) {
  auto rs = db_.execQuery(std::string(kSelectRollout) + " WHERE r.public_id = $1", {publicId});
  return rs->next() ? std::optional(rolloutFromRow(*rs)) : std::nullopt;
}

std::vector<Rollout> FirmwareRolloutRepository::findRollouts() {
  auto rs = db_.execQuery(std::string(kSelectRollout) + " ORDER BY r.id DESC");
  std::vector<Rollout> rollouts;
  while (rs->next()) {
    rollouts.push_back(rolloutFromRow(*rs));
  }
  return rollouts;
}

std::vector<RolloutMember> FirmwareRolloutRepository::findMembers(const std::string& rolloutId) {
  auto rs = db_.execQuery("SELECT d.ordinal, f.device_public_id FROM firmware_rollout_devices d "
                          "JOIN device_firmware f ON f.device_id = d.device_id "
                          "WHERE d.rollout_id = $1 ORDER BY d.ordinal, d.device_id",
                          {rolloutId});
  std::vector<RolloutMember> members;
  while (rs->next()) {
    members.push_back(
        {.wave = rs->getInt("ordinal"), .devicePublicId = rs->getString("device_public_id")});
  }
  return members;
}

std::optional<std::string>
FirmwareRolloutRepository::findActiveRolloutOf(const std::string& deviceId) {
  auto rs = db_.execQuery("SELECT r.public_id FROM firmware_rollout_devices d "
                          "JOIN firmware_rollouts r ON r.id = d.rollout_id "
                          "WHERE d.device_id = $1 AND r.state = 'active' LIMIT 1",
                          {deviceId});
  return rs->next() ? std::optional(rs->getString("public_id")) : std::nullopt;
}

void FirmwareRolloutRepository::releaseWave(const std::string& rolloutId, int ordinal,
                                            const std::string& by) {
  (void)db_.execQuery("SELECT release_firmware_rollout_wave($1::bigint, $2::integer, $3)",
                      {rolloutId, std::to_string(ordinal), by});
}

bool FirmwareRolloutRepository::endRollout(const std::string& rolloutId, RolloutState state,
                                           const std::string& reason, const std::string& by) {
  auto rs = db_.execQuery("UPDATE firmware_rollouts SET state = $2, stop_reason = nullif($3, ''), "
                          "ended_at = now(), ended_by = $4 "
                          "WHERE id = $1 AND state = 'active' RETURNING id",
                          {rolloutId, toString(state), reason, by});
  return rs->next();
}

} // namespace rdws::firmware

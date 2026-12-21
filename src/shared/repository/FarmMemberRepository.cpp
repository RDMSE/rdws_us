// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "FarmMemberRepository.h"

namespace rdws::farm {

namespace {

FarmMember memberFromRow(rdws::database::IResultSet& rs) {
  return {.userId = rs.getString("user_id"),
          .role = rs.getString("role"),
          .updatedAt = rs.getString("updated_at"),
          .updatedBy = rs.isNull("updated_by") ? "" : rs.getString("updated_by")};
}

} // namespace

std::optional<std::string> FarmMemberRepository::roleOf(const std::string& farmPublicId,
                                                        const std::string& userId) {
  auto rs = db_.execQuery("SELECT m.role FROM farm_members m JOIN farms f ON f.id = m.farm_id "
                          "WHERE f.public_id = $1::uuid AND m.user_id = $2::bigint",
                          {farmPublicId, userId});
  if (!rs->next()) {
    return std::nullopt;
  }
  return rs->getString("role");
}

std::vector<Membership> FarmMemberRepository::farmsOf(const std::string& userId) {
  auto rs = db_.execQuery("SELECT f.id, f.public_id, m.role FROM farm_members m "
                          "JOIN farms f ON f.id = m.farm_id "
                          "WHERE m.user_id = $1::bigint ORDER BY f.id",
                          {userId});
  std::vector<Membership> farms;
  while (rs->next()) {
    farms.push_back({.farmId = rs->getString("id"),
                     .farmPublicId = rs->getString("public_id"),
                     .role = rs->getString("role")});
  }
  return farms;
}

std::vector<FarmMember> FarmMemberRepository::members(const std::string& farmPublicId) {
  auto rs = db_.execQuery("SELECT m.user_id, m.role, m.updated_at, m.updated_by "
                          "FROM farm_members m JOIN farms f ON f.id = m.farm_id "
                          "WHERE f.public_id = $1::uuid ORDER BY m.user_id",
                          {farmPublicId});
  std::vector<FarmMember> members;
  while (rs->next()) {
    members.push_back(memberFromRow(*rs));
  }
  return members;
}

std::optional<FarmMember> FarmMemberRepository::set(const std::string& farmPublicId,
                                                     const std::string& userId,
                                                     const std::string& role,
                                                     const std::string& updatedBy) {
  auto rs = db_.execQuery(
      "INSERT INTO farm_members (farm_id, user_id, role, updated_by) "
      "SELECT id, $2::bigint, $3::user_role, $4 FROM farms WHERE public_id = $1::uuid "
      "ON CONFLICT (farm_id, user_id) DO UPDATE "
      "SET role = EXCLUDED.role, updated_by = EXCLUDED.updated_by, updated_at = now() "
      "RETURNING user_id, role, updated_at, updated_by",
      {farmPublicId, userId, role, updatedBy});
  if (!rs->next()) {
    return std::nullopt;
  }
  return memberFromRow(*rs);
}

bool FarmMemberRepository::remove(const std::string& farmPublicId, const std::string& userId) {
  auto rs = db_.execQuery("DELETE FROM farm_members m USING farms f "
                          "WHERE f.id = m.farm_id AND f.public_id = $1::uuid "
                          "AND m.user_id = $2::bigint RETURNING m.user_id",
                          {farmPublicId, userId});
  return rs->next();
}

} // namespace rdws::farm

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "FarmMemberService.h"

#include <algorithm>
#include <unordered_map>

namespace rdws::farm {

using rdws::auth::UserRef;
using rdws::types::OperationResult;
using rdws::types::OperationStatus;
using rdws::types::ServiceResult;
using rdws::utils::Caller;
using rdws::utils::FarmRole;

FarmRole FarmMemberService::access(const std::string& farmPublicId, const Caller& caller) {
  if (!caller.http || caller.admin) {
    return FarmRole::Admin;
  }
  if (caller.userId.empty()) {
    return FarmRole::None;
  }
  const auto role = members_.roleOf(farmPublicId, caller.userId);
  return role ? rdws::utils::farmRoleFromString(*role) : FarmRole::None;
}

std::vector<Farm> FarmMemberService::visibleFarms(const Caller& caller) {
  if (!caller.http || caller.admin) {
    auto farms = farms_.findAll();
    if (caller.admin) {
      for (auto& farm : farms) {
        farm.access = "admin";
      }
    }
    return farms;
  }
  if (caller.userId.empty()) {
    return {};
  }
  return farms_.findForMember(caller.userId);
}

ServiceResult<UserRef> FarmMemberService::findUser(const std::string& username) {
  using Result = ServiceResult<UserRef>;
  const auto found = users_.byUsername(username);
  if (!found.isSuccess()) {
    return Result::error(found.getErrorMessage(), found.getStatusCode());
  }
  if (found.getData().empty()) {
    return Result::error("User not found", 404);
  }
  return Result::success(found.getData().front());
}

ServiceResult<std::vector<MemberView>> FarmMemberService::list(const std::string& farmPublicId) {
  using Result = ServiceResult<std::vector<MemberView>>;
  if (!farms_.findByPublicId(farmPublicId)) {
    return Result::error("Farm not found", 404);
  }
  const auto members = members_.members(farmPublicId);
  std::vector<std::string> ids;
  ids.reserve(members.size());
  for (const auto& m : members) {
    ids.push_back(m.userId);
  }
  const auto users = users_.byIds(ids);
  if (!users.isSuccess()) {
    return Result::error(users.getErrorMessage(), users.getStatusCode());
  }
  std::unordered_map<std::string, const UserRef*> byId;
  for (const auto& u : users.getData()) {
    byId[u.id] = &u;
  }

  std::vector<MemberView> views;
  for (const auto& m : members) {
    const auto it = byId.find(m.userId);
    if (it == byId.end()) {
      continue; // gone between the two reads: the cascade removes the row too
    }
    views.push_back({.username = it->second->username,
                     .role = m.role,
                     .active = it->second->active,
                     .updatedAt = m.updatedAt,
                     .updatedBy = m.updatedBy});
  }
  std::sort(views.begin(), views.end(),
            [](const MemberView& a, const MemberView& b) { return a.username < b.username; });
  return Result::success(std::move(views));
}

ServiceResult<MemberView> FarmMemberService::set(const std::string& farmPublicId,
                                                 const std::string& username,
                                                 const std::string& role,
                                                 const std::string& updatedBy) {
  using Result = ServiceResult<MemberView>;
  if (role != "operator" && role != "viewer") {
    return Result::error("Invalid field: role must be operator or viewer", 400);
  }
  if (!farms_.findByPublicId(farmPublicId)) {
    return Result::error("Farm not found", 404);
  }
  const auto user = findUser(username);
  if (!user.isSuccess()) {
    return Result::error(user.getErrorMessage(), user.getStatusCode());
  }
  if (user.getData().role == "admin") {
    return Result::error("Invalid field: username is an admin, who already sees every farm", 400);
  }
  const auto member = members_.set(farmPublicId, user.getData().id, role, updatedBy);
  if (!member) {
    return Result::error("Farm not found", 404); // deleted in between
  }
  return Result::success({.username = user.getData().username,
                          .role = member->role,
                          .active = user.getData().active,
                          .updatedAt = member->updatedAt,
                          .updatedBy = member->updatedBy});
}

OperationResult FarmMemberService::remove(const std::string& farmPublicId,
                                          const std::string& username) {
  if (!farms_.findByPublicId(farmPublicId)) {
    return OperationResult::error("Farm not found", 404);
  }
  const auto user = findUser(username);
  if (!user.isSuccess()) {
    return OperationResult::error(user.getErrorMessage(), user.getStatusCode());
  }
  if (!members_.remove(farmPublicId, user.getData().id)) {
    return OperationResult::error("Member not found", 404);
  }
  return OperationResult::success(OperationStatus{.ok = true, .message = "Removed"});
}

} // namespace rdws::farm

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

std::optional<OperationResult> FarmMemberService::refuseManager(const std::string& farmPublicId,
                                                               const Caller& caller) {
  if (!farms_.findByPublicId(farmPublicId)) {
    return OperationResult::error("Farm not found", 404);
  }
  const FarmRole role = access(farmPublicId, caller);
  if (role >= FarmRole::Owner) {
    return std::nullopt;
  }
  return OperationResult::error(role == FarmRole::None
                                    ? "Forbidden: no access to this farm"
                                    : "Forbidden: admin or farm owner role required",
                                403);
}

std::optional<OperationResult> FarmMemberService::refuseForOwner(const std::string& farmPublicId,
                                                                const Caller& caller,
                                                                const UserRef& user,
                                                                const std::string& role) {
  if (access(farmPublicId, caller) == FarmRole::Admin) {
    return std::nullopt;
  }
  if (role == "owner") {
    return OperationResult::error("Forbidden: only an admin names a farm owner", 403);
  }
  if (user.id == caller.userId) {
    return OperationResult::error("Forbidden: an owner can't change their own membership", 403);
  }
  if (members_.roleOf(farmPublicId, user.id) == std::optional<std::string>("owner")) {
    return OperationResult::error("Forbidden: only an admin changes a farm owner", 403);
  }
  return std::nullopt;
}

ServiceResult<std::vector<MemberView>> FarmMemberService::list(const std::string& farmPublicId,
                                                               const Caller& caller) {
  using Result = ServiceResult<std::vector<MemberView>>;
  if (auto refused = refuseManager(farmPublicId, caller)) {
    return Result::error(refused->getErrorMessage(), refused->getStatusCode());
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
                                                 const Caller& caller,
                                                 const std::string& updatedBy) {
  using Result = ServiceResult<MemberView>;
  if (role != "owner" && role != "operator" && role != "viewer") {
    return Result::error("Invalid field: role must be owner, operator or viewer", 400);
  }
  if (auto refused = refuseManager(farmPublicId, caller)) {
    return Result::error(refused->getErrorMessage(), refused->getStatusCode());
  }
  const auto user = findUser(username);
  if (!user.isSuccess()) {
    return Result::error(user.getErrorMessage(), user.getStatusCode());
  }
  if (user.getData().role == "admin") {
    return Result::error("Invalid field: username is an admin, who already sees every farm", 400);
  }
  if (auto refused = refuseForOwner(farmPublicId, caller, user.getData(), role)) {
    return Result::error(refused->getErrorMessage(), refused->getStatusCode());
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
                                          const std::string& username, const Caller& caller) {
  if (auto refused = refuseManager(farmPublicId, caller)) {
    return std::move(*refused);
  }
  const auto user = findUser(username);
  if (!user.isSuccess()) {
    return OperationResult::error(user.getErrorMessage(), user.getStatusCode());
  }
  if (auto refused = refuseForOwner(farmPublicId, caller, user.getData(), "")) {
    return std::move(*refused);
  }
  if (!members_.remove(farmPublicId, user.getData().id)) {
    return OperationResult::error("Member not found", 404);
  }
  return OperationResult::success(OperationStatus{.ok = true, .message = "Removed"});
}

} // namespace rdws::farm

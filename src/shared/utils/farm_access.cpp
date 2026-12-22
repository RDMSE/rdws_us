// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "farm_access.h"

#include "json_helper.h"
#include "response_helper.h"
#include "validation.h"

namespace rdws::utils {

FarmRole farmRoleFromString(std::string_view role) {
  if (role == "viewer") {
    return FarmRole::Viewer;
  }
  if (role == "operator") {
    return FarmRole::Operator;
  }
  if (role == "owner") {
    return FarmRole::Owner;
  }
  if (role == "admin") {
    return FarmRole::Admin;
  }
  return FarmRole::None;
}

std::string_view toString(FarmRole role) {
  switch (role) {
  case FarmRole::Viewer:
    return "viewer";
  case FarmRole::Operator:
    return "operator";
  case FarmRole::Owner:
    return "owner";
  case FarmRole::Admin:
    return "admin";
  case FarmRole::None:
    break;
  }
  return "";
}

Caller callerOf(const rapidjson::Value& request) {
  if (!json::hasActorIdentity(request)) {
    return {};
  }
  Caller caller{.http = true,
                .admin = json::getActorClaim(request, "role") == "admin",
                .userId = {}};
  // An API key's subject is its label, not a user: it is no one's member
  if (const auto sub = json::getActorClaim(request, "sub"); sub && isNumericId(*sub)) {
    caller.userId = *sub;
  }
  return caller;
}

bool unrestricted(const rapidjson::Value& request) {
  const auto caller = callerOf(request);
  return !caller.http || caller.admin;
}

std::optional<rapidjson::Document> requireFarmRole(FarmRole have, FarmRole need) {
  if (have >= need) {
    return std::nullopt;
  }
  if (have == FarmRole::None) {
    return ResponseHelper::returnErrorDoc("Forbidden: no access to this farm", 403);
  }
  switch (need) {
  case FarmRole::Admin:
    return ResponseHelper::returnErrorDoc("Forbidden: admin role required", 403);
  case FarmRole::Owner:
    return ResponseHelper::returnErrorDoc("Forbidden: admin or farm owner role required", 403);
  default:
    return ResponseHelper::returnErrorDoc("Forbidden: admin or operator role required", 403);
  }
}

std::optional<rapidjson::Document> checkFarm(const rapidjson::Value& request,
                                             rdws::farm::IFarmAccess& access,
                                             const std::string& farmPublicId, FarmRole need) {
  const auto caller = callerOf(request);
  if (!caller.http || caller.admin) {
    return std::nullopt;
  }
  if (caller.userId.empty()) {
    return requireFarmRole(FarmRole::None, need);
  }
  const auto role = access.roleOf(caller.userId, farmPublicId);
  if (role.isError()) {
    return ResponseHelper::returnErrorDoc(role.getErrorMessage(), role.getStatusCode());
  }
  return requireFarmRole(farmRoleFromString(role.getData()), need);
}

std::optional<std::vector<std::string>> uuidList(const rapidjson::Value& request, const char* key) {
  const auto* list = json::getArray(request, key);
  if (list == nullptr) {
    return std::nullopt;
  }
  std::vector<std::string> out;
  for (const auto& v : list->GetArray()) {
    if (!v.IsString() || !isUuid(v.GetString())) {
      return std::nullopt;
    }
    out.emplace_back(v.GetString());
  }
  return out;
}

rdws::types::ServiceResult<FarmScope> farmScopeOf(const rapidjson::Value& request,
                                                  rdws::farm::IFarmAccess& access) {
  using Result = rdws::types::ServiceResult<FarmScope>;
  const auto caller = callerOf(request);
  if (!caller.http || caller.admin) {
    return Result::success({.all = true, .farms = {}});
  }
  if (caller.userId.empty()) {
    return Result::success({});
  }
  auto farms = access.farmsOf(caller.userId);
  if (farms.isError()) {
    return Result::error(farms.getErrorMessage(), farms.getStatusCode());
  }
  return Result::success({.all = false, .farms = farms.getData()});
}

} // namespace rdws::utils

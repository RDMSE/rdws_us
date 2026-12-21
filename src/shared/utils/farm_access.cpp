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

std::optional<rapidjson::Document> requireFarmRole(FarmRole have, FarmRole need) {
  if (have >= need) {
    return std::nullopt;
  }
  if (have == FarmRole::None) {
    return ResponseHelper::returnErrorDoc("Forbidden: no access to this farm", 403);
  }
  return ResponseHelper::returnErrorDoc(need == FarmRole::Admin
                                            ? "Forbidden: admin role required"
                                            : "Forbidden: admin or operator role required",
                                        403);
}

} // namespace rdws::utils

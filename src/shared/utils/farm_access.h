// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../service/client/IFarmAccess.h"
#include "../types/service_result.h"

#include <optional>
#include <rapidjson/document.h>
#include <string>
#include <string_view>
#include <vector>

// Who may do what on a farm (docs/Plano_Acesso_Fazendas.md). An admin sees every farm; anyone
// else has the role of their farm_members row, or none. A request without HTTP identity comes
// from another service and passes, as with requireAdmin.
namespace rdws::utils {

// Ordered: a check for one role accepts the ones after it. An owner is an operator who also
// manages the farm's members.
enum class FarmRole { None, Viewer, Operator, Owner, Admin };

// "viewer", "operator", "owner", "admin"; anything else is None
[[nodiscard]] FarmRole farmRoleFromString(std::string_view role);
// "" for None
[[nodiscard]] std::string_view toString(FarmRole role);

struct Caller {
  bool http = false;  // came through the HTTP gateway with an identity
  bool admin = false; // the token's role claim
  std::string userId; // the token's numeric "sub"; empty when there is none (API key)
};

[[nodiscard]] Caller callerOf(const rapidjson::Value& request);

// Another service or an admin: no farm check applies, so there is nothing to look up
[[nodiscard]] bool unrestricted(const rapidjson::Value& request);

// The 403 when `have` is below `need`: "no access to this farm" for None, otherwise the role
// that is missing
[[nodiscard]] std::optional<rapidjson::Document> requireFarmRole(FarmRole have, FarmRole need);

// The check of a request on a farm, for the services whose rows sit under one: nothing when the
// caller may go on (another service, an admin, or a member with `need` or more), otherwise the
// response to give: 403, or the failure of the lookup (404 for a farm nobody has, 502/503)
[[nodiscard]] std::optional<rapidjson::Document> checkFarm(const rapidjson::Value& request,
                                                           rdws::farm::IFarmAccess& access,
                                                           const std::string& farmPublicId,
                                                           FarmRole need);

// The farms a list may show to the caller
struct FarmScope {
  bool all = false;               // another service or an admin: no filter
  std::vector<std::string> farms; // otherwise their farms' public ids; none for an API key
};

// The `key` of an internal list request ({"farm_ids": [...]}): nothing unless it is an array of
// UUIDs
[[nodiscard]] std::optional<std::vector<std::string>> uuidList(const rapidjson::Value& request,
                                                               const char* key);

[[nodiscard]] rdws::types::ServiceResult<FarmScope> farmScopeOf(const rapidjson::Value& request,
                                                                rdws::farm::IFarmAccess& access);

} // namespace rdws::utils

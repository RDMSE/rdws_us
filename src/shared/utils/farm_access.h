// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <optional>
#include <rapidjson/document.h>
#include <string>
#include <string_view>

// Who may do what on a farm (docs/Plano_Acesso_Fazendas.md). An admin sees every farm; anyone
// else has the role of their farm_members row, or none. A request without HTTP identity comes
// from another service and passes, as with requireAdmin.
namespace rdws::utils {

// Ordered: a check for one role accepts the ones after it
enum class FarmRole { None, Viewer, Operator, Admin };

// "viewer", "operator", "admin"; anything else is None
[[nodiscard]] FarmRole farmRoleFromString(std::string_view role);
// "" for None
[[nodiscard]] std::string_view toString(FarmRole role);

struct Caller {
  bool http = false;  // came through the HTTP gateway with an identity
  bool admin = false; // the token's role claim
  std::string userId; // the token's numeric "sub"; empty when there is none (API key)
};

[[nodiscard]] Caller callerOf(const rapidjson::Value& request);

// The 403 when `have` is below `need`: "no access to this farm" for None, otherwise the role
// that is missing
[[nodiscard]] std::optional<rapidjson::Document> requireFarmRole(FarmRole have, FarmRole need);

} // namespace rdws::utils

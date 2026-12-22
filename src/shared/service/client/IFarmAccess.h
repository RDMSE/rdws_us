// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../../types/service_result.h"

#include <string>
#include <vector>

namespace rdws::farm {

// A user's place in the farms, asked of the farm domain (farm.access, farm.memberships) by the
// services whose rows sit under a farm. An error result carries the status of the failure: 404
// for a farm nobody has, 502/503 when the farm service can't be reached.
class IFarmAccess {
public:
  virtual ~IFarmAccess() = default;

  // "owner", "operator", "viewer", or "" when the user has no row for the farm
  [[nodiscard]] virtual rdws::types::ServiceResult<std::string>
  roleOf(const std::string& userId, const std::string& farmPublicId) = 0;
  // The public ids of the farms the user has a row for
  [[nodiscard]] virtual rdws::types::ServiceResult<std::vector<std::string>>
  farmsOf(const std::string& userId) = 0;
};

} // namespace rdws::farm

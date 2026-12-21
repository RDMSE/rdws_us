// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "IFarmAccess.h"
#include "IFarmValidator.h"

#include <memory>

namespace servicegateway {
class ServiceClient;
}

namespace rdws::farm {

// Resolves farm public ids by calling farm_service's internal "farm.ref" capability through
// the gateway (ServiceClient::invoke), instead of reaching into farm_service's own
// repository/DB in-process. Mirrors rdws::field::FieldServiceClient. Also asks for a user's
// role on a farm (farm.access) and for their farms (farm.memberships).
//
// Holds a reference to the owning service's ServiceClient pointer (not the object
// itself) because that pointer is replaced on broker reconnects.
class FarmServiceClient : public IFarmValidator, public IFarmAccess {
public:
  explicit FarmServiceClient(const std::unique_ptr<servicegateway::ServiceClient>& client)
      : client_(client) {}

  [[nodiscard]] FarmValidation resolve(const std::string& farmPublicId) override;
  [[nodiscard]] rdws::types::ServiceResult<std::string>
  roleOf(const std::string& userId, const std::string& farmPublicId) override;
  [[nodiscard]] rdws::types::ServiceResult<std::vector<std::string>>
  farmsOf(const std::string& userId) override;

private:
  const std::unique_ptr<servicegateway::ServiceClient>& client_;
};

} // namespace rdws::farm

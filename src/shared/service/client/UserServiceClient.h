// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "IUserDirectory.h"

#include <memory>
#include <rapidjson/document.h>

namespace servicegateway {
class ServiceClient;
}

namespace rdws::auth {

// Calls auth_service's internal "user.ref" through the gateway. Holds a reference to the
// owning service's ServiceClient pointer, which is replaced on broker reconnects (as
// FarmServiceClient does).
class UserServiceClient : public IUserDirectory {
public:
  explicit UserServiceClient(const std::unique_ptr<servicegateway::ServiceClient>& client)
      : client_(client) {}

  [[nodiscard]] rdws::types::ServiceResult<std::vector<UserRef>>
  byUsername(const std::string& username) override;
  [[nodiscard]] rdws::types::ServiceResult<std::vector<UserRef>>
  byIds(const std::vector<std::string>& ids) override;

private:
  const std::unique_ptr<servicegateway::ServiceClient>& client_;

  [[nodiscard]] rdws::types::ServiceResult<std::vector<UserRef>> ask(rapidjson::Document data);
};

} // namespace rdws::auth

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../../types/service_result.h"

#include <string>
#include <vector>

namespace rdws::auth {

// A user as the auth domain gives it to other services (user.ref)
struct UserRef {
  std::string id; // internal
  std::string username;
  std::string role; // the global role: "admin", "operator" or "viewer"
  bool active = false;
};

// Looks users up without reading the users table. An error result carries the status of the
// failure (502/503 when the auth service can't be reached); a name nobody has is an empty
// list, not an error.
class IUserDirectory {
public:
  virtual ~IUserDirectory() = default;

  [[nodiscard]] virtual rdws::types::ServiceResult<std::vector<UserRef>>
  byUsername(const std::string& username) = 0;
  [[nodiscard]] virtual rdws::types::ServiceResult<std::vector<UserRef>>
  byIds(const std::vector<std::string>& ids) = 0;
};

} // namespace rdws::auth

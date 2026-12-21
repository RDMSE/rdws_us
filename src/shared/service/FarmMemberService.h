// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../repository/FarmMemberRepository.h"
#include "../repository/FarmRepository.h"
#include "../types/service_result.h"
#include "../utils/farm_access.h"
#include "client/IUserDirectory.h"

#include <string>
#include <vector>

namespace rdws::farm {

// A member as the API shows them: by username, never by internal id
struct MemberView {
  std::string username;
  std::string role;
  bool active = false;
  std::string updatedAt;
  std::string updatedBy;
};

// Farm access (docs/Plano_Acesso_Fazendas.md): the caller's role on a farm, the farms they see,
// and the members of a farm, whose names come from the auth service.
class FarmMemberService {
public:
  FarmMemberService(IFarmRepository& farms, IFarmMemberRepository& members,
                    rdws::auth::IUserDirectory& users)
      : farms_(farms), members_(members), users_(users) {}

  // Admin, and a request from another service, have every farm; otherwise the member's role.
  // Doesn't check that the farm exists.
  [[nodiscard]] rdws::utils::FarmRole access(const std::string& farmPublicId,
                                             const rdws::utils::Caller& caller);
  // The farms the caller sees, each with access set (empty for another service)
  [[nodiscard]] std::vector<Farm> visibleFarms(const rdws::utils::Caller& caller);

  // 404 for an unknown farm
  [[nodiscard]] rdws::types::ServiceResult<std::vector<MemberView>>
  list(const std::string& farmPublicId);
  // Adds the user or changes their role. 404 for an unknown farm or user; 400 for an admin (who
  // already sees every farm) or a role other than operator and viewer.
  [[nodiscard]] rdws::types::ServiceResult<MemberView>
  set(const std::string& farmPublicId, const std::string& username, const std::string& role,
      const std::string& updatedBy);
  // 404 for an unknown farm or user, or one who isn't a member
  [[nodiscard]] rdws::types::OperationResult remove(const std::string& farmPublicId,
                                                    const std::string& username);

private:
  IFarmRepository& farms_;
  IFarmMemberRepository& members_;
  rdws::auth::IUserDirectory& users_;

  // The user with that name, or the error to give back (404 when there is none)
  [[nodiscard]] rdws::types::ServiceResult<rdws::auth::UserRef>
  findUser(const std::string& username);
};

} // namespace rdws::farm

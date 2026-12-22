// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../database/idatabase.h"

#include <optional>
#include <string>
#include <vector>

// farm_members (V28): who sees each farm and with which role. Users are addressed by their
// internal id: the farm domain doesn't read users, the auth service resolves names (user.ref).
namespace rdws::farm {

struct FarmMember {
  std::string userId;
  std::string role; // "owner", "operator" or "viewer"
  std::string updatedAt;
  std::string updatedBy;
};

struct Membership {
  std::string farmId; // internal
  std::string farmPublicId;
  std::string role;
};

class IFarmMemberRepository {
public:
  virtual ~IFarmMemberRepository() = default;
  // The user's role on the farm; nullopt when they aren't a member (or there is no such farm)
  [[nodiscard]] virtual std::optional<std::string> roleOf(const std::string& farmPublicId,
                                                          const std::string& userId) = 0;
  [[nodiscard]] virtual std::vector<Membership> farmsOf(const std::string& userId) = 0;
  [[nodiscard]] virtual std::vector<FarmMember> members(const std::string& farmPublicId) = 0;
  // Adds the member or changes their role; nullopt when there is no such farm
  [[nodiscard]] virtual std::optional<FarmMember> set(const std::string& farmPublicId,
                                                      const std::string& userId,
                                                      const std::string& role,
                                                      const std::string& updatedBy) = 0;
  // false = they weren't a member
  [[nodiscard]] virtual bool remove(const std::string& farmPublicId, const std::string& userId) = 0;
};

class FarmMemberRepository : public IFarmMemberRepository {
public:
  explicit FarmMemberRepository(rdws::database::IDatabase& db) : db_(db) {}

  [[nodiscard]] std::optional<std::string> roleOf(const std::string& farmPublicId,
                                                  const std::string& userId) override;
  [[nodiscard]] std::vector<Membership> farmsOf(const std::string& userId) override;
  [[nodiscard]] std::vector<FarmMember> members(const std::string& farmPublicId) override;
  [[nodiscard]] std::optional<FarmMember> set(const std::string& farmPublicId,
                                              const std::string& userId, const std::string& role,
                                              const std::string& updatedBy) override;
  [[nodiscard]] bool remove(const std::string& farmPublicId, const std::string& userId) override;

private:
  rdws::database::IDatabase& db_;
};

} // namespace rdws::farm

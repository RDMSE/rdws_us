// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "IFieldValidator.h"

#include <memory>

namespace servicegateway {
class ServiceClient;
}

namespace rdws::field {

// Resolves field public ids by calling field_service's internal "field.ref" capability through
// the gateway (ServiceClient::invoke), instead of reaching into field_service's own
// repository/DB in-process. See backlog "chamada síncrona entre serviços via Gateway"
// in docs/Plano_Gateway_HTTP.md.
//
// Holds a reference to the owning service's ServiceClient pointer (not the object
// itself) because that pointer is replaced on broker reconnects.
class FieldServiceClient : public IFieldValidator {
public:
  explicit FieldServiceClient(const std::unique_ptr<servicegateway::ServiceClient>& client)
      : client_(client) {}

  [[nodiscard]] FieldValidation resolve(const std::string& fieldPublicId) override;
  [[nodiscard]] rdws::types::ServiceResult<std::vector<std::string>>
  inFarms(const std::vector<std::string>& farmPublicIds) override;

private:
  const std::unique_ptr<servicegateway::ServiceClient>& client_;
};

} // namespace rdws::field

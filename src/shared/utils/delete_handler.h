// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

// DELETE /farms|fields|devices|sensors/{id}?preview=true|false, the same in the four services:
// without preview=false nothing is deleted, and both answers say what goes (deletion.h). Any
// authenticated user may preview; deleting takes an admin. The farm service lets only the farm's
// members preview (docs/Plano_Acesso_Fazendas.md); the other three follow in its delivery 2.

#include "../database/deletion.h"
#include "authorization.h"
#include "capability_router.h"
#include "json_helper.h"
#include "lambda_params_helper.h"
#include "logger.h"
#include "response_helper.h"
#include "validation.h"

#include <rapidjson/document.h>

#include <string>

namespace rdws::utils {

// `noun` names the entity in messages ("Farm")
[[nodiscard]] inline rapidjson::Document handleDeleteWithPreview(const CapabilityContext& ctx,
                                                                 rdws::database::IDatabase& db,
                                                                 rdws::database::DeletionScope scope,
                                                                 const std::string& noun) {
  using rdws::database::DeletionScope;
  const auto& req = ctx.request;
  const std::string id = LambdaParamsHelper::getPathParam(req, "id");
  if (id.empty()) {
    return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
  }
  if (!isUuid(id)) {
    return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
  }
  const auto preview =
      rdws::database::parsePreview(LambdaParamsHelper::getStringQueryParam(req, "preview"));
  if (!preview) {
    return ResponseHelper::returnErrorDoc("Invalid query parameter: preview must be true or false",
                                          400);
  }
  if (!*preview) {
    if (auto denied = requireAdmin(req)) {
      return std::move(*denied);
    }
  }

  const auto result = [&] {
    auto t = ctx.profiler.scoped("db.query");
    return rdws::database::deleteWithPreview(db, scope, id, *preview);
  }();
  if (!result) {
    return ResponseHelper::returnErrorDoc(noun + " not found", 404);
  }

  const auto& c = result->counts;
  std::string counts;
  const auto add = [&](const char* name, std::int64_t n, bool below) {
    if (below) {
      counts += std::string(counts.empty() ? "" : " ") + name + "=" + std::to_string(n);
    }
  };
  add("fields", c.fields, scope == DeletionScope::Farm);
  add("devices", c.devices, scope == DeletionScope::Farm || scope == DeletionScope::Field);
  add("sensors", c.sensors, scope != DeletionScope::Sensor);
  add("readings", c.readings, true);
  add("telemetry", c.telemetry, scope != DeletionScope::Sensor);
  if (result->deleted) {
    // Every cascade goes, and nothing else keeps a trace of it (no audit log yet)
    logger::warn("Deleted " + noun, id + " by " + json::getActorSubjectOrDefault(req) + " " + counts);
  }

  return ResponseHelper::returnDataDoc([&](auto& alloc) {
    json::JsonObj n(alloc);
    if (scope == DeletionScope::Farm) {
      n.set("fields", c.fields);
    }
    if (scope == DeletionScope::Farm || scope == DeletionScope::Field) {
      n.set("devices", c.devices);
    }
    if (scope != DeletionScope::Sensor) {
      n.set("sensors", c.sensors);
    }
    n.set("readings", c.readings);
    if (scope != DeletionScope::Sensor) {
      n.set("telemetry", c.telemetry);
    }
    return json::JsonObj(alloc)
        .set("preview", *preview)
        .set("deleted", result->deleted)
        .setValue("counts", n.take())
        .take();
  });
}

} // namespace rdws::utils

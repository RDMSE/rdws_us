// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "capability_schema_registry.h"

#include "device_config_schemas.h"
#include "device_schemas.h"
#include "farm_schemas.h"
#include "field_schemas.h"
#include "sensor_schemas.h"

namespace servicegateway::schemas {

using rdws::utils::validator::SchemaValidator;

const std::map<std::string, std::string>& capabilitySchemas() {
  static const std::map<std::string, std::string> schemas = {
      {"farm.create", FARM_CREATE_SCHEMA},
      {"farm.update", FARM_UPDATE_SCHEMA},
      {"farm_member.set", FARM_MEMBER_SET_SCHEMA},
      {"field.create", FIELD_CREATE_SCHEMA},
      {"field.update", FIELD_UPDATE_SCHEMA},
      {"device.create", DEVICE_CREATE_SCHEMA},
      {"device.update", DEVICE_UPDATE_SCHEMA},
      {"sensor.create", SENSOR_CREATE_SCHEMA},
      {"sensor.update", SENSOR_UPDATE_SCHEMA},
      {"device_config.update", DEVICE_CONFIG_UPDATE_SCHEMA},
  };
  return schemas;
}

CapabilitySchemaRegistry::CapabilitySchemaRegistry() {
  for (const auto& [capability, schema] : capabilitySchemas()) {
    validators_.emplace(capability, SchemaValidator::fromString(capability, schema));
  }
}

std::vector<rdws::utils::validator::ValidationError>
CapabilitySchemaRegistry::validate(const std::string& capability,
                                   const rapidjson::Document& body) const {
  const auto it = validators_.find(capability);
  if (it == validators_.end()) {
    return {};
  }
  return it->second.validate(body);
}

} // namespace servicegateway::schemas

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "schema_export.h"

#include "../../shared/service/DeviceConfigSchemas.h"
#include "capability_schema_registry.h"

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <stdexcept>

namespace servicegateway::schemas {

namespace {

std::string formatted(const std::string& name, const std::string& schema) {
  rapidjson::Document doc;
  doc.Parse(schema.c_str());
  if (doc.HasParseError()) {
    throw std::runtime_error("Invalid JSON in the schema " + name);
  }
  rapidjson::StringBuffer buffer;
  rapidjson::PrettyWriter writer(buffer);
  writer.SetIndent(' ', 2);
  doc.Accept(writer);
  return std::string(buffer.GetString()) + "\n";
}

} // namespace

std::map<std::string, std::string> exportedSchemaFiles() {
  std::map<std::string, std::string> files;
  for (const auto& [capability, schema] : capabilitySchemas()) {
    files.emplace(capability + ".json", formatted(capability, schema));
  }
  files.emplace("weather_station_config.json",
                formatted("weather_station_config",
                          rdws::device_config::WEATHER_STATION_CONFIG_SCHEMA));
  return files;
}

} // namespace servicegateway::schemas

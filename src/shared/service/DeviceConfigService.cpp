// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "DeviceConfigService.h"

#include "../utils/json_helper.h"
#include "../utils/json_merge.h"
#include "../validator/schema_validator.h"
#include "DeviceConfigSchemas.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace rdws::device_config {

namespace json = rdws::utils::json;

namespace {

// Only real weather stations have a known config shape: simulated devices carry the
// SensorSimulatorService's own keys (sampling_interval_s, ...), and other types have no
// firmware depending on a shape yet. Theirs is stored and returned untouched.
bool hasStationConfig(const DeviceConfig& device) {
  return device.deviceType == "weather_station" && !device.isSimulated;
}

// "" when valid
std::string validateConfig(const std::string& mergedJson) {
  static const auto validator = rdws::utils::validator::SchemaValidator::fromString(
      "weather_station config", WEATHER_STATION_CONFIG_SCHEMA);
  std::string errors;
  for (const auto& e : validator.validate(mergedJson)) {
    errors += (errors.empty() ? "" : "; ") + e.field + ": " + e.message;
  }
  return errors;
}

// Postgres writes UUIDs in lower case; a client may send them in upper case
std::string lowerCase(std::string text) {
  std::ranges::transform(text, text.begin(),
                         [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

// Calls translate(value, allocator) on each onboard[].sensor_id. Anything that isn't shaped like
// an onboard[] entry is left for the schema to refuse.
template <typename Translate>
std::string rewriteSensorIds(const std::string& configJson, Translate translate) {
  rapidjson::Document doc;
  if (doc.Parse(configJson.c_str()).HasParseError() || !doc.IsObject()) {
    return configJson;
  }
  const auto onboard = doc.FindMember("onboard");
  if (onboard == doc.MemberEnd() || !onboard->value.IsArray()) {
    return configJson;
  }
  for (auto& entry : onboard->value.GetArray()) {
    if (!entry.IsObject()) {
      continue;
    }
    if (const auto id = entry.FindMember("sensor_id"); id != entry.MemberEnd()) {
      translate(id->value, doc.GetAllocator());
    }
  }
  return json::docToString(doc);
}

// Stored -> API. null for a sensor that is gone: the API never shows the internal number, and the
// null is refused if sent back, so the channel has to be pointed at another sensor.
std::string toApiFormat(const std::string& storedJson,
                        const std::vector<rdws::sensor::Sensor>& sensors) {
  return rewriteSensorIds(storedJson, [&](rapidjson::Value& id, auto& alloc) {
    const std::string internalId = id.IsUint64() ? std::to_string(id.GetUint64()) : "";
    const auto sensor = std::ranges::find(sensors, internalId, &rdws::sensor::Sensor::id);
    if (sensor == sensors.end()) {
      id.SetNull();
    } else {
      id.SetString(sensor->publicId.c_str(), alloc);
    }
  });
}

// API -> stored. Runs after checkSensors, so every id is known.
std::string toStoredFormat(const std::string& apiJson,
                           const std::vector<rdws::sensor::Sensor>& sensors) {
  return rewriteSensorIds(apiJson, [&](rapidjson::Value& id, auto& /*alloc*/) {
    const auto sensor = std::ranges::find(sensors, lowerCase(id.GetString()),
                                          &rdws::sensor::Sensor::publicId);
    id.SetUint64(std::stoull(sensor->id));
  });
}

ConfigUpdateResult notFound(const std::string& devicePublicId) {
  return {.statusCode = 404,
          .errorMessage = "Device config not found for device_id " + devicePublicId};
}

ConfigUpdateResult conflict(int expected, int current) {
  return {.statusCode = 409,
          .errorMessage = "The config changed meanwhile: version " + std::to_string(expected) +
                          " was sent, the current one is " + std::to_string(current),
          .version = current};
}

// sensors.type each onboard channel feeds
constexpr int kDefaultAggWindowS = 600;

const std::unordered_map<std::string, std::string> kChannelSensorType = {
    {"temp", "temperature"},
    {"humidity", "humidity"},
    {"press", "pressure"},
};

} // namespace

// "" when every trigger fits the rest of the config. The firmware rejects a config with a
// rule outside these limits as a whole and keeps the previous one, with nothing telling the
// operator, so they're refused here first (Plano_Firmware_WeatherNode.md §4, "Validação").
// Runs on the merged config: changing agg_window_s can invalidate a win_s stored earlier.
std::string DeviceConfigService::checkTriggers(const std::string& mergedJson) {
  rapidjson::Document doc;
  doc.Parse(mergedJson.c_str());
  const auto triggers = doc.FindMember("triggers");
  if (triggers == doc.MemberEnd() || !triggers->value.IsArray()) {
    return {};
  }

  // Channels the station samples. Unit conversion also goes through onboard[] (chan →
  // sensor_id → sensors.unit), so a rule on the build's default channels can't be delivered.
  std::unordered_set<std::string> sampled;
  if (const auto onboard = doc.FindMember("onboard");
      onboard != doc.MemberEnd() && onboard->value.IsArray()) {
    for (const auto& entry : onboard->value.GetArray()) {
      if (json::getBool(entry, "enabled").value_or(true)) {
        sampled.insert(entry["chan"].GetString());
      }
    }
  }

  // Without the key the window is the firmware's build default: 600 s in production, 60 s in
  // bench.conf. A multiple of 600 fits both.
  const int window = json::getInt(doc, "agg_window_s").value_or(kDefaultAggWindowS);

  std::string errors;
  rapidjson::SizeType i = 0;
  for (const auto& rule : triggers->value.GetArray()) {
    const std::string chan = rule["chan"].GetString();
    const std::string where = "triggers[" + std::to_string(i++) + "]: ";
    if (!sampled.contains(chan)) {
      errors += (errors.empty() ? "" : "; ") + where + "chan " + chan +
                " is not an enabled channel in onboard[]";
    }
    if (const auto winS = json::getInt(rule, "win_s"); winS && *winS % window != 0) {
      errors += (errors.empty() ? "" : "; ") + where + "win_s " + std::to_string(*winS) +
                " is not a multiple of agg_window_s (" + std::to_string(window) + ")";
    }
  }
  return errors;
}

// "" when every onboard[].sensor_id is a sensor of this device of the channel's type.
// Without it, a swapped id is accepted and the station's readings are then dropped by the
// IngestionService (the SenML unit doesn't convert to the sensor's unit) — silently, from
// the operator's point of view. Runs after the schema check, so the shape is known.
std::string DeviceConfigService::checkSensors(const std::string& devicePublicId,
                                              const std::vector<rdws::sensor::Sensor>& sensors,
                                              const std::string& mergedJson) {
  rapidjson::Document doc;
  doc.Parse(mergedJson.c_str());
  const auto onboard = doc.FindMember("onboard");
  if (onboard == doc.MemberEnd() || !onboard->value.IsArray()) {
    return {};
  }

  std::unordered_map<std::string, std::string> typeById;
  for (const auto& s : sensors) {
    typeById.emplace(s.publicId, s.type);
  }

  std::string errors;
  rapidjson::SizeType i = 0;
  for (const auto& entry : onboard->value.GetArray()) {
    const std::string chan = entry["chan"].GetString();
    const std::string sensorId = lowerCase(entry["sensor_id"].GetString());
    const std::string where = "onboard[" + std::to_string(i++) + "]: ";
    const auto sensor = typeById.find(sensorId);
    if (sensor == typeById.end()) {
      errors += (errors.empty() ? "" : "; ") + where + "sensor " + sensorId +
                " is not a sensor of device " + devicePublicId;
    } else if (sensor->second != kChannelSensorType.at(chan)) {
      errors += (errors.empty() ? "" : "; ") + where + "sensor " + sensorId + " is " +
                sensor->second + ", chan " + chan + " needs " + kChannelSensorType.at(chan);
    }
  }
  return errors;
}

std::string configState(int version, std::optional<int> declared, std::optional<int> rejected) {
  if (!declared) {
    return "unknown";
  }
  if (*declared == version) {
    return "applied";
  }
  if (rejected && *rejected == version) {
    return "rejected";
  }
  return "pending";
}

rdws::types::ServiceResult<ConfigStatus>
DeviceConfigService::status(const std::string& devicePublicId) {
  using Result = rdws::types::ServiceResult<ConfigStatus>;
  const auto config = repo_.findByDevicePublicId(devicePublicId);
  if (!config) {
    return Result::error("Configuration not found", 404);
  }
  const auto lookup = declaredSource_.declared(devicePublicId); // device.diagnostics, by UUID
  if (lookup.statusCode != 200) {
    return Result::error(lookup.errorMessage, lookup.statusCode);
  }
  ConfigStatus s;
  s.version = config->version;
  if (lookup.declared) {
    s.declared = lookup.declared->declared;
    s.rejected = lookup.declared->rejected;
    s.declaredAt = lookup.declared->declaredAt;
  }
  s.state = configState(s.version, s.declared, s.rejected);
  return Result::success(s);
}

std::optional<DeviceConfig> DeviceConfigService::findStored(const std::string& devicePublicId) {
  return repo_.findByDevicePublicId(devicePublicId);
}

std::optional<DeviceConfig>
DeviceConfigService::findByDevicePublicId(const std::string& devicePublicId) {
  auto config = repo_.findByDevicePublicId(devicePublicId);
  if (config && hasStationConfig(*config)) {
    config->config = toApiFormat(config->config, sensors_.findAll(config->devicePublicId));
  }
  return config;
}

ConfigUpdateResult DeviceConfigService::update(const std::string& devicePublicId,
                                               const DeviceConfigUpdate& data) {
  const auto existing = repo_.findByDevicePublicId(devicePublicId);
  if (!existing) {
    return notFound(devicePublicId);
  }
  // Before the validation: a stale patch is a conflict, whatever else is wrong with it
  if (data.expectedVersion && *data.expectedVersion != existing->version) {
    return conflict(*data.expectedVersion, existing->version);
  }

  std::string mergedJson;
  if (hasStationConfig(*existing)) {
    // Merged and checked in the API's format, so a patch can't bring an internal sensor id and
    // the errors only name public ones
    const auto sensors = sensors_.findAll(existing->devicePublicId);
    mergedJson = json::mergePatch(toApiFormat(existing->config, sensors), data.configJson);
    auto errors = validateConfig(mergedJson);
    if (errors.empty()) {
      errors = checkSensors(existing->devicePublicId, sensors, mergedJson);
    }
    if (errors.empty()) {
      errors = checkTriggers(mergedJson);
    }
    if (!errors.empty()) {
      return {.statusCode = 400, .errorMessage = "Invalid weather_station config: " + errors};
    }
    mergedJson = toStoredFormat(mergedJson, sensors);
  } else {
    mergedJson = json::mergePatch(existing->config, data.configJson);
  }

  const auto version =
      repo_.update(existing->deviceId, {.configJson = mergedJson,
                                        .updatedBy = data.updatedBy,
                                        .expectedVersion = data.expectedVersion});
  if (!version) {
    // Changed, or deleted with its device, since it was read above
    const auto current = repo_.findByDevicePublicId(devicePublicId);
    return current && data.expectedVersion ? conflict(*data.expectedVersion, current->version)
                                           : notFound(devicePublicId);
  }
  return {.version = version};
}

} // namespace rdws::device_config

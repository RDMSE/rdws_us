// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "../schemas/capability_schema_registry.h"

#include <gtest/gtest.h>
#include <rapidjson/document.h>
#include <string>

using servicegateway::schemas::CapabilitySchemaRegistry;

namespace {

const std::string kId = "00000000-0000-4000-8000-000000000000";

// The fields refused, separated by spaces; "" when the body is accepted
std::string refused(const std::string& capability, const std::string& body) {
  static const CapabilitySchemaRegistry registry;
  rapidjson::Document doc;
  doc.Parse(body.c_str());
  EXPECT_FALSE(doc.HasParseError()) << body;
  std::string fields;
  for (const auto& error : registry.validate(capability, doc)) {
    fields += (fields.empty() ? "" : " ") + error.field;
  }
  return fields;
}

std::string device(const std::string& type, const std::string& status) {
  return R"({"field_id":")" + kId + R"(","type":")" + type + R"(","status":")" + status + "\"}";
}

std::string sensor(const std::string& type) {
  return R"({"device_id":")" + kId + R"(","type":")" + type + R"(","unit":"x"})";
}

} // namespace

TEST(CapabilitySchemas, DeviceAcceptsEveryTypeAndStatus) {
  for (const std::string capability : {"device.create", "device.update"}) {
    for (const std::string type : {"weather_station", "single_sensor", "gateway", "other"}) {
      for (const std::string status : {"active", "inactive", "maintenance"}) {
        EXPECT_EQ(refused(capability, device(type, status)), "") << capability;
      }
    }
  }
  EXPECT_EQ(refused("device.create", R"({"field_id":")" + kId + R"(","type":"other"})"), "");
}

TEST(CapabilitySchemas, DeviceRefusesUnknownTypeOrStatus) {
  for (const std::string capability : {"device.create", "device.update"}) {
    EXPECT_NE(refused(capability, device("toaster", "active")).find("type"), std::string::npos);
    EXPECT_NE(refused(capability, device("other", "broken")).find("status"), std::string::npos);
    EXPECT_NE(refused(capability, device("other", "")).find("status"), std::string::npos);
  }
}

TEST(CapabilitySchemas, DeviceNameIsOptionalAndNotBlank) {
  const auto named = [](const std::string& name) {
    return R"({"field_id":")" + kId + R"(","type":"other","status":"active","name":)" + name + "}";
  };
  for (const std::string capability : {"device.create", "device.update"}) {
    EXPECT_EQ(refused(capability, named("null")), "");
    EXPECT_EQ(refused(capability, named(R"("Horta")")), "");
    EXPECT_EQ(refused(capability, named("\"" + std::string(100, 'x') + "\"")), "");
    for (const std::string& bad : {std::string(R"("")"), std::string(R"("  ")"), std::string("7"),
                                   "\"" + std::string(101, 'x') + "\""}) {
      EXPECT_NE(refused(capability, named(bad)).find("name"), std::string::npos) << bad;
    }
  }
}

TEST(CapabilitySchemas, SensorTypeIsOneOfTheDatabaseEnum) {
  for (const std::string capability : {"sensor.create", "sensor.update"}) {
    for (const std::string type : {"temperature", "moisture", "ph", "humidity", "luminosity",
                                   "pressure", "co2", "other"}) {
      EXPECT_EQ(refused(capability, sensor(type)), "") << capability << " " << type;
    }
    EXPECT_NE(refused(capability, sensor("noise")).find("type"), std::string::npos);
  }
}

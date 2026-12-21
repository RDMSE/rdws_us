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

TEST(CapabilitySchemas, TextsFitTheirColumns) {
  const auto withText = [](const std::string& field, std::size_t length) {
    return R"({"farm_id":")" + kId + R"(","device_id":")" + kId + R"(","type":"ph",")" + field +
           "\":\"" + std::string(length, 'x') + "\"}";
  };
  for (const std::string capability : {"farm.create", "farm.update", "field.create", "field.update"}) {
    EXPECT_EQ(refused(capability, withText("name", 255)), "") << capability;
    EXPECT_NE(refused(capability, withText("name", 256)).find("name"), std::string::npos)
        << capability;
  }
  for (const std::string capability : {"sensor.create", "sensor.update"}) {
    EXPECT_EQ(refused(capability, withText("unit", 32)), "") << capability;
    EXPECT_NE(refused(capability, withText("unit", 33)).find("unit"), std::string::npos)
        << capability;
  }
}

TEST(CapabilitySchemas, FieldAreaIsANumberThatFits) {
  const auto field = [](const std::string& area) {
    return R"({"farm_id":")" + kId + R"(","name":"a","area_ha":)" + area + "}";
  };
  for (const std::string area : {"0", "12", "12.5", "99999999"}) {
    EXPECT_EQ(refused("field.create", field(area)), "") << area;
  }
  for (const std::string area : {"-1", "100000000", R"("12.5")", "null"}) {
    EXPECT_NE(refused("field.create", field(area)).find("area_ha"), std::string::npos) << area;
  }
}

TEST(CapabilitySchemas, FarmLocationIsAWholePlaceOnTheMap) {
  const auto farm = [](const std::string& location) {
    return R"({"name":"a","location":)" + location + "}";
  };
  for (const std::string capability : {"farm.create", "farm.update"}) {
    EXPECT_EQ(refused(capability, farm(R"({"lat":-90,"lng":180})")), "") << capability;
    EXPECT_EQ(refused(capability, farm(R"({"lat":-22.9,"lng":-47.1})")), "") << capability;
    for (const std::string location :
         {R"({"lat":90.1,"lng":0})", R"({"lat":0,"lng":-181})", R"({"lat":1})", R"({"lng":1})",
          "{}", R"({"lat":"1","lng":"2"})", "null"}) {
      EXPECT_NE(refused(capability, farm(location)).find("location"), std::string::npos)
          << capability << " " << location;
    }
  }
}

TEST(CapabilitySchemas, DeviceLocationIsAWholePlaceAndOnlyAnUpdateClearsIt) {
  const auto device = [](const std::string& location) {
    return R"({"field_id":")" + kId + R"(","type":"other","status":"active","location":)" +
           location + "}";
  };
  for (const std::string capability : {"device.create", "device.update"}) {
    EXPECT_EQ(refused(capability, device(R"({"lat":-22.9,"lng":-47.1})")), "") << capability;
    for (const std::string location :
         {R"({"lat":90.1,"lng":0})", R"({"lat":0,"lng":-181})", R"({"lat":1})", "{}",
          R"({"lat":"1","lng":"2"})", "\"here\""}) {
      EXPECT_NE(refused(capability, device(location)).find("location"), std::string::npos)
          << capability << " " << location;
    }
  }
  EXPECT_EQ(refused("device.update", device("null")), "");
  EXPECT_NE(refused("device.create", device("null")), "");
}

TEST(CapabilitySchemas, ConfigVersionIsOptionalAndAPositiveInteger) {
  const auto withVersion = [](const std::string& version) {
    return refused("device_config.update", R"({"config":{},"version":)" + version + "}");
  };
  EXPECT_EQ(refused("device_config.update", R"({"config":{}})"), "");
  EXPECT_EQ(withVersion("38"), "");
  for (const std::string version : {"0", "-1", "1.5", "\"38\"", "null", "2147483648"}) {
    EXPECT_NE(withVersion(version).find("version"), std::string::npos) << version;
  }
}

TEST(CapabilitySchemas, FarmMemberRoleIsOperatorOrViewer) {
  EXPECT_EQ(refused("farm_member.set", R"({"role":"operator"})"), "");
  EXPECT_EQ(refused("farm_member.set", R"({"role":"viewer"})"), "");
  EXPECT_NE(refused("farm_member.set", R"({"role":"admin"})"), "");
  EXPECT_NE(refused("farm_member.set", R"({})"), "");
}

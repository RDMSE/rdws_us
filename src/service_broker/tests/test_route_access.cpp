// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

// Every route of routes.json says who may use it (docs/Plano_Acesso_Fazendas.md). A new route
// fails here until it is added to the table, so that a route under a farm can't ship without
// its farm check.

#include <rapidjson/document.h>

#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <map>
#include <set>
#include <string>

namespace {

enum class Access {
  Public, // no token
  Admin,  // requireAdmin, global
  Farm,   // the caller's role on the farm the row sits under (checkFarm, farm_access.h)
};

const std::map<std::string, Access>& table() {
  static const std::map<std::string, Access> kTable = {
      {"auth.login", Access::Public},

      {"user.list", Access::Admin},
      {"farm.create", Access::Admin},
      {"device_credential.rotate", Access::Admin},
      {"device_credential.revoke", Access::Admin},
      // Firmware is global: a rollout reaches devices of several farms (A10)
      {"firmware_image.create", Access::Admin},
      {"firmware_image.list", Access::Admin},
      {"firmware_image.withdraw", Access::Admin},
      {"firmware_target.set", Access::Admin},
      {"firmware_target.retry", Access::Admin},
      {"firmware_ota.set", Access::Admin},
      {"firmware.status", Access::Admin},
      {"firmware_rollout.create", Access::Admin},
      {"firmware_rollout.list", Access::Admin},
      {"firmware_rollout.get", Access::Admin},
      {"firmware_rollout.release", Access::Admin},
      {"firmware_rollout.stop", Access::Admin},

      {"farm.list", Access::Farm},
      {"farm.get", Access::Farm},
      // An admin, or the farm's owner (FarmMemberService)
      {"farm_member.list", Access::Farm},
      {"farm_member.set", Access::Farm},
      {"farm_member.delete", Access::Farm},
      {"farm.update", Access::Farm},
      {"farm.delete", Access::Farm},
      {"field.list", Access::Farm},
      {"field.get", Access::Farm},
      {"field.create", Access::Farm},
      {"field.update", Access::Farm},
      {"field.delete", Access::Farm},
      {"device.list", Access::Farm},
      {"device.get", Access::Farm},
      {"device.create", Access::Farm},
      {"device.update", Access::Farm},
      {"device.delete", Access::Farm},
      {"device.diagnostics", Access::Farm},
      {"device_config.get", Access::Farm},
      {"device_config.update", Access::Farm},
      {"device_config.status", Access::Farm},
      {"sensor.list", Access::Farm},
      {"sensor.get", Access::Farm},
      {"sensor.create", Access::Farm},
      {"sensor.update", Access::Farm},
      {"sensor.delete", Access::Farm},
      {"sensor_reading.list", Access::Farm},
      {"sensor_reading.get", Access::Farm},
  };
  return kTable;
}

std::set<std::string> routedCapabilities() {
  std::ifstream file(RDWS_ROUTES_FILE);
  const std::string text(std::istreambuf_iterator<char>(file), {});
  rapidjson::Document routes;
  routes.Parse(text.c_str());
  std::set<std::string> out;
  if (routes.HasParseError() || !routes.IsArray()) {
    ADD_FAILURE() << "routes.json is not a JSON array";
    return out;
  }
  for (const auto& route : routes.GetArray()) {
    if (route.HasMember("enabled") && route["enabled"].IsBool() && !route["enabled"].GetBool()) {
      continue;
    }
    out.insert(route["inputCapability"].GetString());
  }
  return out;
}

} // namespace

TEST(RouteAccess, EveryRouteIsClassified) {
  const auto routed = routedCapabilities();
  ASSERT_FALSE(routed.empty());
  for (const auto& cap : routed) {
    EXPECT_TRUE(table().contains(cap))
        << cap << " has a route but no access class: add it to the table, with its check";
  }
}

TEST(RouteAccess, TableHasNoRouteThatIsGone) {
  const auto routed = routedCapabilities();
  for (const auto& [cap, access] : table()) {
    EXPECT_TRUE(routed.contains(cap)) << cap << " is in the table but has no route";
  }
}

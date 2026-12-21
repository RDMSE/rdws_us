// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// DeviceConfigService — capabilities: device_config.get, device_config.update,
// device_config.status, and the internal device_config.ref (the config as the station gets it).
// Path parameter {id} is the device's public id (UUID); the row carries a copy of it (V21).
//
// device_config is 1:1 with device (see Plano_DB_IOT_Sensors.md) — a default
// empty config ('{}') is created alongside the device via a trigger in Postgres
// (db/migrations/V3__device_config_one_to_one.sql), so there is no
// device_config.create nor device_config.delete: only GET (always exists) and UPDATE
// (merge patch — see src/shared/utils/json_merge.h).
//
// A user reads the config of the devices of their farms and changes it as the farm's operator,
// the farm found through device.ref (docs/Plano_Acesso_Fazendas.md).

#include "../../shared/broker/ServiceClient.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/repository/DeviceConfigRepository.h"
#include "../../shared/repository/SensorRepository.h"
#include "../../shared/service/DeviceConfigService.h"
#include "../../shared/utils/authorization.h"
#include "../../shared/utils/json_helper.h"
#include "../../shared/utils/lambda_params_helper.h"
#include "../../shared/utils/capability_router.h"
#include "../../shared/utils/response_helper.h"
#include "../../shared/utils/profiler.h"
#include "../../shared/utils/validation.h"

#include "../../shared/utils/logger.h"
#include "rdws_version.h"
#include "../../shared/service/client/DeviceDiagnosticsClient.h"
#include "../../shared/service/client/DeviceServiceClient.h"
#include "../../shared/service/client/FarmServiceClient.h"
#include "../../shared/utils/farm_access.h"

#include <atomic>
#include <csignal>
#include <memory>
#include <mutex>
#include <rapidjson/document.h>
#include <string>
#include <utility>

namespace json = rdws::utils::json;
using namespace servicegateway;
using namespace rdws::database;
using namespace rdws::device_config;
using rdws::utils::isUuid;
using rdws::utils::ResponseHelper;
using json::JsonObj;
namespace logger = rdws::utils::logger;

class AppDeviceConfigService {
private:
  ServiceIdentity identity;
  std::unique_ptr<ServiceClient> client;
  std::string gatewayAddress;
  std::atomic<bool> running{false};

  // DB/repo/svc — declared in dependency order
  PostgreSQLDatabase db_;
  // The requests share db_: one at a time (serialized), each request whole
  std::mutex dbMutex_;
  DeviceConfigRepository repo_;
  rdws::sensor::SensorRepository sensorRepo_;
  // Binds to `client` (still unset here): asks device_service for what the station declared,
  // through the gateway, instead of reading device_telemetry
  rdws::device::DeviceDiagnosticsClient declaredSource_;
  // The farm of the path's device, and the caller's role on it
  rdws::device::DeviceServiceClient devices_;
  rdws::farm::FarmServiceClient farmAccess_;
  rdws::device_config::DeviceConfigService svc_;

public:
  AppDeviceConfigService(const std::string& serviceId, const std::string& machineName,
                         std::string broker)
      : gatewayAddress(std::move(broker)), repo_(db_), sensorRepo_(db_), declaredSource_(client),
        devices_(client), farmAccess_(client), svc_(repo_, sensorRepo_, declaredSource_) {
    identity.machineName = machineName;
    identity.serviceName = "device_config_service";
    identity.serviceId = serviceId;
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 20;
    identity.capabilities = {"device_config.get", "device_config.update", "device_config.status",
                             "device_config.ref"};
  }

  bool initialize() {
    client = std::make_unique<ServiceClient>(identity, gatewayAddress);
    client->setRequestHandler(serialized(
        dbMutex_, [this](const rapidjson::Document& req) { return processRequest(req); }));
    return true;
  }

  void run() {
    running.store(true);
    logger::info("DeviceConfigService starting", identity.serviceId);
    while (running.load()) {
      client->run();
      if (!running.load()) {
        break;
      }
      logger::warn("Reconnecting in 3s", identity.serviceId);
      std::this_thread::sleep_for(std::chrono::seconds(3));
      client = std::make_unique<ServiceClient>(identity, gatewayAddress);
      client->setRequestHandler(serialized(
          dbMutex_, [this](const rapidjson::Document& req) { return processRequest(req); }));
    }
    logger::info("DeviceConfigService stopped", identity.serviceId);
  }

  void shutdown() {
    running.store(false);
    if (client) {
      client->stop();
    }
  }

private:
  [[nodiscard]] rapidjson::Document processRequest(const rapidjson::Document& request) {

    const auto cap = json::getString(request, "capability").value_or("");
    logger::info("Dispatching capability", cap);

    static const std::unordered_map<
        std::string,
        rdws::utils::CapabilityHandler<rdws::device_config::DeviceConfigService>>
        handlers = {
            {"device_config.get", handleGet},
            {"device_config.update", handleUpdate},
            {"device_config.status", handleStatus},
            {"device_config.ref", handleRef},
        };

    try {
      rdws::utils::Profiler profiler(identity.serviceId);
      auto t = profiler.scoped(cap);
      if (cap != "device_config.ref") {
        const auto need = cap == "device_config.update" ? rdws::utils::FarmRole::Operator
                                                        : rdws::utils::FarmRole::Viewer;
        if (auto denied = checkDevice(request, need)) {
          return std::move(*denied);
        }
      }
      const rdws::utils::CapabilityContext ctx{request, profiler};
      return rdws::utils::dispatchCapability(cap, ctx, svc_, handlers);
    } catch (const std::exception& e) {
      logger::error("Request error", identity.serviceId + " " + e.what());
      return ResponseHelper::returnErrorDoc("Internal server error", 500);
    }
  }

  // The caller needs `need` on the farm of the path's device. A malformed id passes, for the
  // handler's 400.
  [[nodiscard]] std::optional<rapidjson::Document> checkDevice(const rapidjson::Document& req,
                                                               rdws::utils::FarmRole need) {
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (!isUuid(id) || rdws::utils::unrestricted(req)) {
      return std::nullopt;
    }
    const auto device = devices_.resolve(id);
    if (!device.found) {
      return ResponseHelper::returnErrorDoc(
          device.statusCode == 404 ? "Device not found" : device.errorMessage, device.statusCode);
    }
    return rdws::utils::checkFarm(req, farmAccess_, device.farmPublicId, need);
  }

  static rapidjson::Document handleGet(const rdws::utils::CapabilityContext& ctx,
                                       rdws::device_config::DeviceConfigService& svc) {
    const auto& req = ctx.request;
    const std::string deviceId = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (deviceId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(deviceId)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const auto cfg = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findByDevicePublicId(deviceId); // sensors by their public ids
    }();
    if (!cfg) {
      return ResponseHelper::returnErrorDoc("Configuration not found", 404);
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      JsonObj obj(alloc);
      // The device's public id; the config row's own id is internal (the config is 1:1)
      obj.set("deviceId", cfg->devicePublicId)
          .setJsonOrString("config", cfg->config)
          .set("version", cfg->version)
          .set("createdAt", cfg->createdAt);
      if (!cfg->updatedAt.empty()) {
        obj.set("updatedAt", cfg->updatedAt);
      }
      if (!cfg->updatedBy.empty()) {
        obj.set("updatedBy", cfg->updatedBy);
      }
      return obj.take();
    });
  }

  // {"version", "config"} as stored, with the internal sensor ids of the station's protocol: for
  // IngestionService, which delivers it. Internal only.
  static rapidjson::Document handleRef(const rdws::utils::CapabilityContext& ctx,
                                       rdws::device_config::DeviceConfigService& svc) {
    if (auto denied = rdws::utils::requireInternal(ctx.request)) {
      return std::move(*denied);
    }
    const std::string deviceId =
        rdws::utils::LambdaParamsHelper::getPathParam(ctx.request, "id");
    if (!isUuid(deviceId)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const auto cfg = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findStored(deviceId);
    }();
    if (!cfg) {
      return ResponseHelper::returnErrorDoc("Configuration not found", 404);
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      JsonObj obj(alloc);
      obj.set("version", cfg->version).setJsonOrString("config", cfg->config);
      return obj.take();
    });
  }

  // {"version", "declared", "rejected", "state", "declaredAt"}; declared/rejected/declaredAt are
  // null when the station never declared or isn't refusing anything.
  static rapidjson::Document handleStatus(const rdws::utils::CapabilityContext& ctx,
                                          rdws::device_config::DeviceConfigService& svc) {
    const std::string deviceId =
        rdws::utils::LambdaParamsHelper::getPathParam(ctx.request, "id");
    if (deviceId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(deviceId)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.status(deviceId);
    }();
    if (!result.isSuccess()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }
    const auto* status = &result.getData();

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      JsonObj obj(alloc);
      obj.set("version", status->version)
          .setOrNull("declared", status->declared)
          .setOrNull("rejected", status->rejected)
          .set("state", status->state);
      if (status->declaredAt.empty()) {
        obj.setNull("declaredAt");
      } else {
        obj.set("declaredAt", status->declaredAt);
      }
      return obj.take();
    });
  }

  static rapidjson::Document handleUpdate(const rdws::utils::CapabilityContext& ctx,
                                          rdws::device_config::DeviceConfigService& svc) {
    const auto& req = ctx.request;
    const std::string deviceId = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (deviceId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(deviceId)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    std::string configJson;
    if (const auto configField = req.FindMember("config"); configField != req.MemberEnd()) {
      configJson = json::docToString(configField->value);
    }
    if (configJson.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: config", 400);
    }

    // Optional. Present but not usable is an error, never a silent "no check"
    std::optional<int> expectedVersion;
    if (req.HasMember("version")) {
      expectedVersion = json::getInt(req, "version");
      if (!expectedVersion) {
        return ResponseHelper::returnErrorDoc("Invalid field: version must be an integer", 400);
      }
    }

    const DeviceConfigUpdate data{.configJson = configJson,
                                  .updatedBy = json::getActorSubjectOrDefault(req),
                                  .expectedVersion = expectedVersion};
    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.update(deviceId, data);
    const auto versionObject = [&](auto& alloc) {
      JsonObj obj(alloc);
      obj.set("version", *result.version);
      return obj.take();
    };
    if (result.isSuccess()) {
      return ResponseHelper::returnDataDoc(versionObject);
    }
    if (!result.version) {
      return ResponseHelper::returnErrorDoc(result.errorMessage, result.statusCode);
    }
    rapidjson::Document detailsDoc; // 409: the version the client should read again
    const rapidjson::Value details = versionObject(detailsDoc.GetAllocator());
    return ResponseHelper::returnErrorDoc(result.errorMessage, result.statusCode, &details);
  }
};

static AppDeviceConfigService* gService = nullptr;

void signalHandler(int sig) {
  if (gService && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(int argc, char* argv[]) {
  std::string serviceId = "device_config_001";
  std::string machineName = "localhost";
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  if (argc >= 4) {
    serviceId = argv[1];
    machineName = argv[2];
    gatewayAddress = argv[3];
  } else if (argc >= 2 && std::string(argv[1]) == "--dev") {
    serviceId = "device_config_dev";
    machineName = "dev-machine";
  }

  logger::init("device_config_service", "info", serviceId);

  AppDeviceConfigService service(serviceId, machineName, gatewayAddress);
  gService = &service;
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service.initialize()) {
    logger::error("Failed to initialize DeviceConfigService");
    return 1;
  }
  service.run();
  return 0;
}

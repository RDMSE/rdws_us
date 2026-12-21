// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// SensorService — capabilities: sensor.list, sensor.get, sensor.create, sensor.update,
// sensor.delete, plus internal-only sensor.list_owners (not in routes.json; IngestionService's
// sensor_id -> {device_id, unit} cache, Plano_Telemetria.md Fase 0/DP1) and sensor.ref. The API
// addresses a sensor, and its device, by public id (UUID); the internal ids stay in the backend
// and in the station protocol (SenML names, the config's onboard[].sensor_id). A user sees the
// sensors of their farms and changes them as the farm's operator, the farm found through the
// sensor's device (docs/Plano_Acesso_Fazendas.md).
//

#include "../../shared/broker/ServiceClient.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/repository/SensorRepository.h"
#include "../../shared/service/SensorService.h"
#include "../../shared/service/client/DeviceServiceClient.h"
#include "../../shared/service/client/FarmServiceClient.h"
#include "../../shared/utils/delete_handler.h"
#include "../../shared/utils/farm_access.h"
#include "../../shared/utils/json_helper.h"
#include "../../shared/utils/lambda_params_helper.h"
#include "../../shared/utils/capability_router.h"
#include "../../shared/utils/profiler.h"
#include "../../shared/utils/response_helper.h"
#include "../../shared/utils/validation.h"

#include "../../shared/utils/logger.h"
#include "rdws_version.h"

#include <atomic>
#include <csignal>
#include <memory>
#include <mutex>
#include <rapidjson/document.h>
#include <string>
#include <utility>

using namespace servicegateway;
using namespace rdws::database;
using namespace rdws::sensor;
using rdws::utils::isNumericId;
using rdws::utils::isUuid;
using rdws::utils::FarmRole;
using rdws::utils::ResponseHelper;
namespace logger = rdws::utils::logger;
namespace json = rdws::utils::json;

namespace {

rapidjson::Value sensorToJson(const Sensor& s, rapidjson::Document::AllocatorType& alloc) {
  json::JsonObj obj(alloc);
  obj.set("id", s.publicId)
      .set("device_id", s.devicePublicId)
      .set("type", s.type)
      .set("unit", s.unit)
      .set("created_at", s.createdAt);
  if (!s.location.empty()) {
    obj.set("location", s.location);
  }
  if (!s.updatedAt.empty()) {
    obj.set("updated_at", s.updatedAt);
  }
  if (!s.updatedBy.empty()) {
    obj.set("updated_by", s.updatedBy);
  }
  return obj.take();
}

} // namespace

class AppSensorService {
private:
  ServiceIdentity identity;
  std::unique_ptr<ServiceClient> client;
  std::string gatewayAddress;
  std::atomic<bool> running{false};

  // DB/repo/svc — declared in dependency order. deviceValidator_ binds to `client` (still unset
  // at this point) and resolves device_id UUIDs via device_service through the gateway.
  PostgreSQLDatabase db_;
  // The requests share db_: one at a time (serialized), each request whole
  std::mutex dbMutex_;
  SensorRepository repo_;
  rdws::device::DeviceServiceClient deviceValidator_;
  // The caller's role on the sensor's farm
  rdws::farm::FarmServiceClient farmAccess_;
  rdws::sensor::SensorService svc_;

public:
  AppSensorService(const std::string& serviceId, const std::string& machineName, std::string broker)
      : gatewayAddress(std::move(broker)), repo_(db_), deviceValidator_(client),
        farmAccess_(client), svc_(repo_, deviceValidator_) {
    identity.machineName = machineName;
    identity.serviceName = "sensor_service";
    identity.serviceId = serviceId;
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 20;
    identity.capabilities = {"sensor.list",   "sensor.get",    "sensor.create",
                             "sensor.update", "sensor.delete", "sensor.list_owners",
                             "sensor.ref"};
  }

  bool initialize() {
    client = std::make_unique<ServiceClient>(identity, gatewayAddress);
    client->setRequestHandler(serialized(
        dbMutex_, [this](const rapidjson::Document& req) { return processRequest(req); }));
    return true;
  }

  void run() {
    running.store(true);
    logger::info("SensorService starting", identity.serviceId);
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
    logger::info("SensorService stopped", identity.serviceId);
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

    using Svc = rdws::sensor::SensorService;
    using Ctx = rdws::utils::CapabilityContext;
    const std::unordered_map<std::string, rdws::utils::CapabilityHandler<Svc>> handlers = {
        {"sensor.list", [this](const Ctx& ctx, Svc& svc) { return handleList(ctx, svc); }},
        {"sensor.get", [this](const Ctx& ctx, Svc& svc) { return handleGet(ctx, svc); }},
        {"sensor.create", [this](const Ctx& ctx, Svc& svc) { return handleCreate(ctx, svc); }},
        {"sensor.update", [this](const Ctx& ctx, Svc& svc) { return handleUpdate(ctx, svc); }},
        {"sensor.delete",
         [this](const Ctx& ctx, Svc& svc) {
           return rdws::utils::handleDeleteWithPreview(
               ctx, db_, DeletionScope::Sensor, "Sensor", [&](bool preview) {
                 const auto id = rdws::utils::LambdaParamsHelper::getPathParam(ctx.request, "id");
                 const auto sensor = isUuid(id) ? svc.findByPublicId(id) : std::nullopt;
                 return sensor ? checkDevice(ctx.request, sensor->devicePublicId,
                                             preview ? FarmRole::Viewer : FarmRole::Operator)
                               : std::nullopt;
               });
         }},
        {"sensor.list_owners", handleListOwners},
        {"sensor.ref", [this](const Ctx& ctx, Svc& svc) { return handleRef(ctx, svc); }},
    };

    try {
      rdws::utils::Profiler profiler(identity.serviceId);
      auto t = profiler.scoped(cap);
      const rdws::utils::CapabilityContext ctx{request, profiler};
      return rdws::utils::dispatchCapability(cap, ctx, svc_, handlers);
    } catch (const std::exception& e) {
      logger::error("Request error", identity.serviceId + " " + e.what());
      return ResponseHelper::returnErrorDoc("Internal server error", 500);
    }
  }

  // The caller needs `need` on the farm of the device `devicePublicId`
  [[nodiscard]] std::optional<rapidjson::Document> checkDevice(const rapidjson::Value& req,
                                                               const std::string& devicePublicId,
                                                               FarmRole need) {
    if (rdws::utils::unrestricted(req)) {
      return std::nullopt;
    }
    const auto device = deviceValidator_.resolve(devicePublicId);
    if (!device.found) {
      return ResponseHelper::returnErrorDoc(
          device.statusCode == 404 ? "Device not found" : device.errorMessage, device.statusCode);
    }
    return rdws::utils::checkFarm(req, farmAccess_, device.farmPublicId, need);
  }

  // With device_id, that device's sensors (403 without access to its farm); without, the
  // sensors of the farms the caller sees
  rapidjson::Document handleList(const rdws::utils::CapabilityContext& ctx,
                                 rdws::sensor::SensorService& svc) {
    const auto& req = ctx.request;
    const std::string deviceId =
        rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "device_id");
    if (!deviceId.empty() && !isUuid(deviceId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: device_id must be a UUID", 400);
    }
    std::vector<Sensor> sensors;
    if (!deviceId.empty()) {
      if (auto denied = checkDevice(req, deviceId, FarmRole::Viewer)) {
        return std::move(*denied);
      }
      const auto result = [&] {
        auto t = ctx.profiler.scoped("db.query");
        return svc.findAll(deviceId);
      }();
      if (result.isError()) {
        return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
      }
      sensors = result.getData();
    } else {
      const auto scope = rdws::utils::farmScopeOf(req, farmAccess_);
      if (scope.isError()) {
        return ResponseHelper::returnErrorDoc(scope.getErrorMessage(), scope.getStatusCode());
      }
      if (scope.getData().all) {
        auto t = ctx.profiler.scoped("db.query");
        sensors = svc.findAll().getData();
      } else {
        const auto devices = deviceValidator_.inFarms(scope.getData().farms);
        if (devices.isError()) {
          return ResponseHelper::returnErrorDoc(devices.getErrorMessage(),
                                                devices.getStatusCode());
        }
        auto t = ctx.profiler.scoped("db.query");
        sensors = svc.findInDevices(devices.getData());
      }
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& s : sensors) {
        arr.PushBack(sensorToJson(s, alloc), alloc);
      }
      return arr;
    });
  }

  // Bulk sensor_id -> {device_id, unit}, so IngestionService can drop readings for sensors that
  // don't belong to the device authenticated by the DTLS PSK, and convert SenML units to
  // sensors.unit (Plano_Telemetria.md, DP1).
  static rapidjson::Document handleListOwners(const rdws::utils::CapabilityContext& ctx,
                                              rdws::sensor::SensorService& svc) {
    const auto sensors = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.listOwners();
    }();

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& s : sensors) {
        arr.PushBack(json::JsonObj(alloc)
                         .set("id", s.id)
                         .set("device_id", s.deviceId)
                         .set("unit", s.unit)
                         .take(),
                     alloc);
      }
      return arr;
    });
  }

  rapidjson::Document handleGet(const rdws::utils::CapabilityContext& ctx,
                                rdws::sensor::SensorService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (id.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const auto sensor = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findByPublicId(id);
    }();
    if (!sensor) {
      return ResponseHelper::returnErrorDoc("Sensor not found", 404);
    }
    if (auto denied = checkDevice(req, sensor->devicePublicId, FarmRole::Viewer)) {
      return std::move(*denied);
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) { return sensorToJson(*sensor, alloc); });
  }

  rapidjson::Document handleCreate(const rdws::utils::CapabilityContext& ctx,
                                   rdws::sensor::SensorService& svc) {
    const auto& req = ctx.request;
    const auto deviceId = json::getString(req, "device_id").value_or(std::string{});
    const auto type = json::getString(req, "type").value_or(std::string{});
    const auto unit = json::getString(req, "unit").value_or(std::string{});

    if (deviceId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: device_id", 400);
    }
    if (!isUuid(deviceId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: device_id must be a UUID", 400);
    }
    if (type.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: type", 400);
    }
    if (unit.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: unit", 400);
    }

    if (auto denied = checkDevice(req, deviceId, FarmRole::Operator)) {
      return std::move(*denied);
    }
    const SensorCreate data{
        .devicePublicId = deviceId,
        .type = type,
        .unit = unit,
        .updatedBy = json::getActorSubjectOrDefault(req)
    };
    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.create(data);
    }();
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) { return json::JsonObj(alloc).set("id", result.getData()).take(); },
        201);
  }

  rapidjson::Document handleUpdate(const rdws::utils::CapabilityContext& ctx,
                                   rdws::sensor::SensorService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    const std::string type = json::getString(req, "type").value_or(std::string{});
    const std::string unit = json::getString(req, "unit").value_or(std::string{});

    if (id.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }
    if (type.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: type", 400);
    }
    if (unit.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: unit", 400);
    }

    const SensorUpdate data{
        .type = type,
        .unit = unit,
        .updatedBy = json::getActorSubjectOrDefault(req)
    };
    if (const auto sensor = svc.findByPublicId(id)) {
      if (auto denied = checkDevice(req, sensor->devicePublicId, FarmRole::Operator)) {
        return std::move(*denied);
      }
    }
    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.update(id, data);
    return result.isSuccess()
               ? ResponseHelper::returnSuccessDoc()
               : ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
  }

  // Internal: both ids of a sensor (and of its device), by the internal "id" or by "public_id".
  // sensor_reading_service uses it to turn the path's sensor UUID into the internal id that
  // sensor_readings is keyed by. No routing rule exposes it (so HTTP /invoke refuses it), and
  // an HTTP caller's identity is refused here too, so internal ids can't leak to a client.
  rapidjson::Document handleRef(const rdws::utils::CapabilityContext& ctx,
                                rdws::sensor::SensorService& svc) {
    const auto& req = ctx.request;
    if (json::hasActorIdentity(req)) {
      return ResponseHelper::returnErrorDoc("Forbidden: internal capability", 403);
    }
    const std::string id = json::getString(req, "id").value_or(std::string{});
    const std::string publicId = json::getString(req, "public_id").value_or(std::string{});
    if (id.empty() == publicId.empty()) {
      return ResponseHelper::returnErrorDoc("Give exactly one of: id, public_id", 400);
    }
    if (!id.empty() && !isNumericId(id)) {
      return ResponseHelper::returnErrorDoc("Invalid field: id must be numeric", 400);
    }
    if (!publicId.empty() && !isUuid(publicId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: public_id must be a UUID", 400);
    }

    const auto sensor = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return id.empty() ? svc.findByPublicId(publicId) : svc.findById(id);
    }();
    if (!sensor) {
      return ResponseHelper::returnErrorDoc("Sensor not found", 404);
    }
    // The farm too, for the access checks of the readings
    const auto device = deviceValidator_.resolve(sensor->devicePublicId);
    if (!device.found) {
      return ResponseHelper::returnErrorDoc(device.errorMessage,
                                            device.statusCode == 404 ? 502 : device.statusCode);
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      return json::JsonObj(alloc)
          .set("id", sensor->id)
          .set("public_id", sensor->publicId)
          .set("device_id", sensor->deviceId)
          .set("device_public_id", sensor->devicePublicId)
          .set("farm_public_id", device.farmPublicId)
          .take();
    });
  }
};

static AppSensorService* gService = nullptr;

void signalHandler(const int sig) {
  if (gService && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(const int argc, char* argv[]) {
  std::string serviceId = "sensor_001";
  std::string machineName = "localhost";
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  if (argc >= 4) {
    serviceId = argv[1];
    machineName = argv[2];
    gatewayAddress = argv[3];
  } else if (argc >= 2 && std::string(argv[1]) == "--dev") {
    serviceId = "sensor_dev";
    machineName = "dev-machine";
  }

  logger::init("sensor_service", "info", serviceId);

  AppSensorService service(serviceId, machineName, gatewayAddress);
  gService = &service;
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service.initialize()) {
    logger::error("Failed to initialize SensorService");
    return 1;
  }
  service.run();
  return 0;
}

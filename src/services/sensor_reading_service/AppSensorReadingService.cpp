// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// SensorReadingService — capabilities: sensor_reading.list, sensor_reading.get
// Append-only (read-only via REST — writes come from devices via PersistenceService).
// A user reads the sensors of their farms, the farm found through sensor.ref
// (docs/Plano_Acesso_Fazendas.md).
//

#include "../../shared/broker/ServiceClient.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/repository/SensorReadingRepository.h"
#include "../../shared/service/SensorReadingService.h"
#include "../../shared/service/client/FarmServiceClient.h"
#include "../../shared/service/client/SensorServiceClient.h"
#include "../../shared/utils/farm_access.h"
#include "../../shared/utils/json_helper.h"
#include "../../shared/utils/lambda_params_helper.h"
#include "../../shared/utils/capability_router.h"
#include "../../shared/utils/response_helper.h"
#include "../../shared/utils/profiler.h"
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
using namespace rdws::sensor_reading;
using rdws::utils::isNumericId;
using rdws::utils::isUuid;
using rdws::utils::ResponseHelper;
namespace logger = rdws::utils::logger;

namespace {

// sensorPublicId: the path's sensor; the row only has the internal id. The reading's own id
// stays the sequential one, reachable only under its sensor (findInSensor).
rapidjson::Value readingToJson(const SensorReading& r, const std::string& sensorPublicId,
                               rapidjson::Document::AllocatorType& alloc) {
  return rdws::utils::json::JsonObj(alloc)
      .set("id", r.id)
      .set("sensor_id", sensorPublicId)
      .set("timestamp", r.timestamp)
      .set("value", r.value)
      .set("created_at", r.createdAt)
      .take();
}

rapidjson::Value bucketToJson(const ReadingBucket& b, rapidjson::Document::AllocatorType& alloc) {
  return rdws::utils::json::JsonObj(alloc)
      .set("start", b.start)
      .set("avg", b.avg)
      .set("min", b.min)
      .set("max", b.max)
      .set("count", b.count)
      .take();
}

} // namespace

class AppSensorReadingService {
private:
  ServiceIdentity identity;
  std::unique_ptr<ServiceClient> client;
  std::string gatewayAddress;
  std::atomic<bool> running{false};

  // DB/repo/svc — declared in dependency order. sensorValidator_ binds to `client` (still unset
  // at this point) and resolves the path's sensor UUID via sensor_service through the gateway.
  PostgreSQLDatabase db_;
  // The requests share db_: one at a time (serialized), each request whole
  std::mutex dbMutex_;
  SensorReadingRepository repo_;
  rdws::sensor::SensorServiceClient sensorValidator_;
  // The caller's role on the sensor's farm
  rdws::farm::FarmServiceClient farmAccess_;
  rdws::sensor_reading::SensorReadingService svc_;

public:
  AppSensorReadingService(const std::string& serviceId, const std::string& machineName,
                          std::string broker)
      : gatewayAddress(std::move(broker)), repo_(db_), sensorValidator_(client),
        farmAccess_(client), svc_(repo_, sensorValidator_) {
    identity.machineName = machineName;
    identity.serviceName = "sensor_reading_service";
    identity.serviceId = serviceId;
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 40;
    identity.capabilities = {"sensor_reading.list", "sensor_reading.get"};
  }

  bool initialize() {
    client = std::make_unique<ServiceClient>(identity, gatewayAddress);
    client->setRequestHandler(serialized(
        dbMutex_, [this](const rapidjson::Document& req) { return processRequest(req); }));
    return true;
  }

  void run() {
    running.store(true);
    logger::info("SensorReadingService starting", identity.serviceId);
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
    logger::info("SensorReadingService stopped", identity.serviceId);
  }

  void shutdown() {
    running.store(false);
    if (client) {
      client->stop();
    }
  }

private:
  [[nodiscard]] rapidjson::Document processRequest(const rapidjson::Document& request) {
    const std::string cap = rdws::utils::json::getString(request, "capability").value_or("");
    logger::info("Dispatching capability", cap);

    static const std::unordered_map<
        std::string,
        rdws::utils::CapabilityHandler<rdws::sensor_reading::SensorReadingService>>
        handlers = {
            {"sensor_reading.list", handleList},
            {"sensor_reading.get", handleGet},
        };

    try {
      rdws::utils::Profiler profiler(identity.serviceId);
      auto t = profiler.scoped(cap);
      // Both capabilities read the sensor of the path
      if (auto denied = checkSensor(request)) {
        return std::move(*denied);
      }
      const rdws::utils::CapabilityContext ctx{request, profiler};
      return rdws::utils::dispatchCapability(cap, ctx, svc_, handlers);
    } catch (const std::exception& e) {
      logger::error("Request error", identity.serviceId + " " + e.what());
      return ResponseHelper::returnErrorDoc("Internal server error", 500);
    }
  }

  // The caller must see the farm of the path's sensor. A malformed id passes, for the handler's
  // 400.
  [[nodiscard]] std::optional<rapidjson::Document> checkSensor(const rapidjson::Document& req) {
    const std::string sensorId = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (!isUuid(sensorId) || rdws::utils::unrestricted(req)) {
      return std::nullopt;
    }
    const auto sensor = sensorValidator_.resolve(sensorId);
    if (!sensor.found) {
      return ResponseHelper::returnErrorDoc(
          sensor.statusCode == 404 ? "Sensor not found" : sensor.errorMessage, sensor.statusCode);
    }
    return rdws::utils::checkFarm(req, farmAccess_, sensor.farmPublicId,
                                  rdws::utils::FarmRole::Viewer);
  }

  // GET /sensors/{id}/readings?from=...&to=...&limit=...
  // GET /sensors/{id}/readings?from=...&to=...&bucket=...
  static rapidjson::Document handleList(const rdws::utils::CapabilityContext& ctx,
                                        rdws::sensor_reading::SensorReadingService& svc) {
    const auto& req = ctx.request;
    const std::string sensorId = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (sensorId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(sensorId)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const std::string from = rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "from");
    const std::string to = rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "to");
    const std::string limit = rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "limit");
    const std::string bucket = rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "bucket");
    if (!bucket.empty()) {
      if (!limit.empty()) {
        return ResponseHelper::returnErrorDoc(
            "Invalid query parameter: limit can't be used with bucket", 400);
      }
      return aggregate(ctx, svc, sensorId, from, to, bucket);
    }
    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findBySensor(sensorId, from, to, limit);
    }();
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& r : result.getData()) {
        arr.PushBack(readingToJson(r, sensorId, alloc), alloc);
      }
      return arr;
    });
  }

  static rapidjson::Document aggregate(const rdws::utils::CapabilityContext& ctx,
                                       rdws::sensor_reading::SensorReadingService& svc,
                                       const std::string& sensorId, const std::string& from,
                                       const std::string& to, const std::string& bucket) {
    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.aggregateBySensor(sensorId, from, to, bucket);
    }();
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& b : result.getData()) {
        arr.PushBack(bucketToJson(b, alloc), alloc);
      }
      return arr;
    });
  }

  // GET /sensors/{id}/readings/{rid}
  static rapidjson::Document handleGet(const rdws::utils::CapabilityContext& ctx,
                                       rdws::sensor_reading::SensorReadingService& svc) {
    const auto& req = ctx.request;
    const std::string sensorId = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (sensorId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(sensorId)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }
    std::string rid = rdws::utils::LambdaParamsHelper::getPathParam(req, "rid");
    if (rid.empty()) {
      rid = rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "rid");
    }
    if (rid.empty()) {
      return ResponseHelper::returnErrorDoc("Missing reading id (rid)", 400);
    }
    if (!isNumericId(rid)) {
      return ResponseHelper::returnErrorDoc("Invalid reading id (rid): must be numeric", 400);
    }

    // Only a reading of the path's sensor: before, any rid was reachable under any sensor
    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findInSensor(sensorId, rid);
    }();
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) { return readingToJson(result.getData(), sensorId, alloc); });
  }
};

static AppSensorReadingService* gService = nullptr;

void signalHandler(const int sig) {
  if (gService && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(const int argc, char* argv[]) {
  std::string serviceId = "sensor_reading_001";
  std::string machineName = "localhost";
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  if (argc >= 4) {
    serviceId = argv[1];
    machineName = argv[2];
    gatewayAddress = argv[3];
  } else if (argc >= 2 && std::string(argv[1]) == "--dev") {
    serviceId = "sensor_reading_dev";
    machineName = "dev-machine";
  }

  logger::init("sensor_reading_service", "info", serviceId);

  AppSensorReadingService service(serviceId, machineName, gatewayAddress);
  gService = &service;
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service.initialize()) {
    logger::error("Failed to initialize SensorReadingService");
    return 1;
  }
  service.run();
  return 0;
}

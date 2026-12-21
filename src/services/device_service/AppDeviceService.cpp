// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// DeviceService — the API addresses a device, and its field, by public id (UUID); the internal
// ids stay in the backend (device_telemetry, credentials and the internal capabilities use them).
// Capabilities: device.list, device.get, device.create, device.update,
// device.delete, device_credential.rotate/revoke (admin only, POST
// /devices/{id}/credential/rotate|revoke — Plano_API_REST.md), plus internal-only
// device_credential.get_active/list_active, which return PSK keys: no route in routes.json, so
// the gateway's HTTP /invoke refuses them (404), and the handlers also refuse any request that
// carries an HTTP caller's identity (403), in case a rule is ever added for them. Services reach
// them through ServiceClient::invoke (Plano_DeviceCredentials.md). device_credential.provision
// is not a standalone capability — it only runs atomically inside handleCreate (device.create).
// A user sees the devices of their farms and changes them as the farm's operator, the farm
// found through the device's field (docs/Plano_Acesso_Fazendas.md).
//

#include "../../shared/broker/ServiceClient.h"
#include "../../shared/config/config.h"
#include "../../shared/crypto/credential_cipher.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/geo/outline.h"
#include "../../shared/repository/DeviceCredentialRepository.h"
#include "../../shared/repository/DeviceRepository.h"
#include "../../shared/service/DeviceCredentialService.h"
#include "../../shared/service/DeviceService.h"
#include "../../shared/service/client/FarmServiceClient.h"
#include "../../shared/service/client/FieldServiceClient.h"
#include "../../shared/utils/delete_handler.h"
#include "../../shared/utils/authorization.h"
#include "../../shared/utils/capability_router.h"
#include "../../shared/utils/farm_access.h"
#include "../../shared/utils/json_helper.h"
#include "../../shared/utils/lambda_params_helper.h"
#include "../../shared/utils/profiler.h"
#include "../../shared/utils/response_helper.h"
#include "../../shared/utils/validation.h"

#include "../../shared/utils/logger.h"
#include "rdws_version.h"

#include <atomic>
#include <cstdlib>
#include <csignal>
#include <memory>
#include <mutex>
#include <optional>
#include <algorithm>
#include <cctype>
#include <rapidjson/document.h>
#include <regex>
#include <string>
#include <utility>
#include <variant>

namespace json = rdws::utils::json;
namespace logger = rdws::utils::logger;
using namespace servicegateway;
using namespace rdws::database;
using namespace rdws::device;
using rdws::utils::isNumericId;
using rdws::utils::isUuid;
using rdws::utils::ResponseHelper;
using json::JsonObj;
using rdws::utils::FarmRole;

namespace {

bool isLeapYear(int year) {
  return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

// Aceita "YYYY-MM-DD" ou timestamp ISO 8601 completo (ex. "YYYY-MM-DDTHH:MM:SSZ"), validando
// não só o formato mas também faixas de mês/dia/hora/minuto/segundo (incluindo ano bissexto).
bool isValidInstallationDate(const std::string& value) {
  static const std::regex kPattern(
      R"(^(\d{4})-(\d{2})-(\d{2})([T ](\d{2}):(\d{2}):(\d{2})(\.\d+)?(Z|[+-]\d{2}:?\d{2})?)?$)");
  std::smatch m;
  if (!std::regex_match(value, m, kPattern)) {
    return false;
  }

  const int year = std::stoi(m[1]);
  const int month = std::stoi(m[2]);
  const int day = std::stoi(m[3]);
  if (month < 1 || month > 12) {
    return false;
  }
  static const int kDaysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  int maxDay = kDaysInMonth[month - 1];
  if (month == 2 && isLeapYear(year)) {
    maxDay = 29;
  }
  if (day < 1 || day > maxDay) {
    return false;
  }

  if (m[4].matched) {
    const int hour = std::stoi(m[5]);
    const int minute = std::stoi(m[6]);
    const int second = std::stoi(m[7]);
    if (hour > 23 || minute > 59 || second > 59) {
      return false;
    }

    if (m[9].matched && m[9].str() != "Z") {
      std::string tz = m[9].str(); // "+HH:MM", "+HHMM", "-HH:MM", "-HHMM"
      tz.erase(std::remove(tz.begin(), tz.end(), ':'), tz.end());
      const int offsetHour = std::stoi(tz.substr(1, 2));
      const int offsetMinute = std::stoi(tz.substr(3, 2));
      if (offsetHour > 23 || offsetMinute > 59) {
        return false;
      }
    }
  }
  return true;
}

rapidjson::Value deviceToJson(const Device& d, rapidjson::Document::AllocatorType& alloc) {
  JsonObj obj(alloc);
  obj.set("id", d.publicId)
      .set("field_id", d.fieldPublicId)
      .setOrNull("name", d.name)
      .set("type", d.type)
      .set("status", d.status)
      .set("is_simulated", d.isSimulated);
  if (!d.installationDate.empty()) {
    obj.set("installation_date", d.installationDate);
  }
  if (!d.location.empty()) {
    obj.set("location", d.location);
  }
  obj.setOrNull("location_source",
                d.location.empty() ? std::nullopt
                                   : std::optional<std::string>(d.locationManual ? "manual" : "device"));
  // Always present (null when unknown): the derived indices read them (V17)
  obj.setOrNull("elevation_m", d.elevationM)
      .setOrNull("elevation_source", d.elevationSource);
  obj.setOrNull("last_seen", d.lastSeen)
      .set("expected_interval_s", d.expectedIntervalS)
      .set("silent", d.silent)
      .set("has_active_key", d.hasActiveKey);
  obj.set("created_at", d.createdAt);
  if (!d.updatedAt.empty()) {
    obj.set("updated_at", d.updatedAt);
  }
  if (!d.updatedBy.empty()) {
    obj.set("updated_by", d.updatedBy);
  }
  return obj.take();
}

std::string getenvOrThrow(const char* name) {
  const char* value = std::getenv(name);
  if (value == nullptr || std::string(value).empty()) {
    throw std::runtime_error(std::string("Missing required environment variable: ") + name);
  }
  return value;
}

} // namespace

class AppDeviceService {
private:
  ServiceIdentity identity;
  std::unique_ptr<ServiceClient> client;
  std::string gatewayAddress;
  std::atomic<bool> running{false};

  // DB/repo/svc — declared in dependency order. fieldValidator_ binds to `client`
  // (still unset at this point) and validates field_id FKs via a sync call to
  // field_service through the gateway instead of hitting field_service's own DB.
  PostgreSQLDatabase db_;
  // The requests share db_: one at a time (serialized), each request whole
  std::mutex dbMutex_;
  DeviceRepository repo_;
  rdws::field::FieldServiceClient fieldValidator_;
  // The caller's role on the device's farm
  rdws::farm::FarmServiceClient farmAccess_;
  rdws::device_telemetry::DeviceTelemetryRepository telemetryRepo_;
  rdws::device::DeviceService svc_;

  // device_credentials (Plano_DeviceCredentials.md) — same db_ connection as repo_, so
  // device.create + device_credential.provision (handleCreate below) can be wrapped in
  // one transaction.
  rdws::crypto::CredentialCipher credentialCipher_;
  DeviceCredentialRepository credentialRepo_;
  rdws::device::DeviceCredentialService credentialSvc_;

  // Per-instance handler maps (not function-local statics) so handleCreate can be a
  // member lambda capturing `this` (needed for the device+credential transaction).
  std::unordered_map<std::string, rdws::utils::CapabilityHandler<rdws::device::DeviceService>>
      deviceHandlers_;
  std::unordered_map<std::string,
                     rdws::utils::CapabilityHandler<rdws::device::DeviceCredentialService>>
      credentialHandlers_;

public:
  AppDeviceService(const std::string& serviceId, const std::string& machineName, std::string broker,
                   const std::string& credentialEncryptionKey)
      : gatewayAddress(std::move(broker)), repo_(db_), fieldValidator_(client), farmAccess_(client),
        telemetryRepo_(db_),
        svc_(repo_, fieldValidator_, telemetryRepo_),
        credentialCipher_(credentialEncryptionKey), credentialRepo_(db_),
        credentialSvc_(credentialRepo_, credentialCipher_) {
    identity.machineName = machineName;
    identity.serviceName = "device_service";
    identity.serviceId = serviceId;
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 20;
    identity.capabilities = {
        "device.list",
        "device.get",
        "device.create",
        "device.update",
        "device.delete",
        "device.diagnostics",
        // Exposed over HTTP, admin only (requireAdmin, authorization.h).
        "device_credential.rotate",
        "device_credential.revoke",
        // Internal-only — deliberately absent from routes.json. Note:
        // device_credential.provision is NOT listed here — it's never invoked as a
        // standalone capability, only atomically from within handleCreate (device.create).
        "device_credential.get_active",
        "device_credential.list_active",
        // Internal-only, same reasoning as device_credential.* above: IngestionService
        // reports device position per payload (Plano_Ingestion.md) and shouldn't need
        // type/status just to do that - device.update requires both, this doesn't.
        "device.update_location",
        // Internal-only: both ids of a device, for services that receive a device_id (UUID)
        // and need the internal one for their FK (sensor_service, DeviceServiceClient).
        "device.ref",
        // Internal-only: when a device first declared a firmware build, for the soak of a
        // rollout wave (firmware_service, Plano_OTA.md O17).
        "device.firmware_since",
        // Internal-only: the devices under some farms, for sensor_service's list
        "device.in_farms",
    };

    deviceHandlers_ = {
        {"device.list", [this](const rdws::utils::CapabilityContext& ctx,
                               rdws::device::DeviceService& svc) { return handleList(ctx, svc); }},
        {"device.get", [this](const rdws::utils::CapabilityContext& ctx,
                              rdws::device::DeviceService& svc) { return handleGet(ctx, svc); }},
        {"device.create", [this](const rdws::utils::CapabilityContext& ctx,
                                 rdws::device::DeviceService& svc) {
           return handleCreate(ctx, svc);
         }},
        {"device.update", [this](const rdws::utils::CapabilityContext& ctx,
                                 rdws::device::DeviceService& svc) {
           return handleUpdate(ctx, svc);
         }},
        {"device.update_location", handleUpdateLocation},
        {"device.diagnostics", [this](const rdws::utils::CapabilityContext& ctx,
                                      rdws::device::DeviceService& svc) {
           return handleDiagnostics(ctx, svc);
         }},
        {"device.delete",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::device::DeviceService& svc) {
               return rdws::utils::handleDeleteWithPreview(
                   ctx, db_, DeletionScope::Device, "Device", [&](bool preview) {
                     const auto id =
                         rdws::utils::LambdaParamsHelper::getPathParam(ctx.request, "id");
                     const auto device = isUuid(id) ? svc.findByPublicId(id) : std::nullopt;
                     return device ? checkDevice(ctx.request, *device,
                                                 preview ? FarmRole::Viewer : FarmRole::Operator)
                                   : std::nullopt;
                   });
             }},
        {"device.ref", [this](const rdws::utils::CapabilityContext& ctx,
                              rdws::device::DeviceService& svc) { return handleRef(ctx, svc); }},
        {"device.in_farms", [this](const rdws::utils::CapabilityContext& ctx,
                                   rdws::device::DeviceService& svc) {
           return handleInFarms(ctx, svc);
         }},
        {"device.firmware_since", handleFirmwareSince},
    };
    credentialHandlers_ = {
        {"device_credential.get_active", handleCredentialGetActive},
        {"device_credential.rotate", [this](const rdws::utils::CapabilityContext& ctx,
                                            rdws::device::DeviceCredentialService& svc) {
           return handleCredentialRotate(ctx, svc);
         }},
        {"device_credential.revoke", [this](const rdws::utils::CapabilityContext& ctx,
                                            rdws::device::DeviceCredentialService& svc) {
           return handleCredentialRevoke(ctx, svc);
         }},
        {"device_credential.list_active", handleCredentialListActive},
    };
  }

  bool initialize() {
    client = std::make_unique<ServiceClient>(identity, gatewayAddress);
    client->setRequestHandler(serialized(
        dbMutex_, [this](const rapidjson::Document& req) { return processRequest(req); }));
    return true;
  }

  void run() {
    running.store(true);
    logger::info("DeviceService starting", identity.serviceId);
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
    logger::info("DeviceService stopped", identity.serviceId);
  }

  void shutdown() {
    running.store(false);
    if (client) {
      client->stop();
    }
  }

private:
  [[nodiscard]] rapidjson::Document processRequest(const rapidjson::Document& request) {
    const auto& cap = json::getString(request, "capability").value_or("");
    logger::info("Dispatching capability", cap);

    try {
      rdws::utils::Profiler profiler(identity.serviceId);
      auto t = profiler.scoped(cap);
      const rdws::utils::CapabilityContext ctx{request, profiler};
      if (cap.rfind("device_credential.", 0) == 0) {
        return rdws::utils::dispatchCapability(cap, ctx, credentialSvc_, credentialHandlers_);
      }
      return rdws::utils::dispatchCapability(cap, ctx, svc_, deviceHandlers_);
    } catch (const std::exception& e) {
      logger::error("Request error", identity.serviceId + " " + e.what());
      return ResponseHelper::returnErrorDoc("Internal server error", 500);
    }
  }

  // The caller needs `need` on the farm of the field `fieldPublicId`
  [[nodiscard]] std::optional<rapidjson::Document> checkField(const rapidjson::Value& req,
                                                              const std::string& fieldPublicId,
                                                              FarmRole need) {
    if (rdws::utils::unrestricted(req)) {
      return std::nullopt;
    }
    const auto field = fieldValidator_.resolve(fieldPublicId);
    if (!field.found) {
      return ResponseHelper::returnErrorDoc(
          field.statusCode == 404 ? "Field not found" : field.errorMessage, field.statusCode);
    }
    return rdws::utils::checkFarm(req, farmAccess_, field.farmPublicId, need);
  }

  [[nodiscard]] std::optional<rapidjson::Document>
  checkDevice(const rapidjson::Value& req, const Device& device, FarmRole need) {
    return checkField(req, device.fieldPublicId, need);
  }

  // With field_id, that field's devices (403 without access to its farm); without, the devices
  // of the farms the caller sees
  rapidjson::Document handleList(const rdws::utils::CapabilityContext& ctx,
                                 rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    const std::string fieldId =
        rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "field_id");
    if (!fieldId.empty() && !isUuid(fieldId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: field_id must be a UUID", 400);
    }

    std::vector<Device> devices;
    if (!fieldId.empty()) {
      if (auto denied = checkField(req, fieldId, FarmRole::Viewer)) {
        return std::move(*denied);
      }
      const auto result = [&] {
        auto t = ctx.profiler.scoped("db.query");
        return svc.findAll(fieldId);
      }();
      if (result.isError()) {
        return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
      }
      devices = result.getData();
    } else {
      const auto scope = rdws::utils::farmScopeOf(req, farmAccess_);
      if (scope.isError()) {
        return ResponseHelper::returnErrorDoc(scope.getErrorMessage(), scope.getStatusCode());
      }
      if (scope.getData().all) {
        auto t = ctx.profiler.scoped("db.query");
        devices = svc.findAll().getData();
      } else {
        const auto fields = fieldValidator_.inFarms(scope.getData().farms);
        if (fields.isError()) {
          return ResponseHelper::returnErrorDoc(fields.getErrorMessage(), fields.getStatusCode());
        }
        auto t = ctx.profiler.scoped("db.query");
        devices = svc.findInFields(fields.getData());
      }
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& d : devices) {
        arr.PushBack(deviceToJson(d, alloc), alloc);
      }
      return arr;
    });
  }

  rapidjson::Document handleGet(const rdws::utils::CapabilityContext& ctx,
                                rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (id.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }

    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const auto device = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findByPublicId(id);
    }();
    if (!device) {
      return ResponseHelper::returnErrorDoc("Device not found", 404);
    }
    if (auto denied = checkDevice(req, *device, FarmRole::Viewer)) {
      return std::move(*denied);
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) { return deviceToJson(device.value(), alloc); });
  }

  // Member (not static): provisions a device_credential atomically with device
  // creation, both through db_ (repo_ and credentialRepo_ share the same connection).
  [[nodiscard]] rapidjson::Document handleCreate(const rdws::utils::CapabilityContext& ctx,
                                                 rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    const auto fieldId = json::getString(req, "field_id").value_or(std::string{});
    const auto type = json::getString(req, "type").value_or(std::string{});
    const auto status = json::getString(req, "status").value_or(std::string{});
    const bool isSimulated = json::getBool(req, "is_simulated").value_or(false);

    if (fieldId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: field_id", 400);
    }
    if (!isUuid(fieldId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: field_id must be a UUID", 400);
    }
    if (type.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: type", 400);
    }

    const auto installationDate = json::getString(req, "installation_date").value_or(std::string{});
    if (!installationDate.empty() && !isValidInstallationDate(installationDate)) {
      return ResponseHelper::returnErrorDoc(
          "Invalid field: installation_date must be an ISO 8601 date or timestamp", 400);
    }
    if (auto denied = checkField(req, fieldId, FarmRole::Operator)) {
      return std::move(*denied);
    }
    const DeviceCreate data{.fieldPublicId = fieldId,
                            .name = json::getString(req, "name"),
                            .type = type,
                            .status = status,
                            .installationDate = installationDate,
                            .locationWkt = rdws::geo::pointFromRequest(req),
                            .isSimulated = isSimulated,
                            .updatedBy = json::getActorSubjectOrDefault(req)};

    struct TxGuard {
      PostgreSQLDatabase& db;
      bool active = true;
      ~TxGuard() {
        if (active) {
          try {
            db.rollbackTransaction();
          } catch (const std::exception& e) {
            logger::error("DeviceService: rollback in TxGuard destructor failed", e.what());
          }
        }
      }
      void commit() {
        db.commitTransaction();
        active = false;
      }
    };

    db_.beginTransaction();
    TxGuard txGuard{db_};

    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.create(data);
    }();
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }

    const auto provisioned = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return credentialSvc_.provision(result.getData().id); // keyed by the internal id
    }();
    if (provisioned.isError()) {
      return ResponseHelper::returnErrorDoc(
          "Credential provisioning failed; device creation rolled back: " +
              provisioned.getErrorMessage(),
          500);
    }

    txGuard.commit();
    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) {
          return JsonObj(alloc)
              .set("id", result.getData().publicId)
              .set("psk_identity", provisioned.getData().pskIdentity)
              .set("psk_key", rdws::crypto::toHex(provisioned.getData().pskKeyPlaintext))
              .take();
        },
        201);
  }

  rapidjson::Document handleUpdate(const rdws::utils::CapabilityContext& ctx,
                                   rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    const std::string type = json::getString(req, "type").value_or(std::string{});
    const std::string status = json::getString(req, "status").value_or(std::string{});

    if (id.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }
    if (type.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: type", 400);
    }
    if (status.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: status", 400);
    }

    // elevation_m: absent = keep, null = clear, a number = set with source "manual" (D7)
    DeviceUpdate data{
        .type = type,
        .status = status,
        .updatedBy = json::getActorSubjectOrDefault(req)
    };
    if (const auto elevation = req.FindMember("elevation_m"); elevation != req.MemberEnd()) {
      data.elevationM = elevation->value.IsNumber()
                            ? std::optional<double>(elevation->value.GetDouble())
                            : std::nullopt;
    }
    // name: absent = keep, null = clear
    if (req.HasMember("name")) {
      data.name = json::getString(req, "name");
    }
    // location: absent = keep, null = clear, a whole one (the request schema sees to it) = set
    if (const auto location = req.FindMember("location"); location != req.MemberEnd()) {
      const auto wkt = rdws::geo::pointFromRequest(req);
      if (!location->value.IsNull() && wkt.empty()) {
        return ResponseHelper::returnErrorDoc("Invalid field: location needs lat and lng", 400);
      }
      data.location.emplace(wkt.empty() ? std::nullopt : std::optional(wkt));
    }
    if (const auto device = svc.findByPublicId(id)) {
      if (auto denied = checkDevice(req, *device, FarmRole::Operator)) {
        return std::move(*denied);
      }
    }
    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.update(id, data);
    return result.isSuccess()
               ? ResponseHelper::returnSuccessDoc()
               : ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
  }

  // {"timestamp": "...Z", "data": {...}} — the latest diagnostics snapshot (cfg_version, cfg_rej,
  // boot_count, rssi, fw_version, ...); both null when the device never sent any.
  rapidjson::Document handleDiagnostics(const rdws::utils::CapabilityContext& ctx,
                                        rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (id.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const auto device = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findByPublicId(id);
    }();
    if (!device) {
      return ResponseHelper::returnErrorDoc("Device not found", 404);
    }
    if (auto denied = checkDevice(req, *device, FarmRole::Viewer)) {
      return std::move(*denied);
    }
    const auto snapshot = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.diagnostics(*device);
    }();

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      JsonObj obj(alloc);
      if (snapshot) {
        obj.set("timestamp", snapshot->timestamp).setJsonOrString("data", snapshot->dataJson);
      } else {
        obj.setNull("timestamp").setNull("data");
      }
      return obj.take();
    });
  }

  // Internal-only (not routed via HTTP/routes.json) - device_id comes in the request
  // body rather than a path param, since callers here are other services (IngestionService),
  // not the REST gateway.
  static rapidjson::Document handleUpdateLocation(const rdws::utils::CapabilityContext& ctx,
                                                  rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    const auto deviceId = json::getString(req, "device_id");
    const auto locationWkt = json::getString(req, "location");

    if (!deviceId || deviceId->empty() || !isNumericId(*deviceId)) {
      return ResponseHelper::returnErrorDoc("Missing/invalid field: device_id", 400);
    }
    if (!locationWkt || locationWkt->empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: location", 400);
    }

    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.updateLocation(*deviceId, *locationWkt);
    if (result.isSuccess() && !result.getData()) {
      logger::info("DeviceService: position ignored, the one set through the API stays",
                   "device_id=" + *deviceId);
    }
    return result.isSuccess()
               ? ResponseHelper::returnSuccessDoc()
               : ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
  }

  // Internal: both ids of a device (and of its field), by the internal "id" or by "public_id".
  // No routing rule exposes it (so HTTP /invoke refuses it), and an HTTP caller's identity is
  // refused here too, so internal ids can't leak to a client.
  // {"pathParameters": {"id": <device UUID>}, "build": <16 hex>, "since": "YYYY-MM-DDTHH:MM:SSZ"}
  // -> {"firstSeen": "...Z" | null}: the first diagnostics snapshot declaring that build at or after
  // `since`. Internal only.
  static rapidjson::Document handleFirmwareSince(const rdws::utils::CapabilityContext& ctx,
                                                 rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireInternal(req)) {
      return std::move(*denied);
    }
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Missing/invalid path parameter: id", 400);
    }
    const std::string build = json::getString(req, "build").value_or(std::string{});
    if (!rdws::utils::isBuildId(build)) {
      return ResponseHelper::returnErrorDoc("Missing/invalid field: build (16 lowercase hex)", 400);
    }
    const std::string since = json::getString(req, "since").value_or(std::string{});
    if (!rdws::utils::isUtcSeconds(since)) {
      return ResponseHelper::returnErrorDoc("Missing/invalid field: since (YYYY-MM-DDTHH:MM:SSZ)",
                                            400);
    }

    const auto device = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findByPublicId(id);
    }();
    if (!device) {
      return ResponseHelper::returnErrorDoc("Device not found", 404);
    }
    const auto firstSeen = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.firstDeclaration(*device, build, since);
    }();
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      JsonObj obj(alloc);
      if (firstSeen) {
        obj.set("firstSeen", *firstSeen);
      } else {
        obj.setNull("firstSeen");
      }
      return obj.take();
    });
  }

  rapidjson::Document handleRef(const rdws::utils::CapabilityContext& ctx,
                                rdws::device::DeviceService& svc) {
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

    const auto device = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return id.empty() ? svc.findByPublicId(publicId) : svc.findById(id);
    }();
    if (!device) {
      return ResponseHelper::returnErrorDoc("Device not found", 404);
    }
    // The farm too, for the access checks of the services below the device
    const auto field = fieldValidator_.resolve(device->fieldPublicId);
    if (!field.found) {
      return ResponseHelper::returnErrorDoc(field.errorMessage, field.statusCode == 404 ? 502
                                                                                       : field.statusCode);
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      return JsonObj(alloc)
          .set("id", device->id)
          .set("public_id", device->publicId)
          .set("field_id", device->fieldId)
          .set("field_public_id", device->fieldPublicId)
          .set("farm_public_id", field.farmPublicId)
          .take();
    });
  }

  // Internal: the devices under any of {"farm_ids": [UUID...]}, [{id, public_id, field_id}] with
  // public ids, so that sensor_service can filter its list by the farms a user sees
  rapidjson::Document handleInFarms(const rdws::utils::CapabilityContext& ctx,
                                    rdws::device::DeviceService& svc) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireInternal(req)) {
      return std::move(*denied);
    }
    const auto farmIds = rdws::utils::uuidList(req, "farm_ids");
    if (!farmIds) {
      return ResponseHelper::returnErrorDoc("Invalid field: farm_ids must be an array of UUIDs",
                                            400);
    }
    const auto fields = fieldValidator_.inFarms(*farmIds);
    if (fields.isError()) {
      return ResponseHelper::returnErrorDoc(fields.getErrorMessage(), fields.getStatusCode());
    }
    const auto devices = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findInFields(fields.getData());
    }();
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& d : devices) {
        arr.PushBack(JsonObj(alloc)
                         .set("id", d.id)
                         .set("public_id", d.publicId)
                         .set("field_id", d.fieldPublicId)
                         .take(),
                     alloc);
      }
      return arr;
    });
  }

  // ─── device_credential.* — internal only, never routed via HTTP ──────────────

  static rapidjson::Document
  handleCredentialGetActive(const rdws::utils::CapabilityContext& ctx,
                            rdws::device::DeviceCredentialService& svc) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireInternal(req)) {
      return std::move(*denied);
    }
    const std::string deviceId = json::getString(req, "device_id").value_or(std::string{});
    if (deviceId.empty() || !isNumericId(deviceId)) {
      return ResponseHelper::returnErrorDoc("Missing/invalid field: device_id", 400);
    }

    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.getActive(deviceId);
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      return JsonObj(alloc)
          .set("psk_identity", result.getData().pskIdentity)
          .set("psk_key", rdws::crypto::toHex(result.getData().pskKeyPlaintext))
          .take();
    });
  }

  // The device of /devices/{id}/credential/...: the path carries its public id, the credential
  // table is keyed by the internal one (same domain, so device_service translates it itself).
  // The internal id, or the error response.
  [[nodiscard]] std::variant<std::string, rapidjson::Document>
  credentialDeviceId(const rapidjson::Document& req) {
    const std::string publicId = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (publicId.empty() || !isUuid(publicId)) {
      return ResponseHelper::returnErrorDoc("Missing/invalid device id: must be a UUID", 400);
    }
    const auto device = svc_.findByPublicId(publicId);
    if (!device) {
      return ResponseHelper::returnErrorDoc("Device not found", 404);
    }
    return device->id;
  }

  // Bulk fetch — no device_id filter, returns every active credential. Used by
  // IngestionService to build/refresh its in-memory psk_identity -> {key, device_id} cache.
  static rapidjson::Document
  handleCredentialListActive(const rdws::utils::CapabilityContext& ctx,
                             rdws::device::DeviceCredentialService& svc) {
    if (auto denied = rdws::utils::requireInternal(ctx.request)) {
      return std::move(*denied);
    }
    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.listActive();
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& credential : result.getData()) {
        arr.PushBack(JsonObj(alloc)
                        .set("psk_identity", credential.pskIdentity)
                        .set("psk_key", rdws::crypto::toHex(credential.pskKeyPlaintext))
                        .set("device_id", credential.deviceId)
                        .set("device_public_id", credential.devicePublicId)
                        .take(),
                    alloc);
      }
      return arr;
    });
  }

  [[nodiscard]] rapidjson::Document
  handleCredentialRotate(const rdws::utils::CapabilityContext& ctx,
                         rdws::device::DeviceCredentialService& svc) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireAdmin(req)) {
      return std::move(*denied);
    }
    auto resolved = credentialDeviceId(req);
    if (auto* error = std::get_if<rapidjson::Document>(&resolved)) {
      return std::move(*error);
    }
    const std::string deviceId = std::get<std::string>(resolved);
    logger::info("device_credential.rotate",
                 "device_id=" + deviceId + " by=" + json::getActorSubjectOrDefault(req));

    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.rotate(deviceId);
    if (result.isError()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      return JsonObj(alloc)
          .set("psk_identity", result.getData().pskIdentity)
          .set("psk_key", rdws::crypto::toHex(result.getData().pskKeyPlaintext))
          .take();
    });
  }

  [[nodiscard]] rapidjson::Document
  handleCredentialRevoke(const rdws::utils::CapabilityContext& ctx,
                         rdws::device::DeviceCredentialService& svc) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireAdmin(req)) {
      return std::move(*denied);
    }
    auto resolved = credentialDeviceId(req);
    if (auto* error = std::get_if<rapidjson::Document>(&resolved)) {
      return std::move(*error);
    }
    const std::string deviceId = std::get<std::string>(resolved);
    logger::info("device_credential.revoke",
                 "device_id=" + deviceId + " by=" + json::getActorSubjectOrDefault(req));

    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.revoke(deviceId);
    return result.isSuccess()
               ? ResponseHelper::returnSuccessDoc()
               : ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
  }
};

static AppDeviceService* gService = nullptr;

void signalHandler(int sig) {
  if (gService && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(int argc, char* argv[]) {
  std::string serviceId = "device_001";
  std::string machineName = "localhost";
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  if (argc >= 4) {
    serviceId = argv[1];
    machineName = argv[2];
    gatewayAddress = argv[3];
  } else if (argc >= 2 && std::string(argv[1]) == "--dev") {
    serviceId = "device_dev";
    machineName = "dev-machine";
  }

  logger::init("device_service", "info", serviceId);

  // Constructing Config() loads .env (dev/native runs) into the process environment
  // before we read CREDENTIAL_ENCRYPTION_KEY via plain getenv — in containers this is
  // a no-op since docker-compose already injects env vars directly.
  rdws::Config();

  std::unique_ptr<AppDeviceService> service;
  try {
    const std::string credentialEncryptionKey = getenvOrThrow("CREDENTIAL_ENCRYPTION_KEY");
    service = std::make_unique<AppDeviceService>(serviceId, machineName, gatewayAddress,
                                                 credentialEncryptionKey);
  } catch (const std::exception& e) {
    logger::error("Failed to start DeviceService", e.what());
    return 1;
  }

  gService = service.get();
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service->initialize()) {
    logger::error("Failed to initialize DeviceService");
    return 1;
  }
  service->run();
  return 0;
}

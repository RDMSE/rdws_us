// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// FieldService — capabilities: field.list, field.get, field.create, field.update, field.delete,
// and the internal field.ref and field.in_farms. The API addresses a field, and its farm, by
// public id (UUID); the internal ids never leave the backend, except to other services through
// field.ref. A user sees the fields of their farms and changes them as the farm's operator
// (docs/Plano_Acesso_Fazendas.md).
//

#include "../../shared/broker/ServiceClient.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/geo/outline.h"
#include "../../shared/repository/FieldRepository.h"
#include "../../shared/service/FieldService.h"
#include "../../shared/service/client/FarmServiceClient.h"
#include "../../shared/utils/authorization.h"
#include "../../shared/utils/delete_handler.h"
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

namespace json = rdws::utils::json;
namespace logger = rdws::utils::logger;
using namespace servicegateway;
using namespace rdws::database;
using namespace rdws::field;
using rdws::utils::isNumericId;
using rdws::utils::isUuid;
using rdws::utils::ResponseHelper;
using json::JsonObj;
using rdws::utils::FarmRole;

namespace {

// The old name: refused, so that a client that still sends it doesn't lose the area silently
constexpr auto kOldArea = "Invalid field: area is now area_ha, in hectares";

rapidjson::Value fieldToJson(const Field& f, rapidjson::Document::AllocatorType& alloc) {
  JsonObj obj(alloc);
  obj.set("id", f.publicId)
    .set("farm_id", f.farmPublicId)
    .set("name", f.name)
    .set("created_at", f.createdAt);
  if (!f.area.empty()) {
    obj.set("area_ha", f.area);
  }
  if (!f.geometry.empty()) {
    obj.set("geometry", f.geometry);
  }
  if (!f.updatedAt.empty()) {
    obj.set("updated_at", f.updatedAt);
  }
  if (!f.updatedBy.empty()) {
    obj.set("updated_by", f.updatedBy);
  }
  return obj.take();
}


} // namespace

class AppFieldService {
private:
  ServiceIdentity identity;
  std::unique_ptr<ServiceClient> client;
  std::string gatewayAddress;
  std::atomic<bool> running{false};

  // DB/repo/svc — declared in dependency order. farmValidator_ binds to `client`
  // (still unset at this point) and validates farm_id FKs via a sync call to
  // farm_service through the gateway instead of hitting farm_service's own DB.
  PostgreSQLDatabase db_;
  // The requests share db_: one at a time (serialized), each request whole
  std::mutex dbMutex_;
  FieldRepository repo_;
  rdws::farm::FarmServiceClient farmValidator_;
  rdws::field::FieldService svc_;

public:
  AppFieldService(const std::string& serviceId, const std::string& machineName, std::string broker)
      : gatewayAddress(std::move(broker)), repo_(db_), farmValidator_(client), svc_(repo_, farmValidator_) {
    identity.machineName = machineName;
    identity.serviceName = "field_service";
    identity.serviceId = serviceId;
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 20;
    identity.capabilities = {"field.list",   "field.get",    "field.create", "field.update",
                             "field.delete", "field.ref",    "field.in_farms"};
  }

  bool initialize() {
    client = std::make_unique<ServiceClient>(identity, gatewayAddress);
    client->setRequestHandler(serialized(
        dbMutex_, [this](const rapidjson::Document& req) { return processRequest(req); }));
    return true;
  }

  void run() {
    running.store(true);
    logger::info("FieldService starting", identity.serviceId);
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
    logger::info("FieldService stopped", identity.serviceId);
  }

  void shutdown() {
    running.store(false);
    if (client) {
      client->stop();
    }
  }

private:
  [[nodiscard]] rapidjson::Document processRequest(const rapidjson::Document& request) {
    const std::string cap = json::getString(request, "capability").value_or(std::string{});
    logger::info("Dispatching capability", cap);

    using Svc = rdws::field::FieldService;
    using Ctx = rdws::utils::CapabilityContext;
    const std::unordered_map<std::string, rdws::utils::CapabilityHandler<Svc>> handlers = {
        {"field.list", [this](const Ctx& ctx, Svc& svc) { return handleList(ctx, svc); }},
        {"field.get", [this](const Ctx& ctx, Svc& svc) { return handleGet(ctx, svc); }},
        {"field.create", [this](const Ctx& ctx, Svc& svc) { return handleCreate(ctx, svc); }},
        {"field.update", [this](const Ctx& ctx, Svc& svc) { return handleUpdate(ctx, svc); }},
        {"field.delete",
         [this](const Ctx& ctx, Svc& svc) {
           return rdws::utils::handleDeleteWithPreview(
               ctx, db_, DeletionScope::Field, "Field", [&](bool preview) {
                 return checkField(ctx.request,
                                   rdws::utils::LambdaParamsHelper::getPathParam(ctx.request, "id"),
                                   svc, preview ? FarmRole::Viewer : FarmRole::Operator);
               });
         }},
        {"field.ref", handleRef},
        {"field.in_farms", handleInFarms},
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

  // The field of `id` must be in a farm where the caller has `need`. An id nobody has passes,
  // for the handler's 404.
  [[nodiscard]] std::optional<rapidjson::Document> checkField(const rapidjson::Value& req,
                                                              const std::string& id,
                                                              rdws::field::FieldService& svc,
                                                              FarmRole need) {
    if (!isUuid(id)) {
      return std::nullopt;
    }
    const auto field = svc.findByPublicId(id);
    if (!field) {
      return std::nullopt;
    }
    return rdws::utils::checkFarm(req, farmValidator_, field->farmPublicId, need);
  }

  // With farm_id, that farm's fields (403 without access to it); without, the fields of the
  // farms the caller sees
  rapidjson::Document handleList(const rdws::utils::CapabilityContext& ctx,
                                 rdws::field::FieldService& svc) {
    const auto& req = ctx.request;
    const std::string farmId = rdws::utils::LambdaParamsHelper::getStringQueryParam(req, "farm_id");
    if (!farmId.empty() && !isUuid(farmId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: farm_id must be a UUID", 400);
    }
    std::vector<Field> fields;
    if (!farmId.empty()) {
      if (auto denied = rdws::utils::checkFarm(req, farmValidator_, farmId, FarmRole::Viewer)) {
        return std::move(*denied);
      }
      const auto result = [&] {
        auto t = ctx.profiler.scoped("db.query");
        return svc.findAll(farmId);
      }();
      if (result.isError()) {
        return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
      }
      fields = result.getData();
    } else {
      const auto scope = rdws::utils::farmScopeOf(req, farmValidator_);
      if (scope.isError()) {
        return ResponseHelper::returnErrorDoc(scope.getErrorMessage(), scope.getStatusCode());
      }
      auto t = ctx.profiler.scoped("db.query");
      fields = scope.getData().all ? svc.findAll().getData()
                                   : svc.findInFarms(scope.getData().farms);
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& f : fields) {
        arr.PushBack(fieldToJson(f, alloc), alloc);
      }
      return arr;
    });
  }

  rapidjson::Document handleGet(const rdws::utils::CapabilityContext& ctx,
                                rdws::field::FieldService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (id.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    const auto field = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findByPublicId(id);
    }();
    if (!field) {
      return ResponseHelper::returnErrorDoc("Field not found", 404);
    }
    if (auto denied =
            rdws::utils::checkFarm(req, farmValidator_, field->farmPublicId, FarmRole::Viewer)) {
      return std::move(*denied);
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) { return fieldToJson(field.value(), alloc); });
  }

  rapidjson::Document handleCreate(const rdws::utils::CapabilityContext& ctx,
                                   rdws::field::FieldService& svc) {
    const auto& req = ctx.request;
    std::string farmId = json::getString(req, "farm_id").value_or(std::string{});
    std::string name = json::getString(req, "name").value_or(std::string{});

    if (farmId.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: farm_id", 400);
    }
    if (!isUuid(farmId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: farm_id must be a UUID", 400);
    }
    if (name.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: name", 400);
    }

    if (req.HasMember("area")) {
      return ResponseHelper::returnErrorDoc(kOldArea, 400);
    }

    const auto input = rdws::geo::readCreate(req);
    if (!input.problem.empty()) {
      return ResponseHelper::returnErrorDoc(input.problem, 400);
    }

    if (auto denied = rdws::utils::checkFarm(req, farmValidator_, farmId, FarmRole::Operator)) {
      return std::move(*denied);
    }

    const FieldCreate data {
      .farmPublicId = farmId,
      .name = name,
      .area = input.area,
      .outline = input.outline,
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
        [&](auto& alloc) {
          return JsonObj(alloc).set("id", result.getData()).take();
        },
        201);
  }

  rapidjson::Document handleUpdate(const rdws::utils::CapabilityContext& ctx,
                                   rdws::field::FieldService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (id.empty()) {
      return ResponseHelper::returnErrorDoc("Missing path parameter: id", 400);
    }
    if (!isUuid(id)) {
      return ResponseHelper::returnErrorDoc("Invalid path parameter: id must be a UUID", 400);
    }

    std::string name = json::getString(req, "name").value_or(std::string{});
    if (name.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: name", 400);
    }

    if (req.HasMember("area")) {
      return ResponseHelper::returnErrorDoc(kOldArea, 400);
    }

    FieldUpdate data{
        .name = name,
        .updatedBy = json::getActorSubjectOrDefault(req)
    };
    auto input = rdws::geo::readUpdate(req);
    if (!input.problem.empty()) {
      return ResponseHelper::returnErrorDoc(input.problem, 400);
    }
    data.outline = std::move(input.outline);
    data.area = std::move(input.area);
    if (auto denied = checkField(req, id, svc, FarmRole::Operator)) {
      return std::move(*denied);
    }
    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.update(id, data);
    return result.isSuccess()
               ? ResponseHelper::returnSuccessDoc()
               : ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
  }

  // Internal: both ids of a field (and of its farm), looked up by the internal "id" or by
  // "public_id". Other services use it to check a field_id they received and to get the ids
  // their rows need. No routing rule exposes it (so HTTP /invoke refuses it), and an HTTP
  // caller's identity is refused here too, so internal ids can't leak to a client.
  static rapidjson::Document handleRef(const rdws::utils::CapabilityContext& ctx,
                                       rdws::field::FieldService& svc) {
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

    const auto field = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return id.empty() ? svc.findByPublicId(publicId) : svc.findById(id);
    }();
    if (!field) {
      return ResponseHelper::returnErrorDoc("Field not found", 404);
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      return JsonObj(alloc)
          .set("id", field->id)
          .set("public_id", field->publicId)
          .set("farm_id", field->farmId)
          .set("farm_public_id", field->farmPublicId)
          .take();
    });
  }

  // Internal: the fields under any of {"farm_ids": [UUID...]}, [{id, public_id, farm_id}] with
  // public ids, so that device_service can filter its list by the farms a user sees
  static rapidjson::Document handleInFarms(const rdws::utils::CapabilityContext& ctx,
                                           rdws::field::FieldService& svc) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireInternal(req)) {
      return std::move(*denied);
    }
    const auto farmIds = rdws::utils::uuidList(req, "farm_ids");
    if (!farmIds) {
      return ResponseHelper::returnErrorDoc("Invalid field: farm_ids must be an array of UUIDs",
                                            400);
    }
    const auto fields = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findInFarms(*farmIds);
    }();
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& f : fields) {
        arr.PushBack(JsonObj(alloc)
                         .set("id", f.id)
                         .set("public_id", f.publicId)
                         .set("farm_id", f.farmPublicId)
                         .take(),
                     alloc);
      }
      return arr;
    });
  }
};

static AppFieldService* gService = nullptr;

void signalHandler(const int sig) {
  if (gService && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(const int argc, char* argv[]) {
  std::string serviceId = "field_001";
  std::string machineName = "localhost";
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  if (argc >= 4) {
    serviceId = argv[1];
    machineName = argv[2];
    gatewayAddress = argv[3];
  } else if (argc >= 2 && std::string(argv[1]) == "--dev") {
    serviceId = "field_dev";
    machineName = "dev-machine";
  }

  logger::init("field_service", "info", serviceId);

  AppFieldService service(serviceId, machineName, gatewayAddress);
  gService = &service;
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service.initialize()) {
    logger::error("Failed to initialize FieldService");
    return 1;
  }
  service.run();
  return 0;
}

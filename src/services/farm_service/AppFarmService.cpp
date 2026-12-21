// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// FarmService — capabilities: farm.list, farm.get, farm.create, farm.update, farm.delete, the
// members of a farm (farm_member.list, .set, .delete), and the internal farm.ref, farm.access and
// farm.memberships. The API addresses a farm by its public id (UUID); the internal id never
// leaves the backend, except to other services through farm.ref.
//
// Who sees a farm (docs/Plano_Acesso_Fazendas.md): admin sees all, anyone else the farms they
// are a member of. Creating and deleting a farm, and changing its members, is for admin;
// updating it needs operator on that farm.
//

#include "../../shared/broker/ServiceClient.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/geo/outline.h"
#include "../../shared/repository/FarmMemberRepository.h"
#include "../../shared/repository/FarmRepository.h"
#include "../../shared/service/FarmMemberService.h"
#include "../../shared/service/FarmService.h"
#include "../../shared/service/client/UserServiceClient.h"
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
#include <thread>
#include <utility>

namespace json = rdws::utils::json;
namespace logger = rdws::utils::logger;
using namespace servicegateway;
using namespace rdws::database;
using namespace rdws::farm;
using rdws::utils::Caller;
using rdws::utils::FarmRole;
using rdws::utils::isNumericId;
using rdws::utils::isUuid;
using rdws::utils::ResponseHelper;
using json::JsonObj;

namespace {

rapidjson::Value farmToJson(const Farm& f, rapidjson::Document::AllocatorType& alloc) {
  JsonObj obj(alloc);
  obj.set("id", f.publicId)
    .set("name", f.name)
    .set("location", f.location)
    .set("timezone", f.timezone)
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
  if (!f.access.empty()) {
    obj.set("access", f.access);
  }
  return obj.take();
}

rapidjson::Value memberToJson(const MemberView& m, rapidjson::Document::AllocatorType& alloc) {
  JsonObj obj(alloc);
  obj.set("username", m.username)
    .set("role", m.role)
    .set("active", m.active)
    .set("updated_at", m.updatedAt);
  if (!m.updatedBy.empty()) {
    obj.set("updated_by", m.updatedBy);
  }
  return obj.take();
}

// The id path parameter: the problem, or "" when it is a UUID
std::string checkFarmId(const std::string& id) {
  if (id.empty()) {
    return "Missing path parameter: id";
  }
  return isUuid(id) ? "" : "Invalid path parameter: id must be a UUID";
}

} // namespace

class AppFarmService {
private:
  ServiceIdentity identity;
  std::unique_ptr<ServiceClient> client;
  std::string gatewayAddress;
  std::atomic<bool> running{false};

  // DB/repo/svc — declared in dependency order
  PostgreSQLDatabase db_;
  // The requests share db_: one at a time (serialized), each request whole
  std::mutex dbMutex_;
  FarmRepository repo_;
  rdws::farm::FarmService svc_;
  FarmMemberRepository memberRepo_;
  rdws::auth::UserServiceClient users_;
  FarmMemberService members_;

public:
  AppFarmService(const std::string& serviceId, const std::string& machineName, std::string broker)
      : gatewayAddress(std::move(broker)), repo_(db_), svc_(repo_), memberRepo_(db_),
        users_(client), members_(repo_, memberRepo_, users_) {
    identity.machineName = machineName;
    identity.serviceName = "farm_service";
    identity.serviceId = serviceId;
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 20;
    identity.capabilities = {"farm.list",        "farm.get",         "farm.create",
                             "farm.update",      "farm.delete",      "farm.ref",
                             "farm.access",      "farm.memberships", "farm_member.list",
                             "farm_member.set",  "farm_member.delete"};
  }

  bool initialize() {
    client = std::make_unique<ServiceClient>(identity, gatewayAddress);
    client->setRequestHandler(serialized(
        dbMutex_, [this](const rapidjson::Document& req) { return processRequest(req); }));
    return true;
  }

  void run() {
    running.store(true);
    logger::info("FarmService starting", identity.serviceId);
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
    logger::info("FarmService stopped", identity.serviceId);
  }

  void shutdown() {
    running.store(false);
    if (client) {
      client->stop();
    }
  }

private:
  [[nodiscard]] rapidjson::Document processRequest(const rapidjson::Document& request) {
    const auto cap = json::getString(request, "capability").value_or(std::string{});
    logger::info("Dispatching capability", cap);

    static const std::unordered_map<std::string,
                                     rdws::utils::CapabilityHandler<rdws::farm::FarmService>>
        handlers = {
            {"farm.list",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService&) {
               return handleList(ctx);
             }},
            {"farm.get",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService& svc) {
               return handleGet(ctx, svc);
             }},
            {"farm.create",
             [](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService& svc) {
               if (auto denied = rdws::utils::requireAdmin(ctx.request)) {
                 return std::move(*denied);
               }
               return handleCreate(ctx, svc);
             }},
            {"farm.update",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService& svc) {
               return handleUpdate(ctx, svc);
             }},
            {"farm.delete",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService& svc) {
               // The preview, for anyone who sees the farm; deleting takes an admin (checked in
               // handleDeleteWithPreview)
               const std::string id =
                   rdws::utils::LambdaParamsHelper::getPathParam(ctx.request, "id");
               if (isUuid(id) && svc.findByPublicId(id)) {
                 const FarmRole role = members_.access(id, rdws::utils::callerOf(ctx.request));
                 if (auto denied = rdws::utils::requireFarmRole(role, FarmRole::Viewer)) {
                   return std::move(*denied);
                 }
               }
               return rdws::utils::handleDeleteWithPreview(ctx, db_, DeletionScope::Farm, "Farm");
             }},
            {"farm.ref",    handleRef},
            {"farm.access",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService& svc) {
               return handleAccess(ctx, svc);
             }},
            {"farm.memberships",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService&) {
               return handleMemberships(ctx);
             }},
            {"farm_member.list",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService&) {
               return handleMemberList(ctx);
             }},
            {"farm_member.set",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService&) {
               return handleMemberSet(ctx);
             }},
            {"farm_member.delete",
             [this](const rdws::utils::CapabilityContext& ctx, rdws::farm::FarmService&) {
               return handleMemberDelete(ctx);
             }},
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

  // The caller's farms only (all of them for admin), each with the caller's role on it
  rapidjson::Document handleList(const rdws::utils::CapabilityContext& ctx) {
    const auto farms = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return members_.visibleFarms(rdws::utils::callerOf(ctx.request));
    }();

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& f : farms) {
        arr.PushBack(farmToJson(f, alloc), alloc);
      }
      return arr;
    });
  }

  // 404 for an unknown farm, then 403 for one the caller isn't a member of
  rapidjson::Document handleGet(const rdws::utils::CapabilityContext& ctx,
                                rdws::farm::FarmService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (const auto problem = checkFarmId(id); !problem.empty()) {
      return ResponseHelper::returnErrorDoc(problem, 400);
    }

    auto farm = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.findByPublicId(id);
    }();
    if (!farm) {
      return ResponseHelper::returnErrorDoc("Farm not found", 404);
    }
    const Caller caller = rdws::utils::callerOf(req);
    const FarmRole role = members_.access(id, caller);
    if (auto denied = rdws::utils::requireFarmRole(role, FarmRole::Viewer)) {
      return std::move(*denied);
    }
    if (caller.http) {
      farm->access = rdws::utils::toString(role);
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) { return farmToJson(farm.value(), alloc); });
  }

  static rapidjson::Document handleCreate(const rdws::utils::CapabilityContext& ctx,
                                          rdws::farm::FarmService& svc) {
    const auto& req = ctx.request;
    const std::string name = json::getString(req, "name").value_or(std::string{});
    if (name.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: name", 400);
    }

    auto input = rdws::geo::readCreate(req);
    if (!input.problem.empty()) {
      return ResponseHelper::returnErrorDoc(input.problem, 400);
    }

    const FarmCreate data{
        .name = name,
        .locationWkt = rdws::geo::pointFromRequest(req),
        .timezone = json::getString(req, "timezone").value_or(std::string{}),
        .area = std::move(input.area),
        .outline = std::move(input.outline),
        .updatedBy = json::getActorSubjectOrDefault(req)
    };

    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return svc.create(data);
    }();
    if (!result.isSuccess()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }

    auto t = ctx.profiler.scoped("json.serialize");
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) {
          return JsonObj(alloc).set("id", result.getData()).take();
        },
        201);
  }

  // operator on that farm, or admin
  rapidjson::Document handleUpdate(const rdws::utils::CapabilityContext& ctx,
                                   rdws::farm::FarmService& svc) {
    const auto& req = ctx.request;
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (const auto problem = checkFarmId(id); !problem.empty()) {
      return ResponseHelper::returnErrorDoc(problem, 400);
    }
    {
      auto t = ctx.profiler.scoped("db.query");
      if (!svc.findByPublicId(id)) {
        return ResponseHelper::returnErrorDoc("Farm not found", 404);
      }
      const FarmRole role = members_.access(id, rdws::utils::callerOf(req));
      if (auto denied = rdws::utils::requireFarmRole(role, FarmRole::Operator)) {
        return std::move(*denied);
      }
    }

    const std::string name = json::getString(req, "name").value_or(std::string{});
    if (name.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: name", 400);
    }

    auto input = rdws::geo::readUpdate(req);
    if (!input.problem.empty()) {
      return ResponseHelper::returnErrorDoc(input.problem, 400);
    }

    const FarmUpdate data{
        .name = name,
        .locationWkt = rdws::geo::pointFromRequest(req),
        .timezone = json::getString(req, "timezone").value_or(std::string{}),
        .updatedBy = json::getActorSubjectOrDefault(req),
        .outline = std::move(input.outline),
        .area = std::move(input.area)
    };

    auto t = ctx.profiler.scoped("db.query");
    const auto result = svc.update(id, data);
    return result.isSuccess()
               ? ResponseHelper::returnSuccessDoc()
               : ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
  }

  // Internal: both ids of a farm, looked up by the internal "id" or by "public_id". Other
  // services use it to check a farm_id they received and to get the id their FK needs. No
  // routing rule exposes it (so HTTP /invoke refuses it), and an HTTP caller's identity is
  // refused here too, so the internal id can't leak to a client.
  static rapidjson::Document handleRef(const rdws::utils::CapabilityContext& ctx,
                                       rdws::farm::FarmService& svc) {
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

    const auto farm = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return id.empty() ? svc.findByPublicId(publicId) : svc.findById(id);
    }();
    if (!farm) {
      return ResponseHelper::returnErrorDoc("Farm not found", 404);
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      return JsonObj(alloc).set("id", farm->id).set("public_id", farm->publicId).take();
    });
  }

  // Internal: the user's role on the farm ("operator", "viewer", or null when they aren't a
  // member), with both ids of the farm. The caller decides about admin from the token, so this
  // only reads farm_members. 404 for an unknown farm.
  rapidjson::Document handleAccess(const rdws::utils::CapabilityContext& ctx,
                                   rdws::farm::FarmService& svc) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireInternal(req)) {
      return std::move(*denied);
    }
    const std::string userId = json::getString(req, "user_id").value_or(std::string{});
    const std::string publicId = json::getString(req, "public_id").value_or(std::string{});
    if (!isNumericId(userId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: user_id must be numeric", 400);
    }
    if (!isUuid(publicId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: public_id must be a UUID", 400);
    }

    auto t = ctx.profiler.scoped("db.query");
    const auto farm = svc.findByPublicId(publicId);
    if (!farm) {
      return ResponseHelper::returnErrorDoc("Farm not found", 404);
    }
    const auto role = memberRepo_.roleOf(publicId, userId);
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      return JsonObj(alloc)
          .set("id", farm->id)
          .set("public_id", farm->publicId)
          .setOrNull("role", role)
          .take();
    });
  }

  // Internal: the farms the user is a member of, [{id, public_id, role}], to filter lists
  rapidjson::Document handleMemberships(const rdws::utils::CapabilityContext& ctx) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireInternal(req)) {
      return std::move(*denied);
    }
    const std::string userId = json::getString(req, "user_id").value_or(std::string{});
    if (!isNumericId(userId)) {
      return ResponseHelper::returnErrorDoc("Invalid field: user_id must be numeric", 400);
    }
    const auto farms = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return memberRepo_.farmsOf(userId);
    }();
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& f : farms) {
        arr.PushBack(JsonObj(alloc)
                         .set("id", f.farmId)
                         .set("public_id", f.farmPublicId)
                         .set("role", f.role)
                         .take(),
                     alloc);
      }
      return arr;
    });
  }

  // The farm id and the username of a member path: the problem, or "" when both are usable
  static std::string checkMemberPath(const std::string& id, const std::string& username) {
    if (auto problem = checkFarmId(id); !problem.empty()) {
      return problem;
    }
    if (username.empty()) {
      return "Missing path parameter: username";
    }
    return username.size() > 255 ? "Invalid path parameter: username is too long" : "";
  }

  rapidjson::Document handleMemberList(const rdws::utils::CapabilityContext& ctx) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireAdmin(req)) {
      return std::move(*denied);
    }
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    if (const auto problem = checkFarmId(id); !problem.empty()) {
      return ResponseHelper::returnErrorDoc(problem, 400);
    }
    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return members_.list(id);
    }();
    if (!result.isSuccess()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      for (const auto& m : result.getData()) {
        arr.PushBack(memberToJson(m, alloc), alloc);
      }
      return arr;
    });
  }

  // Adds the user to the farm or changes their role: {role}
  rapidjson::Document handleMemberSet(const rdws::utils::CapabilityContext& ctx) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireAdmin(req)) {
      return std::move(*denied);
    }
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    const std::string username = rdws::utils::LambdaParamsHelper::getPathParam(req, "username");
    if (const auto problem = checkMemberPath(id, username); !problem.empty()) {
      return ResponseHelper::returnErrorDoc(problem, 400);
    }
    const std::string role = json::getString(req, "role").value_or(std::string{});
    if (role.empty()) {
      return ResponseHelper::returnErrorDoc("Missing field: role", 400);
    }
    const auto result = [&] {
      auto t = ctx.profiler.scoped("db.query");
      return members_.set(id, username, role, json::getActorSubjectOrDefault(req));
    }();
    if (!result.isSuccess()) {
      return ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
    }
    return ResponseHelper::returnDataDoc(
        [&](auto& alloc) { return memberToJson(result.getData(), alloc); });
  }

  rapidjson::Document handleMemberDelete(const rdws::utils::CapabilityContext& ctx) {
    const auto& req = ctx.request;
    if (auto denied = rdws::utils::requireAdmin(req)) {
      return std::move(*denied);
    }
    const std::string id = rdws::utils::LambdaParamsHelper::getPathParam(req, "id");
    const std::string username = rdws::utils::LambdaParamsHelper::getPathParam(req, "username");
    if (const auto problem = checkMemberPath(id, username); !problem.empty()) {
      return ResponseHelper::returnErrorDoc(problem, 400);
    }
    auto t = ctx.profiler.scoped("db.query");
    const auto result = members_.remove(id, username);
    return result.isSuccess()
               ? ResponseHelper::returnSuccessDoc()
               : ResponseHelper::returnErrorDoc(result.getErrorMessage(), result.getStatusCode());
  }
};

static AppFarmService* gService = nullptr;

void signalHandler(int sig) {
  if (gService && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(int argc, char* argv[]) {
  std::string serviceId = "farm_001";
  std::string machineName = "localhost";
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  if (argc >= 4) {
    serviceId = argv[1];
    machineName = argv[2];
    gatewayAddress = argv[3];
  } else if (argc >= 2 && std::string(argv[1]) == "--dev") {
    serviceId = "farm_dev";
    machineName = "dev-machine";
  }

  logger::init("farm_service", "info", serviceId);

  AppFarmService service(serviceId, machineName, gatewayAddress);
  gService = &service;
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service.initialize()) {
    logger::error("Failed to initialize FarmService");
    return 1;
  }
  service.run();
  return 0;
}

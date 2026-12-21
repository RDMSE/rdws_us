// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// AuthService — capabilities: auth.login, user.list, and the internal user.ref.
// auth.login validates credentials against the users table and returns a JWT HS256 token.
// user.list (admin) gives the names to pick farm members from, without email or ids. user.ref
// lets other services resolve users without reading the users table.
//

#include "../../service_broker/Auth/AuthMiddleware.h"
#include "../../shared/broker/ServiceClient.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/utils/authorization.h"
#include "../../shared/utils/json_helper.h"
#include "../../shared/utils/logger.h"
#include "../../shared/utils/profiler.h"
#include "../../shared/utils/response_helper.h"
#include "../../shared/utils/validation.h"
#include "LoginThrottle.h"
#include "rdws_version.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <fmt/core.h>
#include <memory>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <string>
#include <utility>

namespace json = rdws::utils::json;
using namespace servicegateway;
using namespace rdws::database;
using rdws::utils::ResponseHelper;
using json::JsonObj;
namespace logger = rdws::utils::logger;

namespace {

std::string buildJwt(const std::string& userId, const std::string& username,
                     const std::string& role, const std::string& secret) {
  using namespace std::chrono;
  const int64_t now = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
  const int64_t exp = now + 86400; // 24h

  const std::string headerJson = R"({"alg":"HS256","typ":"JWT"})";

  rapidjson::Document payload;
  payload.SetObject();
  auto& alloc = payload.GetAllocator();
  rapidjson::Value payloadValue = JsonObj(alloc)
                                       .set("sub", userId)
                                       .set("username", username)
                                       .set("role", role)
                                       .set("iss", "rdws")
                                       .set("iat", now)
                                       .set("exp", exp)
                                       .take();
  payloadValue.Swap(payload);

  rapidjson::StringBuffer buf;
  rapidjson::Writer writer(buf);
  payload.Accept(writer);
  const std::string payloadJson = buf.GetString();

  const std::string hB64 = AuthMiddleware::base64urlEncode(
      reinterpret_cast<const unsigned char*>(headerJson.c_str()), headerJson.size());
  const std::string pB64 = AuthMiddleware::base64urlEncode(
      reinterpret_cast<const unsigned char*>(payloadJson.c_str()), payloadJson.size());

  const std::string signingInput = hB64 + "." + pB64;
  const std::string sig = AuthMiddleware::hmacSha256Base64url(secret, signingInput);
  return signingInput + "." + sig;
}

} // namespace

class AppAuthService {
private:
  ServiceIdentity identity;
  std::unique_ptr<ServiceClient> client;
  std::string gatewayAddress;
  std::atomic<bool> running{false};
  rdws::auth::LoginThrottle throttle_;

public:
  AppAuthService(const std::string& serviceId, const std::string& machineName, std::string broker)
      : gatewayAddress(std::move(broker)) {
    identity.machineName = machineName;
    identity.serviceName = "auth_service";
    identity.serviceId = serviceId;
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 20;
    identity.capabilities = {"auth.login", "user.list", "user.ref"};
  }

  bool initialize() {
    client = std::make_unique<ServiceClient>(identity, gatewayAddress);
    client->setRequestHandler([this](const rapidjson::Document& req) -> rapidjson::Document {
      return processRequest(req);
    });
    return true;
  }

  void run() {
    running.store(true);
    logger::info("AuthService starting", identity.serviceId + " on " + gatewayAddress);
    while (running.load()) {
      client->run();
      if (!running.load()) {
        break;
      }
      logger::warn("Reconnecting in 3s", identity.serviceId);
      std::this_thread::sleep_for(std::chrono::seconds(3));
      client = std::make_unique<servicegateway::ServiceClient>(identity, gatewayAddress);
      client->setRequestHandler(
          [this](const rapidjson::Document& req) { return processRequest(req); });
    }
    logger::info("AuthService stopped", identity.serviceId);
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

    if (cap == "auth.login") {
      rdws::utils::Profiler profiler(identity.serviceId);
      auto t = profiler.scoped(cap);
      return handleLogin(request);
    }
    if (cap == "user.list" || cap == "user.ref") {
      rdws::utils::Profiler profiler(identity.serviceId);
      auto t = profiler.scoped(cap);
      try {
        return cap == "user.list" ? handleUserList(request) : handleUserRef(request);
      } catch (const std::exception& e) {
        logger::error("DB error", identity.serviceId + " " + e.what());
        return ResponseHelper::returnErrorDoc("Internal server error", 500);
      }
    }

    return ResponseHelper::returnErrorDoc("Unknown capability: " + cap, 404);
  }

  // [{username, role, active}] by username
  [[nodiscard]] static rapidjson::Document handleUserList(const rapidjson::Document& request) {
    if (auto denied = rdws::utils::requireAdmin(request)) {
      return std::move(*denied);
    }
    PostgreSQLDatabase db;
    auto rs = db.execQuery("SELECT username, role, active FROM users ORDER BY username", {});
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      while (rs->next()) {
        arr.PushBack(JsonObj(alloc)
                         .set("username", rs->getString("username"))
                         .set("role", rs->getString("role"))
                         .set("active", rs->getBool("active"))
                         .take(),
                     alloc);
      }
      return arr;
    });
  }

  // Internal: [{id, username, role, active}] for a "username" or a list of internal "ids". A
  // name or id nobody has is left out (an empty list, not a 404).
  [[nodiscard]] static rapidjson::Document handleUserRef(const rapidjson::Document& request) {
    if (auto denied = rdws::utils::requireInternal(request)) {
      return std::move(*denied);
    }
    const auto username = json::getString(request, "username");
    const bool hasIds = request.HasMember("ids");
    if (username.has_value() == hasIds) {
      return ResponseHelper::returnErrorDoc("Give exactly one of: username, ids", 400);
    }

    std::string sql = "SELECT id, username, role, active FROM users WHERE ";
    std::string param;
    if (username) {
      sql += "username = $1";
      param = *username;
    } else {
      const auto& ids = request["ids"];
      if (!ids.IsArray()) {
        return ResponseHelper::returnErrorDoc("Invalid field: ids must be an array", 400);
      }
      // One array parameter: '{1,2,3}'
      param = "{";
      for (const auto& id : ids.GetArray()) {
        if (!id.IsString() || !rdws::utils::isNumericId(id.GetString())) {
          return ResponseHelper::returnErrorDoc("Invalid field: ids must be numeric strings", 400);
        }
        param += (param.size() > 1 ? "," : "") + std::string(id.GetString());
      }
      param += "}";
      sql += "id = ANY ($1::bigint[])";
    }
    sql += " ORDER BY id";

    PostgreSQLDatabase db;
    auto rs = db.execQuery(sql, {param});
    return ResponseHelper::returnDataDoc([&](auto& alloc) {
      rapidjson::Value arr(rapidjson::kArrayType);
      while (rs->next()) {
        arr.PushBack(JsonObj(alloc)
                         .set("id", rs->getString("id"))
                         .set("username", rs->getString("username"))
                         .set("role", rs->getString("role"))
                         .set("active", rs->getBool("active"))
                         .take(),
                     alloc);
      }
      return arr;
    });
  }

  [[nodiscard]] rapidjson::Document handleLogin(const rapidjson::Document& request) {
    logger::info("auth.login request received");
    // Extract credentials from top-level body fields (spread by HttpGateway)
    std::string username = json::getString(request, "username").value_or("");
    std::string password = json::getString(request, "password").value_or("");

    if (username.empty() || password.empty()) {
      return ResponseHelper::returnErrorDoc("username and password are required", 400);
    }

    // Before the password check, and the same for a username that doesn't exist
    if (const auto wait = throttle_.begin(username)) {
      return ResponseHelper::returnErrorDoc(
          fmt::format("Too many failed login attempts, try again in {} s", wait->count()), 429);
    }

    bool counted = false; // each attempt ends in the throttle exactly once
    try {
      PostgreSQLDatabase db;

      // pgcrypto: crypt($2, password_hash) = password_hash
      auto rs = db.execQuery(
          "SELECT id, username, role FROM users "
          "WHERE username = $1 AND crypt($2, password_hash) = password_hash AND active = true",
          {username, password});

      if (!rs->next()) {
        counted = true;
        if (throttle_.onFailure(username)) {
          logger::warn("auth.login blocked after repeated failures", "username=" + username);
        }
        return ResponseHelper::returnErrorDoc("Invalid credentials", 401);
      }

      counted = true;
      throttle_.onSuccess(username);

      const std::string userId = rs->getString("id");
      const std::string uname = rs->getString("username");
      const std::string role = rs->getString("role");

      const char* secretEnv = std::getenv("JWT_SECRET");
      const std::string secret =
          (secretEnv != nullptr) ? secretEnv : "rdws-default-secret-change-me";
      const std::string token = buildJwt(userId, uname, role, secret);

      return ResponseHelper::returnDataDoc([&](auto& alloc) {
        return JsonObj(alloc)
          .set("token", token)
          .set("tokenType", "Bearer")
          .set("expiresIn", 86400)
          .set("user", JsonObj(alloc)
            .set("id", userId)
            .set("username", uname)
            .set("role", role))
          .take();
      });
    } catch (const std::exception& e) {
      if (!counted) {
        throttle_.onError(username);
      }
      logger::error("DB error", identity.serviceId + " " + e.what());
      return ResponseHelper::returnErrorDoc("Internal server error", 500);
    }
  }
};

static AppAuthService* gService = nullptr;

void signalHandler(int sig) {
  if ((gService != nullptr) && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(const int argc, char* argv[]) {
  std::string serviceId = "auth_001";
  std::string machineName = "localhost";
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  if (argc >= 4) {
    serviceId = argv[1];
    machineName = argv[2];
    gatewayAddress = argv[3];
  } else if (argc >= 2 && std::string(argv[1]) == "--dev") {
    serviceId = "auth_dev";
    machineName = "dev-machine";
  }

  logger::init("auth_service", "info", serviceId);

  AppAuthService service(serviceId, machineName, gatewayAddress);
  gService = &service;
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service.initialize()) {
    logger::error("Failed to initialize AuthService");
    return 1;
  }
  service.run();
  return 0;
}

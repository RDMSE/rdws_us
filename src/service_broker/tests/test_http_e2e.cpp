// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "Auth/AuthMiddleware.h"
#include "Config/GatewayConfig.h"
#include "HttpGateway.h"
#include "../../shared/broker/ServiceClient.h"
#include "Services/ServiceGateway.h"
#include "../../shared/utils/json_helper.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <httplib.h>
#include <memory>
#include <netinet/in.h>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

using namespace servicegateway;
namespace json = rdws::utils::json;

// ── Helpers ───────────────────────────────────────────────────────────────────

static bool waitForSocket(const std::string& sockPath,
                          std::chrono::milliseconds maxWait = std::chrono::milliseconds(3000)) {
  const auto deadline = std::chrono::steady_clock::now() + maxWait;
  while (std::chrono::steady_clock::now() < deadline) {
    if (std::filesystem::exists(sockPath)) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

static bool waitForHttp(int port,
                        std::chrono::milliseconds maxWait = std::chrono::milliseconds(3000)) {
  const auto deadline = std::chrono::steady_clock::now() + maxWait;
  while (std::chrono::steady_clock::now() < deadline) {
    httplib::Client cli("127.0.0.1", port);
    cli.set_connection_timeout(0, 100'000);
    if (auto res = cli.Get("/health"); res) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

static bool
waitForRegistration(ServiceGateway& gw,
                    std::chrono::milliseconds maxWait = std::chrono::milliseconds(3000)) {
  const auto deadline = std::chrono::steady_clock::now() + maxWait;
  while (std::chrono::steady_clock::now() < deadline) {
    const auto health = gw.getHealth();
    if (health.HasMember("services") && health["services"].IsArray() &&
        !health["services"].GetArray().Empty()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

static ServiceIdentity makeIdentity(const std::string& serviceId,
                                    const std::vector<std::string>& caps) {
  ServiceIdentity id;
  id.serviceId = serviceId;
  id.serviceName = "e2e_test_service";
  id.machineName = "localhost";
  id.version = "v1.0.0";
  id.capabilities = caps;
  id.maxConcurrent = 10;
  return id;
}

static rapidjson::Document parseBody(const std::string& body) {
  rapidjson::Document doc;
  doc.Parse(body.c_str());
  return doc;
}

// ── Fixture ───────────────────────────────────────────────────────────────────

// TCP broker ports: 18300–18309
// HTTP gateway ports: 19300–19311
// Socket paths:      /tmp/rdws_e2e_N.sock

class HttpE2ETest : public ::testing::Test {
protected:
  std::unique_ptr<ServiceGateway> gw;
  std::unique_ptr<HttpGateway> http;
  std::unique_ptr<ServiceClient> svc;
  std::thread svcThread;
  int httpPort = 0;

  void TearDown() override {
    if (svc) {
      svc->stop();
    }
    if (svcThread.joinable()) {
      svcThread.join();
    }
    if (http) {
      http->stop();
    }
    if (gw) {
      gw->stop();
    }
  }

  bool startStack(int port, const std::string& sock, AuthConfig authCfg = {},
                  const std::string& configFile = "") {
    httpPort = port;
    gw = std::make_unique<ServiceGateway>(port + 1000, sock, "", configFile);
    if (!gw->start()) {
      return false;
    }
    if (!waitForSocket(sock)) {
      return false;
    }
    http = std::make_unique<HttpGateway>(*gw, port, "127.0.0.1", std::move(authCfg));
    if (!http->start()) {
      return false;
    }
    return waitForHttp(port);
  }

  void startMockService(const ServiceIdentity& id, const std::string& addr,
                        RequestHandler handler) {
    svc = std::make_unique<ServiceClient>(id, addr);
    svc->setRequestHandler(std::move(handler));
    svcThread = std::thread([this]() { svc->run(); });
  }

  // HTTP /invoke only forwards capabilities some routing rule exposes (default-deny)
  void expose(const std::string& capability) {
    RoutingRule rule;
    rule.inputCapability = capability;
    rule.outputCapability = capability;
    rule.name = "e2e-expose-" + capability;
    gw->getEventRouter().addRule(std::move(rule));
  }

  httplib::Result httpGet(const std::string& path) {
    httplib::Client cli("127.0.0.1", httpPort);
    return cli.Get(path.c_str());
  }

  httplib::Result httpPost(const std::string& path, const std::string& body) {
    httplib::Client cli("127.0.0.1", httpPort);
    return cli.Post(path.c_str(), body, "application/json");
  }

  httplib::Result httpPostWithHeader(const std::string& path, const std::string& body,
                                     const httplib::Headers& headers) {
    httplib::Client cli("127.0.0.1", httpPort);
    return cli.Post(path.c_str(), headers, body, "application/json");
  }
};

// ── Scenario 1: Observability endpoints return 200 ────────────────────────────

TEST_F(HttpE2ETest, ObservabilityEndpoints_ReturnOk) {
  ASSERT_TRUE(startStack(19300, "/tmp/rdws_e2e_1.sock"));

  for (const auto& path : {"/status", "/health", "/metrics", "/connections"}) {
    auto res = httpGet(path);
    ASSERT_TRUE(res) << "No response from " << path;
    EXPECT_EQ(res->status, 200) << path << " returned " << res->status;

    rapidjson::Document doc = parseBody(res->body);
    EXPECT_FALSE(doc.HasParseError()) << path << " body is not valid JSON";
  }

  // Version of the solution and of the API contract (README, "Versões")
  auto res = httpGet("/status");
  ASSERT_TRUE(res);
  rapidjson::Document status = parseBody(res->body);
  const auto version = json::getString(status, "version");
  ASSERT_TRUE(version.has_value());
  EXPECT_EQ(version->rfind('v', 0), 0u) << *version;
  EXPECT_EQ(json::getInt(status, "apiVersion"), 4); // the config names sensors by UUID
}

// ── Scenario 2: Invoke with no backend service → 503 ─────────────────────────

TEST_F(HttpE2ETest, InvokeNoService_Returns503) {
  ASSERT_TRUE(startStack(19301, "/tmp/rdws_e2e_2.sock"));

  expose("unknown-cap");

  auto res = httpPost("/invoke/unknown-cap", R"({"message":"hello"})");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 503);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto errorValue = json::getString(doc, "error");
  ASSERT_TRUE(errorValue.has_value());
  EXPECT_NE(errorValue.value().find("unknown-cap"), std::string::npos);
}

// ── Scenario 3: Echo service responds → 200 with payload ──────────────────────

TEST_F(HttpE2ETest, EchoService_Returns200WithPayload) {
  ASSERT_TRUE(startStack(19302, "/tmp/rdws_e2e_3.sock"));

  startMockService(makeIdentity("e2e_echo", {"echo-e2e"}), "unix:///tmp/rdws_e2e_3.sock",
                   [](const rapidjson::Document& req) -> rapidjson::Document {
                     rapidjson::Document resp;
                     resp.SetObject();
                     auto& alloc = resp.GetAllocator();
                     const auto msg = json::getString(req, "message").value_or("");
                     resp.AddMember("result", rapidjson::Value(("echo: " + msg).c_str(), alloc),
                                    alloc);
                     resp.AddMember("status", "success", alloc);
                     return resp;
                   });

  ASSERT_TRUE(waitForRegistration(*gw));

  expose("echo-e2e");

  auto res = httpPost("/invoke/echo-e2e", R"({"message":"world"})");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 200);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto resultValue = json::getString(doc, "result");
  ASSERT_TRUE(resultValue.has_value());
  EXPECT_STREQ(resultValue.value().c_str(), "echo: world");
}

// ── Scenario 4: Slow service exceeds capability timeout → 504 ─────────────────

TEST_F(HttpE2ETest, SlowService_Timeout_Returns504) {
  ASSERT_TRUE(startStack(19303, "/tmp/rdws_e2e_4.sock"));

  // Set a short timeout for this capability so the test finishes quickly.
  CapabilityConfig cfg;
  cfg.timeoutMs = std::chrono::milliseconds(400);
  ASSERT_TRUE(gw->getConfig().setCapabilityConfig("slow-e2e", cfg));

  auto stopFlag = std::make_shared<std::atomic<bool>>(false);
  startMockService(makeIdentity("e2e_slow", {"slow-e2e"}), "unix:///tmp/rdws_e2e_4.sock",
                   [stopFlag](const rapidjson::Document&) -> rapidjson::Document {
                     for (int i = 0; i < 200 && !stopFlag->load(); ++i) {
                       std::this_thread::sleep_for(std::chrono::milliseconds(50));
                     }
                     rapidjson::Document resp;
                     resp.SetObject();
                     return resp;
                   });

  ASSERT_TRUE(waitForRegistration(*gw));

  expose("slow-e2e");

  auto res = httpPost("/invoke/slow-e2e", "{}");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 504);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto errorValue = json::getString(doc, "error");
  ASSERT_TRUE(errorValue.has_value());
  EXPECT_NE(errorValue.value().find("timed out"), std::string::npos);

  *stopFlag = true;
}

// ── Scenario 5: Auth required, missing key → 401 ──────────────────────────────

TEST_F(HttpE2ETest, Auth_MissingApiKey_Returns401) {
  AuthConfig authCfg;
  authCfg.mode = AuthMode::API_KEY;
  authCfg.apiKeys = {{"secret-key-123", "test-service"}};

  ASSERT_TRUE(startStack(19304, "/tmp/rdws_e2e_5.sock", std::move(authCfg)));

  // No auth header — expect 401.
  auto res = httpPost("/invoke/any-cap", "{}");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 401);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  EXPECT_TRUE(doc.HasMember("error"));
}

// ── Scenario 6: Auth required, valid API key → request reaches service ─────────

TEST_F(HttpE2ETest, Auth_ValidApiKey_RequestProceeds) {
  AuthConfig authCfg;
  authCfg.mode = AuthMode::API_KEY;
  authCfg.apiKeys = {{"secret-key-abc", "trusted-client"}};

  ASSERT_TRUE(startStack(19305, "/tmp/rdws_e2e_6.sock", std::move(authCfg)));

  startMockService(makeIdentity("e2e_auth_echo", {"auth-echo"}), "unix:///tmp/rdws_e2e_6.sock",
                   [](const rapidjson::Document&) -> rapidjson::Document {
                     rapidjson::Document resp;
                     resp.SetObject();
                     resp.AddMember("ok", true, resp.GetAllocator());
                     return resp;
                   });

  ASSERT_TRUE(waitForRegistration(*gw));

  httplib::Headers headers = {{"X-API-Key", "secret-key-abc"}};
  expose("auth-echo");
  auto res = httpPostWithHeader("/invoke/auth-echo", "{}", headers);
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 200);
  const auto lowerCase =
      httpPostWithHeader("/invoke/auth-echo", "{}", {{"authorization", "Bearer secret-key-abc"}});
  ASSERT_TRUE(lowerCase);
  EXPECT_EQ(lowerCase->status, 200);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto okValue = json::getBool(doc, "ok");
  ASSERT_TRUE(okValue.has_value());
  EXPECT_TRUE(okValue.value());
}

// ── Scenario 7: Schema validation rejects invalid payload before backend ──────
// (Fase 13b) A write capability with a registered schema (farm.create) must be
// rejected with 400 when a required field is missing — the request should
// never even reach the backend service.

TEST_F(HttpE2ETest, SchemaValidation_MissingRequiredField_Returns400) {
  ASSERT_TRUE(startStack(19306, "/tmp/rdws_e2e_7.sock"));

  bool backendCalled = false;
  startMockService(makeIdentity("e2e_farm", {"farm.create"}), "unix:///tmp/rdws_e2e_7.sock",
                   [&backendCalled](const rapidjson::Document&) -> rapidjson::Document {
                     backendCalled = true;
                     rapidjson::Document resp;
                     resp.SetObject();
                     return resp;
                   });

  ASSERT_TRUE(waitForRegistration(*gw));

  // Missing required "name".
  expose("farm.create");
  auto res = httpPost("/invoke/farm.create", R"({"location":{"lat":1.0,"lng":2.0}})");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 400);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto errorValue = json::getString(doc, "error");
  ASSERT_TRUE(errorValue.has_value());
  EXPECT_EQ(errorValue.value(), "Validation failed");

  ASSERT_TRUE(doc.HasMember("details"));
  ASSERT_TRUE(doc["details"].IsArray());
  ASSERT_GT(doc["details"].Size(), 0u);
  bool mentionsName = false;
  for (const auto& detail : doc["details"].GetArray()) {
    ASSERT_TRUE(detail.HasMember("field"));
    ASSERT_TRUE(detail.HasMember("message"));
    const std::string message = detail["message"].GetString();
    if (message.find("name") != std::string::npos) {
      mentionsName = true;
    }
  }
  EXPECT_TRUE(mentionsName);

  EXPECT_FALSE(backendCalled);
}

// ── Scenario 8: device_config.update requires `config` to be present ─────────

TEST_F(HttpE2ETest, SchemaValidation_DeviceConfigMissingConfig_Returns400) {
  ASSERT_TRUE(startStack(19307, "/tmp/rdws_e2e_8.sock"));

  ASSERT_TRUE(waitForHttp(19307));

  expose("device_config.update");

  auto res = httpPost("/invoke/device_config.update", "{}");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 400);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto errorValue = json::getString(doc, "error");
  ASSERT_TRUE(errorValue.has_value());
  EXPECT_EQ(errorValue.value(), "Validation failed");
}

// ── A service's error reaches the client with its `details`, and nothing else ─

TEST_F(HttpE2ETest, ServiceError_KeepsTheDetails) {
  ASSERT_TRUE(startStack(19347, "/tmp/rdws_e2e_details.sock"));

  startMockService(makeIdentity("e2e_conflict", {"thing.update"}),
                   "unix:///tmp/rdws_e2e_details.sock",
                   [](const rapidjson::Document&) -> rapidjson::Document {
                     rapidjson::Document resp;
                     resp.Parse(R"({"success":false,"statusCode":409,"error":"changed",)"
                                R"("details":{"version":8},"internal":"not for clients"})");
                     return resp;
                   });
  ASSERT_TRUE(waitForRegistration(*gw));
  ASSERT_TRUE(waitForHttp(19347));
  expose("thing.update");

  const auto res = httpPost("/invoke/thing.update", "{}");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 409);
  const rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  EXPECT_EQ(json::getString(doc, "error"), "changed");
  const auto* details = json::getObject(doc, "details");
  ASSERT_NE(details, nullptr);
  EXPECT_EQ(json::getInt(*details, "version"), 8);
  EXPECT_FALSE(doc.HasMember("internal"));
}

// ── Scenario 9: Valid payload for a schema-validated capability still reaches
//    the backend service (regression — validation isn't over-strict) ──────────

TEST_F(HttpE2ETest, SchemaValidation_ValidPayload_ReachesBackend) {
  ASSERT_TRUE(startStack(19308, "/tmp/rdws_e2e_9.sock"));

  startMockService(makeIdentity("e2e_farm_ok", {"farm.create"}), "unix:///tmp/rdws_e2e_9.sock",
                   [](const rapidjson::Document&) -> rapidjson::Document {
                     rapidjson::Document resp;
                     resp.SetObject();
                     resp.AddMember("ok", true, resp.GetAllocator());
                     return resp;
                   });

  ASSERT_TRUE(waitForRegistration(*gw));

  expose("farm.create");

  auto res = httpPost("/invoke/farm.create", R"({"name":"Fazenda X"})");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 200);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto okValue = json::getBool(doc, "ok");
  ASSERT_TRUE(okValue.has_value());
  EXPECT_TRUE(okValue.value());
}

// ── Scenario 7: GET /requests/{id} for unknown id → 404 ───────────────────────

TEST_F(HttpE2ETest, RequestsEndpoint_UnknownId_Returns404) {
  ASSERT_TRUE(startStack(19306, "/tmp/rdws_e2e_7.sock"));

  auto res = httpGet("/requests/nonexistent-request-id-xyz");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 404);
}

// ── Scenario 8: EventRouter redirects capability to registered service ─────────

TEST_F(HttpE2ETest, EventRouter_RedirectsCapability_ServiceResponds) {
  ASSERT_TRUE(startStack(19307, "/tmp/rdws_e2e_8.sock"));

  // Service handles "target-cap", not "source-cap".
  startMockService(makeIdentity("e2e_router_svc", {"target-cap"}), "unix:///tmp/rdws_e2e_8.sock",
                   [](const rapidjson::Document&) -> rapidjson::Document {
                     rapidjson::Document resp;
                     resp.SetObject();
                     resp.AddMember("routed", true, resp.GetAllocator());
                     return resp;
                   });

  ASSERT_TRUE(waitForRegistration(*gw));

  // Add a routing rule: source-cap → target-cap.
  RoutingRule rule;
  rule.inputCapability = "source-cap";
  rule.outputCapability = "target-cap";
  rule.name = "e2e-redirect";
  gw->getEventRouter().addRule(std::move(rule));

  // POST to the source capability — should be transparently routed.
  auto res = httpPost("/invoke/source-cap", "{}");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 200);

  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  const auto routedValue = json::getBool(doc, "routed");
  ASSERT_TRUE(routedValue.has_value());
  EXPECT_TRUE(routedValue.value());
}

// ── /invoke is default-deny: a registered capability no rule exposes → 404 ─────
// A service-only capability (like the credential lookups, which return PSK keys) must not be
// reachable over HTTP just because a service registered it.

TEST_F(HttpE2ETest, Invoke_UnexposedCapability_Returns404) {
  ASSERT_TRUE(startStack(19311, "/tmp/rdws_e2e_12.sock"));

  bool backendCalled = false;
  startMockService(makeIdentity("e2e_internal", {"internal-cap"}), "unix:///tmp/rdws_e2e_12.sock",
                   [&backendCalled](const rapidjson::Document&) -> rapidjson::Document {
                     backendCalled = true;
                     rapidjson::Document resp;
                     resp.SetObject();
                     return resp;
                   });
  ASSERT_TRUE(waitForRegistration(*gw));

  auto res = httpPost("/invoke/internal-cap", "{}");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 404);
  EXPECT_FALSE(backendCalled);

  // A disabled rule doesn't expose it either
  RoutingRule rule;
  rule.inputCapability = "internal-cap";
  rule.outputCapability = "internal-cap";
  rule.enabled = false;
  gw->getEventRouter().addRule(std::move(rule));
  res = httpPost("/invoke/internal-cap", "{}");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 404);
  EXPECT_FALSE(backendCalled);
}

// ── Scenario 9: Admin endpoints require an admin identity ──────────────────────

TEST_F(HttpE2ETest, AdminEndpoints_RequireAdminKey) {
  AuthConfig authCfg;
  authCfg.mode = AuthMode::API_KEY;
  authCfg.apiKeys = {{"sk-admin", "admin"}, {"sk-service", "some-service"}};

  ASSERT_TRUE(startStack(19309, "/tmp/rdws_e2e_10.sock", std::move(authCfg)));

  httplib::Client cli("127.0.0.1", httpPort);
  const httplib::Headers admin = {{"X-API-Key", "sk-admin"}};
  const httplib::Headers service = {{"X-API-Key", "sk-service"}};
  const std::string rule = R"({"inputCapability":"a","outputCapability":"b"})";

  // No credentials → 401 on every administrative endpoint.
  EXPECT_EQ(cli.Get("/routes")->status, 401);
  EXPECT_EQ(cli.Post("/routes", rule, "application/json")->status, 401);
  EXPECT_EQ(cli.Get("/routes/any")->status, 401);
  EXPECT_EQ(cli.Put("/routes/any", rule, "application/json")->status, 401);
  EXPECT_EQ(cli.Delete("/routes/any")->status, 401);
  EXPECT_EQ(cli.Get("/config")->status, 401);
  EXPECT_EQ(cli.Patch("/config/capabilities/a", R"({"timeoutMs":10})", "application/json")->status,
            401);
  EXPECT_EQ(cli.Delete("/config/capabilities/a")->status, 401);
  EXPECT_EQ(cli.Get("/config/features")->status, 401);
  EXPECT_EQ(cli.Put("/config/features/x", R"({"enabled":true})", "application/json")->status,
            401);
  EXPECT_EQ(cli.Post("/events/topic", "{}", "application/json")->status, 401);

  // Valid but non-admin key → 403.
  EXPECT_EQ(cli.Get("/routes", service)->status, 403);
  EXPECT_EQ(cli.Post("/routes", service, rule, "application/json")->status, 403);

  // Admin key → handlers run normally.
  auto created = cli.Post("/routes", admin, rule, "application/json");
  ASSERT_TRUE(created);
  EXPECT_EQ(created->status, 201);
  const auto id = json::getString(parseBody(created->body), "id");
  ASSERT_TRUE(id.has_value());
  EXPECT_EQ(cli.Get("/routes", admin)->status, 200);
  EXPECT_EQ(cli.Delete(("/routes/" + *id).c_str(), admin)->status, 204);
  EXPECT_EQ(cli.Get("/config", admin)->status, 200);

  // Observability stays public.
  EXPECT_EQ(cli.Get("/health")->status, 200);
}

// ── Scenario 10: Without auth configured, admin endpoints stay open ────────────

TEST_F(HttpE2ETest, AdminEndpoints_AuthModeNone_Open) {
  ASSERT_TRUE(startStack(19310, "/tmp/rdws_e2e_11.sock"));

  EXPECT_EQ(httpGet("/routes")->status, 200);
  EXPECT_EQ(httpGet("/config")->status, 200);
}

// ── Reserved fields: a body can't override what the gateway injects ───────────

namespace {

// Responds ok and counts the requests that reach it
RequestHandler countingHandler(std::atomic<int>& reached) {
  return [&reached](const rapidjson::Document&) -> rapidjson::Document {
    ++reached;
    rapidjson::Document resp;
    resp.SetObject();
    resp.AddMember("ok", true, resp.GetAllocator());
    return resp;
  };
}

void expectReserved(const httplib::Result& res, const std::string& field) {
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 400) << field;
  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  EXPECT_NE(res->body.find("Reserved field in body: " + field), std::string::npos) << res->body;
}

} // namespace

TEST_F(HttpE2ETest, Invoke_ReservedBodyFields_Return400AndNeverReachTheService) {
  ASSERT_TRUE(startStack(19320, "/tmp/rdws_e2e_20.sock"));
  std::atomic<int> reached{0};
  startMockService(makeIdentity("e2e_reserved", {"reserved-e2e"}), "unix:///tmp/rdws_e2e_20.sock",
                   countingHandler(reached));
  ASSERT_TRUE(waitForRegistration(*gw));
  expose("reserved-e2e");

  // The vectors: pick another capability of the routed service; hide the identity with a
  // lambdaContext that isn't an object, or replace it with one; replace the URL's path
  // parameters; put an identity at the root
  const std::vector<std::pair<std::string, std::string>> vectors = {
      {"capability", R"({"capability":"device_credential.list_active"})"},
      {"lambdaContext", R"({"lambdaContext":"x"})"},
      {"lambdaContext", R"({"lambdaContext":{"identity":{"role":"admin"}}})"},
      {"pathParameters", R"({"pathParameters":{"id":"another"}})"},
      {"identity", R"({"identity":{"role":"admin","sub":"service:x"}})"},
      {"headers", R"({"name":"ok","headers":{}})"},
  };
  for (const auto& [field, body] : vectors) {
    expectReserved(httpPost("/invoke/reserved-e2e", body), field);
  }
  EXPECT_EQ(reached.load(), 0);

  // An ordinary body still goes through
  auto res = httpPost("/invoke/reserved-e2e", R"({"name":"ok"})");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 200);
  EXPECT_EQ(reached.load(), 1);
}

TEST_F(HttpE2ETest, RestRoute_ReservedBodyField_Returns400AndNeverReachesTheService) {
  ASSERT_TRUE(startStack(19321, "/tmp/rdws_e2e_21.sock"));
  std::atomic<int> reached{0};
  startMockService(makeIdentity("e2e_reserved_rest", {"thing.update"}),
                   "unix:///tmp/rdws_e2e_21.sock", countingHandler(reached));
  ASSERT_TRUE(waitForRegistration(*gw));

  RoutingRule rule;
  rule.name = "e2e-rest-thing";
  rule.inputCapability = "thing.update";
  rule.outputCapability = "thing.update";
  rule.httpMethod = "PUT";
  rule.httpPath = "/things/{id}";
  gw->getEventRouter().addRule(std::move(rule));

  httplib::Client cli("127.0.0.1", httpPort);
  // The body's pathParameters came before the URL's: another thing's id (the Fase 13 IDOR)
  expectReserved(cli.Put("/things/mine", R"({"pathParameters":{"id":"theirs"}})", "application/json"),
                 "pathParameters");
  expectReserved(cli.Put("/things/mine", R"({"capability":"other.cap"})", "application/json"),
                 "capability");
  EXPECT_EQ(reached.load(), 0);

  auto res = cli.Put("/things/mine", R"({"name":"ok"})", "application/json");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 200);
  EXPECT_EQ(reached.load(), 1);
}

// A capability's maxConcurrentRequests over HTTP: the request over it gets 503 at once, with the
// reason, and never reaches the service
TEST_F(HttpE2ETest, Invoke_OverTheCapabilityLimit_Returns503) {
  ASSERT_TRUE(startStack(19322, "/tmp/rdws_e2e_274.sock"));
  CapabilityConfig cfg;
  cfg.maxConcurrentRequests = 1;
  ASSERT_TRUE(gw->getConfig().setCapabilityConfig("limited-e2e", cfg));

  auto release = std::make_shared<std::atomic<bool>>(false);
  startMockService(makeIdentity("e2e_limited", {"limited-e2e"}), "unix:///tmp/rdws_e2e_274.sock",
                   [release](const rapidjson::Document&) -> rapidjson::Document {
                     for (int i = 0; i < 200 && !release->load(); ++i) {
                       std::this_thread::sleep_for(std::chrono::milliseconds(25));
                     }
                     rapidjson::Document resp;
                     resp.SetObject();
                     return resp;
                   });
  ASSERT_TRUE(waitForRegistration(*gw));
  expose("limited-e2e");

  std::thread first([this] { (void)httpPost("/invoke/limited-e2e", "{}"); });
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (svc->currentLoad() == 0 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_EQ(svc->currentLoad(), 1u);

  const auto start = std::chrono::steady_clock::now();
  auto res = httpPost("/invoke/limited-e2e", "{}");
  const auto took = std::chrono::steady_clock::now() - start;
  release->store(true);
  first.join();

  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 503);
  EXPECT_LT(took, std::chrono::milliseconds(1000));
  rapidjson::Document doc = parseBody(res->body);
  ASSERT_FALSE(doc.HasParseError());
  EXPECT_NE(json::getString(doc, "error").value_or("").find("Too many concurrent requests"),
            std::string::npos)
      << res->body;
  EXPECT_EQ(svc->totalRequests(), 1u);
}

// ── A request with no Content-Length and no Transfer-Encoding has an empty body ─
// (RFC 9112 §6.3). httplib used to read such a POST/PUT/DELETE until the client closed or its 5 s
// read timeout ran out, so `curl -XPOST` without -d took 5 s.
namespace {

// Sends `head` (request line + headers, no body) on a raw socket that stays open, as curl does,
// and returns the status line of the answer ("" if none within 10 s)
std::string rawStatusLine(const int port, const std::string& head) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return "";
  }
  timeval tv{.tv_sec = 10, .tv_usec = 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  std::string answer;
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
      ::send(fd, head.data(), head.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(head.size())) {
    char buf[512];
    while (answer.find("\r\n") == std::string::npos) {
      const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) {
        break;
      }
      answer.append(buf, static_cast<size_t>(n));
    }
  }
  ::close(fd);
  const auto end = answer.find("\r\n");
  return end == std::string::npos ? "" : answer.substr(0, end);
}

} // namespace

TEST_F(HttpE2ETest, RequestWithoutContentLength_IsAnsweredAtOnce) {
  ASSERT_TRUE(startStack(19323, "/tmp/rdws_e2e_283.sock"));
  expose("nocl-cap");

  for (const std::string method : {"POST", "PUT", "DELETE"}) {
    const std::string path = method == "POST" ? "/invoke/nocl-cap" : "/things/1";
    const auto start = std::chrono::steady_clock::now();
    const std::string status = rawStatusLine(
        httpPort, method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    const auto took = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(status.rfind("HTTP/1.1 ", 0), 0u) << method << ": no answer";
    EXPECT_LT(took, std::chrono::milliseconds(1000))
        << method << " " << path << " took "
        << std::chrono::duration_cast<std::chrono::milliseconds>(took).count() << " ms";
  }

  // A body announced by Content-Length is still read: the request reaches the gateway whole
  auto res = httpPost("/invoke/nocl-cap", R"({"message":"hello"})");
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, 503); // no service behind the capability: the body got past parsing
}

// ── Gateway config: partial PATCH, and a change that can't be saved ───────────

TEST_F(HttpE2ETest, ConfigPatch_KeepsTheFieldsTheBodyLeavesOut) {
  ASSERT_TRUE(startStack(19324, "/tmp/rdws_e2e_303a.sock"));
  httplib::Client cli("127.0.0.1", httpPort);

  auto first = cli.Patch("/config/capabilities/analytics",
                         R"({"timeoutMs":7000,"maxConcurrentRequests":3})", "application/json");
  ASSERT_TRUE(first);
  ASSERT_EQ(first->status, 200);

  auto second = cli.Patch("/config/capabilities/analytics", R"({"loadBalancing":"round_robin"})",
                          "application/json");
  ASSERT_TRUE(second);
  ASSERT_EQ(second->status, 200);

  const auto stored = gw->getConfig().capabilityOverride("analytics");
  ASSERT_TRUE(stored.has_value());
  EXPECT_EQ(stored->timeoutMs, std::chrono::milliseconds(7000));
  EXPECT_EQ(stored->maxConcurrentRequests, 3);
  EXPECT_EQ(stored->loadBalancing, LoadBalancingStrategy::ROUND_ROBIN);
}

TEST_F(HttpE2ETest, ConfigChangeThatCantBeSaved_Returns500AndChangesNothing) {
  // A config file in a directory that doesn't exist: every save fails
  ASSERT_TRUE(startStack(19325, "/tmp/rdws_e2e_303b.sock", {}, "/nonexistent-rdws-dir/gateway.json"));
  httplib::Client cli("127.0.0.1", httpPort);

  auto patch = cli.Patch("/config/capabilities/analytics", R"({"timeoutMs":7000})",
                         "application/json");
  ASSERT_TRUE(patch);
  EXPECT_EQ(patch->status, 500);
  EXPECT_FALSE(gw->getConfig().capabilityOverride("analytics").has_value());

  auto feature = cli.Put("/config/features/rate_limiting", R"({"enabled":true})",
                         "application/json");
  ASSERT_TRUE(feature);
  EXPECT_EQ(feature->status, 500);
  EXPECT_FALSE(gw->getConfig().isEnabled("rate_limiting"));

  auto removal = cli.Delete("/config/capabilities/analytics");
  ASSERT_TRUE(removal);
  EXPECT_EQ(removal->status, 500);
}

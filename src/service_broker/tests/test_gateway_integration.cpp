// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "../../shared/broker/ServiceClient.h"
#include "Services/ServiceGateway.h"
#include "../../shared/utils/json_helper.h"

#include <atomic>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <sys/time.h>
#include <gtest/gtest.h>
#include <rapidjson/document.h>
#include <string>
#include <thread>
#include <vector>

using namespace servicegateway;
namespace json = rdws::utils::json;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static ServiceIdentity makeIdentity(const std::string& serviceId,
                                    const std::vector<std::string>& caps) {
  ServiceIdentity id;
  id.serviceId = serviceId;
  id.serviceName = "integ_test_service";
  id.machineName = "localhost";
  id.version = "v1.0.0";
  id.capabilities = caps;
  id.maxConcurrent = 10;
  return id;
}

// Spin until the Unix socket file exists (gateway listener is ready).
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

// Spin until the gateway has at least one service registered (or we time out).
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

// ---------------------------------------------------------------------------
// Fixture for tests that need a gateway + client (ensures cleanup on failure)
// ---------------------------------------------------------------------------
class GatewayIntegrationTest : public ::testing::Test {
protected:
  std::unique_ptr<ServiceGateway> gw;
  std::unique_ptr<ServiceClient> client;
  std::thread clientThread;

  void TearDown() override {
    if (client) {
      client->stop();
    }
    if (clientThread.joinable()) {
      clientThread.join();
    }
    if (gw) {
      gw->stop();
    }
  }

  bool startGateway(int port, const std::string& sock) {
    gw = std::make_unique<ServiceGateway>(port, sock);
    if (!gw->start()) {
      return false;
    }
    return waitForSocket(sock);
  }

  void startClient(const ServiceIdentity& id, const std::string& addr) {
    client = std::make_unique<ServiceClient>(id, addr);
    clientThread = std::thread([this]() { client->run(); });
  }
};

// ---------------------------------------------------------------------------
// Scenario 1 — No service registered: sendRequest returns empty string (→503)
// ---------------------------------------------------------------------------
TEST(GatewayStandaloneTest, NoService_SendRequest_ReturnsEmpty) {
  // Gateway not started — no services in registry.
  ServiceGateway gw(19200, "/tmp/rdws_gw_integ_1.sock");

  rapidjson::Document payload;
  payload.SetObject();

  const std::string requestId = gw.sendRequest("ping", payload);
  EXPECT_TRUE(requestId.empty());
}

// ---------------------------------------------------------------------------
// Scenario 2 — waitForResponse with unknown requestId returns FAILED/404
//              immediately (no timeout needed).
// ---------------------------------------------------------------------------
TEST(GatewayStandaloneTest, WaitForUnknownRequest_ReturnsFailed404) {
  ServiceGateway gw(19201, "/tmp/rdws_gw_integ_2.sock");

  const PendingRequest result =
      gw.waitForResponse("nonexistent-request-id", std::chrono::milliseconds(5000));

  EXPECT_EQ(result.state, RequestState::FAILED);
  EXPECT_EQ(result.statusCode, 404);
}

// ---------------------------------------------------------------------------
// Scenario 3 — Full success cycle: gateway + ServiceClient + echo request
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, EchoRequest_ServiceResponds_Success) {
  const std::string sock = "/tmp/rdws_gw_integ_3.sock";
  ASSERT_TRUE(startGateway(19202, sock)) << "Gateway failed to start";

  startClient(makeIdentity("integ_echo_001", {"echo"}), "unix://" + sock);
  client->setRequestHandler([](const rapidjson::Document& req) -> rapidjson::Document {

    const std::string msg = json::getString(req, "message").value_or("");
    const std::string result = "echo: " + msg;

    rapidjson::Document resp;
    resp.SetObject();
    auto& alloc = resp.GetAllocator();

    rapidjson::Value respValue = json::JsonObj(alloc)
        .set("result", result)
        .set("status", "success")
        .take();
    respValue.Swap(resp);
    return resp;
  });

  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  rapidjson::Document payload;
  payload.SetObject();
  auto& alloc = payload.GetAllocator();
  rapidjson::Value payloadValue = json::JsonObj(alloc)
      .set("capability", "echo")
      .set("message", "hello")
      .take();
  payloadValue.Swap(payload);

  const std::string requestId = gw->sendRequest("echo", payload);
  ASSERT_FALSE(requestId.empty()) << "sendRequest should return a requestId";

  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(5000));

  EXPECT_EQ(result.state, RequestState::COMPLETED);
  EXPECT_EQ(result.statusCode, 200);
  EXPECT_FALSE(result.responsePayload.empty());

  rapidjson::Document resp;
  resp.Parse(result.responsePayload.c_str());
  ASSERT_FALSE(resp.HasParseError());
  const auto& responseValue = json::getString(resp, "result");
  ASSERT_TRUE(responseValue.has_value());
  EXPECT_EQ(responseValue.value(), "echo: hello");
}

// ---------------------------------------------------------------------------
// Scenario 4 — Slow service: waitForResponse times out → TIMED_OUT / 504
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, SlowService_WaitForResponse_TimesOut) {
  const std::string sock = "/tmp/rdws_gw_integ_4.sock";
  ASSERT_TRUE(startGateway(19203, sock)) << "Gateway failed to start";

  // Use shared_ptr so the flag outlives the test body (TearDown must join the thread).
  auto stopHandler = std::make_shared<std::atomic<bool>>(false);

  startClient(makeIdentity("integ_slow_001", {"slow"}), "unix://" + sock);
  client->setRequestHandler([stopHandler](const rapidjson::Document&) -> rapidjson::Document {
    for (int i = 0; i < 100 && !stopHandler->load(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    rapidjson::Document resp;
    resp.SetObject();
    return resp;
  });

  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  rapidjson::Document payload;
  payload.SetObject();

  const std::string requestId = gw->sendRequest("slow", payload);
  ASSERT_FALSE(requestId.empty());

  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(300));

  EXPECT_EQ(result.state, RequestState::TIMED_OUT);
  EXPECT_EQ(result.statusCode, 504);

  *stopHandler = true; // signal handler to exit so TearDown can join
}

// ---------------------------------------------------------------------------
// Scenario 5 — Service disconnects mid-flight → FAILED / 503
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, ServiceDisconnects_InFlight_RequestFails) {
  const std::string sock = "/tmp/rdws_gw_integ_5.sock";
  ASSERT_TRUE(startGateway(19204, sock)) << "Gateway failed to start";

  // Use shared_ptr so flags outlive the test body.
  auto handlerStarted = std::make_shared<std::atomic<bool>>(false);
  auto stopHandler = std::make_shared<std::atomic<bool>>(false);

  startClient(makeIdentity("integ_disc_001", {"disconnect"}), "unix://" + sock);
  client->setRequestHandler(
      [handlerStarted, stopHandler](const rapidjson::Document&) -> rapidjson::Document {
        handlerStarted->store(true);
        for (int i = 0; i < 200 && !stopHandler->load(); ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        rapidjson::Document resp;
        resp.SetObject();
        return resp;
      });

  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  rapidjson::Document payload;
  payload.SetObject();

  const std::string requestId = gw->sendRequest("disconnect", payload);
  ASSERT_FALSE(requestId.empty());

  // Wait until the handler has started processing the request.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
  while (!handlerStarted->load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_TRUE(handlerStarted->load()) << "Handler did not start in time";

  // Disconnect the service while the request is in-flight.
  *stopHandler = true;
  client->stop();
  if (clientThread.joinable()) {
    clientThread.join();
  }

  // Gateway should fail the pending request immediately upon disconnect.
  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(2000));

  EXPECT_EQ(result.state, RequestState::FAILED);
  EXPECT_EQ(result.statusCode, 503);
}

// ---------------------------------------------------------------------------
// Scenario 6 — Service reconnects with the same serviceId → new request must
// reach the NEW connection, not the stale one.
//
// Regressão: ServiceGateway::closeConnection não removia a entrada de
// activeConnections nem fechava o fd no SO. Numa reconexão do mesmo serviço,
// connectedFd (que itera o map em ordem ascendente de fd) quase sempre
// encontrava a entrada antiga e morta antes da nova, roteando a mensagem pro
// buraco — sem erro, sem timeout, silenciosamente perdida. Só aparecia após a
// PRIMEIRA reconexão (deploy, restart, crash), nunca na conexão inicial.
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, ServiceReconnects_SameId_NewRequestReachesNewConnection) {
  const std::string sock = "/tmp/rdws_gw_integ_6.sock";
  ASSERT_TRUE(startGateway(19205, sock)) << "Gateway failed to start";

  // First connection: register, then disconnect cleanly (no in-flight request).
  startClient(makeIdentity("integ_reconnect_001", {"reconnect"}), "unix://" + sock);
  client->setRequestHandler([](const rapidjson::Document&) -> rapidjson::Document {
    rapidjson::Document resp;
    resp.SetObject();
    return resp;
  });
  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  client->stop();
  if (clientThread.joinable()) {
    clientThread.join();
  }

  // Second connection, same serviceId — simulates a container/process restart.
  auto secondHandlerCalled = std::make_shared<std::atomic<bool>>(false);
  auto secondClient =
      std::make_unique<ServiceClient>(makeIdentity("integ_reconnect_001", {"reconnect"}),
                                      "unix://" + sock);
  secondClient->setRequestHandler(
      [secondHandlerCalled](const rapidjson::Document&) -> rapidjson::Document {
        secondHandlerCalled->store(true);
        rapidjson::Document resp;
        resp.SetObject();
        resp.AddMember("status", "success", resp.GetAllocator());
        return resp;
      });
  std::thread secondClientThread([&secondClient]() { secondClient->run(); });

  // Wait for the new connection to register (gw->getHealth() will show 1 service
  // again once re-registered — same count as before, so poll for a fresh response
  // instead of relying on waitForRegistration's "non-empty" check).
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
  bool reconnected = false;
  while (std::chrono::steady_clock::now() < deadline) {
    const auto health = gw->getHealth();
    if (health.HasMember("services") && health["services"].IsArray() &&
        !health["services"].GetArray().Empty()) {
      reconnected = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(reconnected) << "Service did not re-register in time";

  rapidjson::Document payload;
  payload.SetObject();

  const std::string requestId = gw->sendRequest("reconnect", payload);
  ASSERT_FALSE(requestId.empty()) << "sendRequest should find the reconnected service";

  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(2000));

  secondClient->stop();
  secondClientThread.join();

  EXPECT_TRUE(secondHandlerCalled->load())
      << "Request was not delivered to the reconnected (new) connection — "
         "likely routed to a stale/dead connection left in activeConnections";
  EXPECT_EQ(result.state, RequestState::COMPLETED);
  EXPECT_EQ(result.statusCode, 200);
}

// ---------------------------------------------------------------------------
// Scenario 6 — ServiceClient::invoke(): one service synchronously calling another
// service's capability through the gateway (the client-originated INVOKE/
// INVOKE_RESPONSE protocol backing the device_service -> field_service
// convenience client described in docs/Plano_Gateway_HTTP.md).
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, Invoke_CallerReachesResponder_Success) {
  const std::string sock = "/tmp/rdws_gw_integ_6.sock";
  ASSERT_TRUE(startGateway(19206, sock)) << "Gateway failed to start";

  // "responder" service, plays the role of field_service.
  startClient(makeIdentity("integ_responder_001", {"invoke.target"}), "unix://" + sock);
  client->setRequestHandler([](const rapidjson::Document& req) -> rapidjson::Document {
    const std::string id = json::getString(req, "id").value_or("");
    rapidjson::Document resp;
    resp.SetObject();
    auto& alloc = resp.GetAllocator();
    rapidjson::Value respValue = json::JsonObj(alloc)
        .set("success", id == "42")
        .set("statusCode", id == "42" ? 200 : 404)
        .take();
    respValue.Swap(resp);
    return resp;
  });
  ASSERT_TRUE(waitForRegistration(*gw)) << "Responder did not register in time";

  // "caller" service, plays the role of device_service.
  ServiceClient caller(makeIdentity("integ_caller_001", {}), "unix://" + sock);
  std::thread callerThread([&caller]() { caller.run(); });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
  while (!caller.isRegistered() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(caller.isRegistered()) << "Caller did not register in time";

  rapidjson::Document data;
  data.SetObject();
  auto& alloc = data.GetAllocator();
  rapidjson::Value dataValue = json::JsonObj(alloc).set("id", "42").take();
  dataValue.Swap(data);

  const InvokeResult result = caller.invoke("invoke.target", data, std::chrono::milliseconds(2000));

  caller.stop();
  callerThread.join();

  EXPECT_TRUE(result.success);
  EXPECT_EQ(result.statusCode, 200);
  ASSERT_FALSE(result.responsePayload.empty());

  rapidjson::Document resp;
  resp.Parse(result.responsePayload.c_str());
  ASSERT_FALSE(resp.HasParseError());
  EXPECT_TRUE(json::getBool(resp, "success").value_or(false));
}

// ---------------------------------------------------------------------------
// Scenario 6b — regression: a SINGLE ServiceClient instance must reconnect on
// its own after the broker connection drops (e.g. gateway restart), without
// the owning process re-creating the client. Covers the run()/messageLoop()
// reconnect-with-backoff loop added after SensorSimulatorService went silent
// for ~20min following a dropped connection with no automatic recovery.
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, ClientReconnectsAutomatically_AfterGatewayRestart) {
  const std::string sock = "/tmp/rdws_gw_integ_6b.sock";
  const int port = 19210;

  ASSERT_TRUE(startGateway(port, sock)) << "Gateway failed to start";

  startClient(makeIdentity("integ_autoreconnect_001", {"echo"}), "unix://" + sock);
  client->setRequestHandler([](const rapidjson::Document&) -> rapidjson::Document {
    rapidjson::Document resp;
    resp.SetObject();
    resp.AddMember("success", true, resp.GetAllocator());
    return resp;
  });
  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  // Kill the gateway out from under the still-running client — this closes the
  // client's socket fd server-side, so its messageLoop() sees recv() fail and
  // (with the fix) tears down and retries connect() on its own, without stop()
  // ever being called on the client.
  gw->stop();

  // Bring a brand-new gateway back up on the same addresses. The client thread
  // is still alive (never stopped) and must reconnect + re-register by itself.
  gw = std::make_unique<ServiceGateway>(port, sock);
  ASSERT_TRUE(gw->start()) << "Gateway failed to restart";
  ASSERT_TRUE(waitForSocket(sock)) << "Restarted gateway socket did not appear";

  ASSERT_TRUE(waitForRegistration(*gw, std::chrono::milliseconds(10000)))
      << "Client did not reconnect and re-register on its own after gateway restart";

  rapidjson::Document payload;
  payload.SetObject();

  const std::string requestId = gw->sendRequest("echo", payload);
  ASSERT_FALSE(requestId.empty()) << "sendRequest should find the auto-reconnected service";

  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(2000));

  EXPECT_EQ(result.state, RequestState::COMPLETED);
  EXPECT_EQ(result.statusCode, 200);
}

// ---------------------------------------------------------------------------
// Scenario 7 — ServiceClient::invoke(): no service registered for the capability
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, Invoke_NoServiceForCapability_ReturnsFailure) {
  const std::string sock = "/tmp/rdws_gw_integ_7.sock";
  ASSERT_TRUE(startGateway(19207, sock)) << "Gateway failed to start";

  ServiceClient caller(makeIdentity("integ_caller_002", {}), "unix://" + sock);
  std::thread callerThread([&caller]() { caller.run(); });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
  while (!caller.isRegistered() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(caller.isRegistered()) << "Caller did not register in time";

  rapidjson::Document data;
  data.SetObject();

  const InvokeResult result =
      caller.invoke("no.such.capability", data, std::chrono::milliseconds(1000));

  caller.stop();
  callerThread.join();

  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.statusCode, 503);
}

// ---------------------------------------------------------------------------
// Scenario 7b — regression: invoke() must inject "capability" into the payload
// itself, not just the wire envelope. CapabilityRouter::dispatchCapability (used by
// every App*Service, e.g. field_service) reads "capability" from inside the request
// document — the same reason HttpGateway injects it manually for HTTP-triggered
// requests. Without this, the target responds 404 "Unknown capability: " (empty).
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, Invoke_InjectsCapabilityIntoPayload) {
  const std::string sock = "/tmp/rdws_gw_integ_7b.sock";
  ASSERT_TRUE(startGateway(19209, sock)) << "Gateway failed to start";

  startClient(makeIdentity("integ_responder_002", {"field.get"}), "unix://" + sock);
  client->setRequestHandler([](const rapidjson::Document& req) -> rapidjson::Document {
    // Mirrors rdws::utils::dispatchCapability: reads "capability" from the payload,
    // not the wire envelope.
    const std::string cap = json::getString(req, "capability").value_or("");
    rapidjson::Document resp;
    resp.SetObject();
    auto& alloc = resp.GetAllocator();
    rapidjson::Value respValue = json::JsonObj(alloc)
        .set("success", cap == "field.get")
        .set("statusCode", cap == "field.get" ? 200 : 404)
        .take();
    respValue.Swap(resp);
    return resp;
  });
  ASSERT_TRUE(waitForRegistration(*gw)) << "Responder did not register in time";

  ServiceClient caller(makeIdentity("integ_caller_003", {}), "unix://" + sock);
  std::thread callerThread([&caller]() { caller.run(); });
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (!caller.isRegistered() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(caller.isRegistered()) << "Caller did not register in time";
  }

  rapidjson::Document data;
  data.SetObject();
  auto& alloc = data.GetAllocator();
  rapidjson::Value pathParams = json::JsonObj(alloc).set("id", "42").take();
  rapidjson::Value dataValue =
      json::JsonObj(alloc).setValue("pathParameters", std::move(pathParams)).take();
  data.Swap(dataValue);

  const InvokeResult result = caller.invoke("field.get", data, std::chrono::milliseconds(2000));

  caller.stop();
  callerThread.join();

  ASSERT_TRUE(result.success) << "error=" << result.errorMessage;
  rapidjson::Document resp;
  resp.Parse(result.responsePayload.c_str());
  ASSERT_FALSE(resp.HasParseError());
  EXPECT_TRUE(json::getBool(resp, "success").value_or(false));
}

// ---------------------------------------------------------------------------
// Scenario 8 — regression: a service's own request handler calling invoke() while
// handling an inbound REQUEST must not deadlock. Before handleRequest() dispatched
// the handler onto its own thread, this scenario hung until invoke()'s timeout: the
// handler ran inline on the message loop thread, so that thread could never get
// back to recv() to read the INVOKE_RESPONSE it was itself blocking on (this is
// exactly the device_service -> field_service shape via FieldServiceClient).
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, HandlerCallingInvoke_DoesNotDeadlockOwnMessageLoop) {
  const std::string sock = "/tmp/rdws_gw_integ_8.sock";
  ASSERT_TRUE(startGateway(19208, sock)) << "Gateway failed to start";

  // "downstream" service — analogous to field_service.
  ServiceClient downstream(makeIdentity("integ_downstream_001", {"downstream.get"}),
                           "unix://" + sock);
  std::thread downstreamThread([&downstream]() { downstream.run(); });
  downstream.setRequestHandler([](const rapidjson::Document&) -> rapidjson::Document {
    rapidjson::Document resp;
    resp.SetObject();
    resp.AddMember("success", true, resp.GetAllocator());
    return resp;
  });

  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (!downstream.isRegistered() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(downstream.isRegistered()) << "Downstream service did not register in time";
  }

  // "upstream" service — analogous to device_service: its own request handler
  // calls invoke() on the downstream capability before answering.
  startClient(makeIdentity("integ_upstream_001", {"upstream.create"}), "unix://" + sock);
  client->setRequestHandler([this](const rapidjson::Document&) -> rapidjson::Document {
    rapidjson::Document data;
    data.SetObject();
    const InvokeResult inner = client->invoke("downstream.get", data, std::chrono::milliseconds(2000));

    rapidjson::Document resp;
    resp.SetObject();
    resp.AddMember("innerSuccess", inner.success, resp.GetAllocator());
    return resp;
  });
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (!client->isRegistered() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(client->isRegistered()) << "Upstream service did not register in time";
  }

  // Drive it the same way an HTTP caller would: gateway sendRequest + waitForResponse.
  rapidjson::Document payload;
  payload.SetObject();
  auto& alloc = payload.GetAllocator();
  rapidjson::Value payloadValue = json::JsonObj(alloc).set("capability", "upstream.create").take();
  payloadValue.Swap(payload);

  const std::string requestId = gw->sendRequest("upstream.create", payload);
  ASSERT_FALSE(requestId.empty());

  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(4000));

  downstream.stop();
  downstreamThread.join();

  ASSERT_EQ(result.state, RequestState::COMPLETED)
      << "Outer request timed out — the inner invoke() likely deadlocked the "
         "upstream service's own message loop";

  rapidjson::Document resp;
  resp.Parse(result.responsePayload.c_str());
  ASSERT_FALSE(resp.HasParseError());
  EXPECT_TRUE(json::getBool(resp, "innerSuccess").value_or(false));
}

// ---------------------------------------------------------------------------
// The service answers before anyone waits: the response must not be lost
// ---------------------------------------------------------------------------
// HttpGateway calls sendRequest() and only then waitForResponse(). A fast service can answer in
// between; the gateway used to take "no waiter yet" for a fire-and-forget request and erase it,
// so waitForResponse() returned 404 "Request not found" for a request that succeeded. Forced
// here by waiting for the response to be processed before calling waitForResponse().

namespace {

// Polls until the gateway has processed the response for `requestId`: the request is either
// COMPLETED or already gone (erased). Returns false on timeout.
bool waitUntilResponseProcessed(const ServiceGateway& gw, const std::string& requestId) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < deadline) {
    const rapidjson::Document status = gw.getRequestStatus(requestId);
    if (!json::getBool(status, "found").value_or(false) ||
        json::getString(status, "status").value_or("") == "completed") {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

rapidjson::Document okResponse(const rapidjson::Document&) {
  rapidjson::Document resp;
  resp.SetObject();
  resp.AddMember("ok", true, resp.GetAllocator());
  return resp;
}

} // namespace

TEST_F(GatewayIntegrationTest, ResponseBeforeWaiter_StillCollected) {
  const std::string sock = "/tmp/rdws_gw_integ_184a.sock";
  ASSERT_TRUE(startGateway(19211, sock)) << "Gateway failed to start";
  startClient(makeIdentity("integ_fast_001", {"fast"}), "unix://" + sock);
  client->setRequestHandler(okResponse);
  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  rapidjson::Document payload;
  payload.SetObject();
  payload.AddMember("capability", "fast", payload.GetAllocator());
  const std::string requestId = gw->sendRequest("fast", payload);
  ASSERT_FALSE(requestId.empty());

  ASSERT_TRUE(waitUntilResponseProcessed(*gw, requestId));
  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(1000));

  EXPECT_EQ(result.state, RequestState::COMPLETED) << result.errorMessage;
  EXPECT_EQ(result.statusCode, 200);
  EXPECT_FALSE(result.responsePayload.empty());
  // Collected once: the slot is gone afterwards
  EXPECT_FALSE(json::getBool(gw->getRequestStatus(requestId), "found").value_or(true));
}

// Fire-and-forget requests (the persistence bridges) are still reclaimed as soon as the
// response arrives, without waiting for cleanupExpiredRequests()'s retention window.
TEST_F(GatewayIntegrationTest, FireAndForget_ReclaimedOnResponse) {
  const std::string sock = "/tmp/rdws_gw_integ_184b.sock";
  ASSERT_TRUE(startGateway(19212, sock)) << "Gateway failed to start";
  startClient(makeIdentity("integ_ff_001", {"ff"}), "unix://" + sock);
  client->setRequestHandler(okResponse);
  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  rapidjson::Document payload;
  payload.SetObject();
  payload.AddMember("capability", "ff", payload.GetAllocator());
  const std::string requestId = gw->sendFireAndForget("ff", payload);
  ASSERT_FALSE(requestId.empty());

  // Not "completed and kept": gone once processed
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  bool gone = false;
  while (!gone && std::chrono::steady_clock::now() < deadline) {
    gone = !json::getBool(gw->getRequestStatus(requestId), "found").value_or(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_TRUE(gone);
}


// ---------------------------------------------------------------------------
// Concurrent requests to one service. Each request runs on its own worker, and an API service has
// one database connection, which takes one transaction at a time.
// ---------------------------------------------------------------------------
namespace {

// Stands in for a service's single database connection: how many transactions were open at once
class OneConnection {
public:
  void begin() {
    const int open = ++open_;
    int seen = maxOpen_.load();
    while (open > seen && !maxOpen_.compare_exchange_weak(seen, open)) {
    }
  }
  void commit() {
    --open_;
  }
  [[nodiscard]] int maxOpen() const {
    return maxOpen_.load();
  }

private:
  std::atomic<int> open_{0};
  std::atomic<int> maxOpen_{0};
};

// A request with a transaction that takes a while, like device_service's create
RequestHandler withTransaction(const std::shared_ptr<OneConnection>& db) {
  return [db](const rapidjson::Document& req) {
    db->begin();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    db->commit();
    return okResponse(req);
  };
}

std::string sendTo(ServiceGateway& gw, const std::string& capability) {
  rapidjson::Document payload;
  payload.SetObject();
  payload.AddMember("capability", rapidjson::Value(capability.c_str(), payload.GetAllocator()),
                    payload.GetAllocator());
  return gw.sendRequest(capability, payload);
}

std::vector<PendingRequest> sendAtOnce(ServiceGateway& gw, const std::string& capability,
                                       int count) {
  std::vector<std::string> ids;
  for (int i = 0; i < count; ++i) {
    ids.push_back(sendTo(gw, capability));
  }
  std::vector<PendingRequest> results;
  for (const auto& id : ids) {
    results.push_back(gw.waitForResponse(id, std::chrono::milliseconds(5000)));
  }
  return results;
}

template <typename Predicate> bool waitUntil(Predicate done) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!done()) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

} // namespace

// Why the lock is needed: without it, the requests' transactions overlap on the one connection
TEST_F(GatewayIntegrationTest, ConcurrentRequests_WithoutLock_ShareTheConnection) {
  const std::string sock = "/tmp/rdws_gw_integ_258a.sock";
  ASSERT_TRUE(startGateway(19213, sock)) << "Gateway failed to start";
  auto db = std::make_shared<OneConnection>();
  startClient(makeIdentity("integ_db_001", {"db"}), "unix://" + sock);
  client->setRequestHandler(withTransaction(db));
  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  for (const auto& result : sendAtOnce(*gw, "db", 8)) {
    EXPECT_EQ(result.statusCode, 200);
  }
  EXPECT_GT(db->maxOpen(), 1);
}

TEST_F(GatewayIntegrationTest, ConcurrentRequests_Serialized_OneTransactionAtATime) {
  const std::string sock = "/tmp/rdws_gw_integ_258b.sock";
  ASSERT_TRUE(startGateway(19214, sock)) << "Gateway failed to start";
  auto db = std::make_shared<OneConnection>();
  static std::mutex dbMutex;
  startClient(makeIdentity("integ_db_002", {"db"}), "unix://" + sock);
  client->setRequestHandler(serialized(dbMutex, withTransaction(db)));
  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  for (const auto& result : sendAtOnce(*gw, "db", 8)) {
    EXPECT_EQ(result.statusCode, 200);
  }
  EXPECT_EQ(db->maxOpen(), 1);
  // The counters, written by the workers, add up
  EXPECT_TRUE(waitUntil([this] { return client->currentLoad() == 0; }));
  EXPECT_EQ(client->totalRequests(), 8u);
  EXPECT_EQ(client->errorCount(), 0u);
}

// Over the service's maxConcurrent: 503 at once, not queued; the service stays up
TEST_F(GatewayIntegrationTest, RequestsOverTheCap_Get503AtOnce) {
  const std::string sock = "/tmp/rdws_gw_integ_258c.sock";
  ASSERT_TRUE(startGateway(19215, sock)) << "Gateway failed to start";
  auto release = std::make_shared<std::atomic<bool>>(false);
  auto id = makeIdentity("integ_cap_001", {"cap"});
  id.maxConcurrent = 2;
  startClient(id, "unix://" + sock);
  client->setRequestHandler([release](const rapidjson::Document& req) {
    for (int i = 0; i < 500 && !release->load(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return okResponse(req);
  });
  ASSERT_TRUE(waitForRegistration(*gw)) << "Service did not register in time";

  const std::string first = sendTo(*gw, "cap");
  const std::string second = sendTo(*gw, "cap");
  ASSERT_TRUE(waitUntil([this] { return client->currentLoad() == 2; }));

  for (int i = 0; i < 2; ++i) {
    const auto start = std::chrono::steady_clock::now();
    const auto over = gw->waitForResponse(sendTo(*gw, "cap"), std::chrono::milliseconds(2000));
    EXPECT_EQ(over.state, RequestState::FAILED);
    EXPECT_EQ(over.statusCode, 503);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(1000));
  }

  release->store(true);
  EXPECT_EQ(gw->waitForResponse(first, std::chrono::milliseconds(5000)).statusCode, 200);
  EXPECT_EQ(gw->waitForResponse(second, std::chrono::milliseconds(5000)).statusCode, 200);
  const std::string after = sendTo(*gw, "cap");
  EXPECT_EQ(gw->waitForResponse(after, std::chrono::milliseconds(5000)).statusCode, 200);
  EXPECT_TRUE(waitUntil([this] { return client->currentLoad() == 0; }));
  EXPECT_EQ(client->totalRequests(), 3u);
}

// ---------------------------------------------------------------------------
// Per-capability maxConcurrentRequests (GatewayConfig): over it, the gateway refuses at once (503)
// without sending; a slot comes back when a request completes or times out. 0 = no limit.
// ---------------------------------------------------------------------------
namespace {

// A handler that holds every request until `release`, at most 5 s
RequestHandler heldUntil(const std::shared_ptr<std::atomic<bool>>& release) {
  return [release](const rapidjson::Document& req) {
    for (int i = 0; i < 500 && !release->load(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return okResponse(req);
  };
}

void limit(ServiceGateway& gw, const std::string& capability, int max) {
  CapabilityConfig cfg;
  cfg.maxConcurrentRequests = max;
  ASSERT_TRUE(gw.getConfig().setCapabilityConfig(capability, cfg));
}

std::string sendTo(ServiceGateway& gw, const std::string& capability, std::string& refusal) {
  rapidjson::Document payload;
  payload.SetObject();
  return gw.sendRequest(capability, payload, LoadBalancingStrategy::LEAST_LOADED, &refusal);
}

} // namespace

TEST_F(GatewayIntegrationTest, CapabilityLimit_RefusesOverIt_FreesOnCompletion) {
  const std::string sock = "/tmp/rdws_gw_integ_274a.sock";
  ASSERT_TRUE(startGateway(19217, sock));
  auto release = std::make_shared<std::atomic<bool>>(false);
  startClient(makeIdentity("integ_limit_001", {"limited", "free"}), "unix://" + sock);
  client->setRequestHandler(heldUntil(release));
  ASSERT_TRUE(waitForRegistration(*gw));
  limit(*gw, "limited", 2);

  std::string refusal;
  const std::string first = sendTo(*gw, "limited", refusal);
  const std::string second = sendTo(*gw, "limited", refusal);
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(second.empty());
  ASSERT_TRUE(waitUntil([this] { return client->currentLoad() == 2; }));

  // The third is refused by the gateway itself: it never reaches the service
  const std::string third = sendTo(*gw, "limited", refusal);
  EXPECT_TRUE(third.empty());
  EXPECT_NE(refusal.find("Too many concurrent requests for capability limited"), std::string::npos)
      << refusal;
  // Another capability of the same service has no limit
  std::string none;
  const std::string other = sendTo(*gw, "free", none);
  EXPECT_FALSE(other.empty()) << none;

  release->store(true);
  EXPECT_EQ(gw->waitForResponse(first, std::chrono::milliseconds(5000)).statusCode, 200);
  EXPECT_EQ(gw->waitForResponse(second, std::chrono::milliseconds(5000)).statusCode, 200);
  EXPECT_EQ(gw->waitForResponse(other, std::chrono::milliseconds(5000)).statusCode, 200);
  const std::string after = sendTo(*gw, "limited", refusal);
  ASSERT_FALSE(after.empty()) << refusal;
  EXPECT_EQ(gw->waitForResponse(after, std::chrono::milliseconds(5000)).statusCode, 200);
  EXPECT_TRUE(waitUntil([this] { return client->currentLoad() == 0; }));
  EXPECT_EQ(client->totalRequests(), 4u);
}

TEST_F(GatewayIntegrationTest, CapabilityLimit_TimedOutRequestFreesItsSlot) {
  const std::string sock = "/tmp/rdws_gw_integ_274b.sock";
  ASSERT_TRUE(startGateway(19218, sock));
  auto release = std::make_shared<std::atomic<bool>>(false);
  startClient(makeIdentity("integ_limit_002", {"limited"}), "unix://" + sock);
  client->setRequestHandler(heldUntil(release));
  ASSERT_TRUE(waitForRegistration(*gw));
  limit(*gw, "limited", 1);

  std::string refusal;
  const std::string first = sendTo(*gw, "limited", refusal);
  ASSERT_FALSE(first.empty());
  EXPECT_TRUE(sendTo(*gw, "limited", refusal).empty());

  EXPECT_EQ(gw->waitForResponse(first, std::chrono::milliseconds(200)).statusCode, 504);
  const std::string next = sendTo(*gw, "limited", refusal);
  EXPECT_FALSE(next.empty()) << refusal;
  release->store(true);
  EXPECT_EQ(gw->waitForResponse(next, std::chrono::milliseconds(5000)).statusCode, 200);
}

TEST_F(GatewayIntegrationTest, CapabilityLimit_AppliesToInvokeBetweenServices) {
  const std::string sock = "/tmp/rdws_gw_integ_274c.sock";
  ASSERT_TRUE(startGateway(19219, sock));
  auto release = std::make_shared<std::atomic<bool>>(false);
  startClient(makeIdentity("integ_limit_003", {"limited"}), "unix://" + sock);
  client->setRequestHandler(heldUntil(release));
  ASSERT_TRUE(waitForRegistration(*gw));
  limit(*gw, "limited", 1);

  std::string refusal;
  const std::string held = sendTo(*gw, "limited", refusal);
  ASSERT_FALSE(held.empty());

  ServiceClient caller(makeIdentity("integ_limit_caller", {}), "unix://" + sock);
  std::thread callerThread([&caller] { caller.run(); });
  ASSERT_TRUE(waitUntil([&caller] { return caller.isRegistered(); }));
  rapidjson::Document data;
  data.SetObject();
  const auto start = std::chrono::steady_clock::now();
  const InvokeResult result = caller.invoke("limited", data, std::chrono::milliseconds(2000));
  const auto took = std::chrono::steady_clock::now() - start;
  caller.stop();
  callerThread.join();

  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.statusCode, 503);
  EXPECT_LT(took, std::chrono::milliseconds(1000));
  release->store(true);
  EXPECT_EQ(gw->waitForResponse(held, std::chrono::milliseconds(5000)).statusCode, 200);
}

// ---------------------------------------------------------------------------
// A RESPONSE only completes a request from the connection it was sent to: request ids are
// sequential, so any connection to the broker could otherwise answer for a service
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, ResponseFromAnotherConnection_IsIgnored) {
  const std::string sock = "/tmp/rdws_gw_integ_272.sock";
  ASSERT_TRUE(startGateway(19216, sock));

  auto release = std::make_shared<std::atomic<bool>>(false);
  startClient(makeIdentity("integ_bound_001", {"bound"}), "unix://" + sock);
  client->setRequestHandler([release](const rapidjson::Document&) {
    for (int i = 0; i < 500 && !release->load(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    rapidjson::Document resp;
    resp.SetObject();
    resp.AddMember("result", "real", resp.GetAllocator());
    return resp;
  });
  ASSERT_TRUE(waitForRegistration(*gw));

  rapidjson::Document payload;
  payload.SetObject();
  const std::string requestId = gw->sendRequest("bound", payload);
  ASSERT_FALSE(requestId.empty());

  // Another connection, never identified, answers first with the guessed id
  const int rogue = ::socket(AF_UNIX, SOCK_STREAM, 0);
  ASSERT_GE(rogue, 0);
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock.c_str());
  ASSERT_EQ(::connect(rogue, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
  const std::string forged =
      R"({"type":"RESPONSE","requestId":")" + requestId + R"(","data":{"result":"rogue"}})" + "\n";
  ASSERT_EQ(::send(rogue, forged.data(), forged.size(), MSG_NOSIGNAL),
            static_cast<ssize_t>(forged.size()));
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  *release = true;

  const PendingRequest result = gw->waitForResponse(requestId, std::chrono::milliseconds(5000));
  ::close(rogue);

  ASSERT_EQ(result.state, RequestState::COMPLETED);
  rapidjson::Document resp;
  resp.Parse(result.responsePayload.c_str());
  ASSERT_FALSE(resp.HasParseError());
  EXPECT_EQ(json::getString(resp, "result").value_or(""), "real");
}

// ---------------------------------------------------------------------------
// Many threads sending to one connection at once (HTTP workers, PONG/ACK, INVOKE responses): every
// frame arrives whole. A raw socket plays the service, to see the bytes as they come.
// ---------------------------------------------------------------------------
TEST_F(GatewayIntegrationTest, ConcurrentLargeFrames_ArriveWhole) {
  const std::string sock = "/tmp/rdws_gw_integ_270.sock";
  ASSERT_TRUE(startGateway(19220, sock));

  const int peer = ::socket(AF_UNIX, SOCK_STREAM, 0);
  ASSERT_GE(peer, 0);
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock.c_str());
  ASSERT_EQ(::connect(peer, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);

  rapidjson::Document identify;
  identify.SetObject();
  auto& alloc = identify.GetAllocator();
  identify.AddMember("type", "IDENTIFY", alloc);
  identify.AddMember("identity", makeIdentity("integ_frames_001", {"frames"}).toJsonValue(alloc),
                     alloc);
  const std::string identifyFrame = json::docToString(identify) + "\n";
  ASSERT_EQ(::send(peer, identifyFrame.data(), identifyFrame.size(), MSG_NOSIGNAL),
            static_cast<ssize_t>(identifyFrame.size()));
  ASSERT_TRUE(waitForRegistration(*gw));

  // Frames far larger than the socket buffer, so each send() blocks part way through
  constexpr int kSenders = 8;
  constexpr std::size_t kSize = 512 * 1024;
  std::vector<std::thread> senders;
  std::atomic<int> sent{0};
  for (int i = 0; i < kSenders; ++i) {
    senders.emplace_back([&, i] {
      rapidjson::Document payload;
      payload.SetObject();
      const std::string body(kSize, static_cast<char>('a' + i));
      payload.AddMember("sender", i, payload.GetAllocator());
      payload.AddMember("body", rapidjson::Value(body.c_str(), payload.GetAllocator()),
                        payload.GetAllocator());
      if (!gw->sendRequest("frames", payload).empty()) {
        ++sent;
      }
    });
  }

  // Reads the REQUEST frames (the ACKNOWLEDGED comes first) until every one is in, or 10 s, while
  // the senders are still writing
  std::string received;
  std::vector<std::string> frames;
  char buffer[65536];
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  timeval tv{.tv_sec = 0, .tv_usec = 200000};
  ::setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  while (frames.size() < kSenders && std::chrono::steady_clock::now() < deadline) {
    const ssize_t n = ::recv(peer, buffer, sizeof(buffer), 0);
    if (n > 0) {
      received.append(buffer, static_cast<std::size_t>(n));
      for (auto end = received.find('\n'); end != std::string::npos; end = received.find('\n')) {
        std::string frame = received.substr(0, end);
        received.erase(0, end + 1);
        if (frame.find("\"type\":\"REQUEST\"") != std::string::npos) {
          frames.push_back(std::move(frame));
        }
      }
    }
  }
  ::shutdown(peer, SHUT_RDWR); // a sender still blocked (the test failing) returns
  for (auto& t : senders) {
    t.join();
  }
  ::close(peer);

  EXPECT_EQ(sent.load(), kSenders);
  ASSERT_EQ(frames.size(), static_cast<std::size_t>(kSenders));
  std::set<int> seen;
  for (const auto& frame : frames) {
    rapidjson::Document doc;
    doc.Parse(frame.c_str());
    ASSERT_FALSE(doc.HasParseError()) << "a frame arrived mixed with another";
    ASSERT_TRUE(doc.HasMember("data") && doc["data"].IsObject());
    const int sender = json::getInt(doc["data"], "sender").value_or(-1);
    const std::string body = json::getString(doc["data"], "body").value_or("");
    EXPECT_EQ(body, std::string(kSize, static_cast<char>('a' + sender)));
    seen.insert(sender);
  }
  EXPECT_EQ(seen.size(), static_cast<std::size_t>(kSenders));
}

// ---------------------------------------------------------------------------
// stop() waits for every connection's reader thread: none is left using the gateway after it
// returns (they used to be detached, and could touch a destroyed gateway or a reused fd)
// ---------------------------------------------------------------------------
namespace {

std::size_t threadCount() {
  return static_cast<std::size_t>(
      std::distance(std::filesystem::directory_iterator("/proc/self/task"),
                    std::filesystem::directory_iterator{}));
}

// A joined thread can still be listed for a moment: join() returns when the kernel clears the
// thread's tid, a little before the task leaves /proc/self/task
bool threadCountSettlesAt(const std::size_t expected) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (threadCount() > expected) {
    if (std::chrono::steady_clock::now() > deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return threadCount() == expected;
}

int connectRaw(const std::string& sock) {
  const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock.c_str());
  if (fd >= 0 && ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

} // namespace

TEST(GatewayShutdown, StopJoinsEveryReaderThread) {
  const std::string sock = "/tmp/rdws_gw_integ_271.sock";
  const std::size_t before = threadCount();
  {
    ServiceGateway gw(19221, sock);
    ASSERT_TRUE(gw.start());
    ASSERT_TRUE(waitForSocket(sock));

    constexpr int kClients = 6;
    std::vector<int> clients;
    for (int i = 0; i < kClients; ++i) {
      clients.push_back(connectRaw(sock));
      ASSERT_GE(clients.back(), 0);
    }
    // One of them identifies itself, so its reader is past a message when stop() comes
    rapidjson::Document identify;
    identify.SetObject();
    auto& alloc = identify.GetAllocator();
    identify.AddMember("type", "IDENTIFY", alloc);
    identify.AddMember("identity", makeIdentity("integ_stop_001", {"stop"}).toJsonValue(alloc),
                       alloc);
    const std::string frame = json::docToString(identify) + "\n";
    ASSERT_EQ(::send(clients[0], frame.data(), frame.size(), MSG_NOSIGNAL),
              static_cast<ssize_t>(frame.size()));
    ASSERT_TRUE(waitForRegistration(gw));
    ASSERT_TRUE(waitUntil([&gw] { return gw.getActiveConnectionCount() == kClients; }));
    EXPECT_EQ(gw.getReaderThreadCount(), static_cast<std::size_t>(kClients));
    EXPECT_GE(threadCount(), before + kClients);

    gw.stop();
    EXPECT_EQ(gw.getReaderThreadCount(), 0U);
    EXPECT_TRUE(threadCountSettlesAt(before))
        << "a thread of the gateway outlived stop(): " << threadCount() << " vs " << before;
    for (const int fd : clients) {
      ::close(fd);
    }
  }
  EXPECT_TRUE(threadCountSettlesAt(before)) << threadCount() << " vs " << before;
}

// A connection that ends by itself: its reader is joined on a later connection, not left behind
TEST(GatewayShutdown, EndedReadersAreJoined) {
  const std::string sock = "/tmp/rdws_gw_integ_271b.sock";
  ServiceGateway gw(19222, sock);
  ASSERT_TRUE(gw.start());
  ASSERT_TRUE(waitForSocket(sock));
  const std::size_t running = threadCount();

  for (int i = 0; i < 20; ++i) {
    const int fd = connectRaw(sock);
    ASSERT_GE(fd, 0);
    ASSERT_TRUE(waitUntil([&gw] { return gw.getActiveConnectionCount() == 1; }));
    ::close(fd);
    ASSERT_TRUE(waitUntil([&gw] { return gw.getActiveConnectionCount() == 0; }));
  }
  // At most the last ended reader is still unjoined (no connection after it)
  EXPECT_LE(gw.getReaderThreadCount(), 1U);
  EXPECT_TRUE(waitUntil([running] { return threadCount() <= running + 1; }))
      << threadCount() << " vs " << running;
  gw.stop();
}

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include "../../shared/utils/metrics.h"
#include "../Config/GatewayConfig.h"
#include "EventBus.h"
#include "EventRouter.h"
#include "ServiceRegistry.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <list>
#include <memory>
#include <mutex>
#include <rapidjson/document.h>
#include <string>
#include <thread>

namespace servicegateway {

enum class RequestState : std::uint8_t { QUEUED, IN_FLIGHT, COMPLETED, FAILED, TIMED_OUT };

// The writes to one connection: several threads send to the same fd (HTTP workers, the reader's
// PONG/ACK, responses to an INVOKE), one whole frame at a time, and none after it was closed
struct ConnectionWriter {
  std::mutex mutex;
  bool closed = false;
};

struct ClientConnection {
  int socketFd;
  std::string address;
  std::string connectionType; // "tcp" or "unix"
  std::string serviceId;      // Empty until identified
  bool identified = false;
  std::chrono::time_point<std::chrono::steady_clock> connectedAt = std::chrono::steady_clock::now();
  std::shared_ptr<ConnectionWriter> writer = std::make_shared<ConnectionWriter>();
};

struct PendingRequest {
  std::string requestId;
  std::string targetServiceId;
  std::string capability;
  std::string requestPayload;
  std::string responsePayload;
  std::string errorMessage;
  RequestState state = RequestState::QUEUED;
  int statusCode = 202;
  std::chrono::milliseconds timeout = std::chrono::milliseconds(30000);
  std::chrono::time_point<std::chrono::steady_clock> createdAt = std::chrono::steady_clock::now();
  std::chrono::time_point<std::chrono::steady_clock> updatedAt = createdAt;

  // fd of the service that originated this request via the client-side INVOKE
  // protocol (ServiceClient::invoke), so the response can be routed back to it
  // instead of (or in addition to) an HTTP-side waitForResponse() caller. -1 when
  // the request was originated by the gateway itself (e.g. sendRequest() for HTTP).
  int originatorFd = -1;

  // fd of the connection the request was sent to: only a RESPONSE from it completes the request
  // (request ids are sequential, so any other connection could guess one). Set before sending.
  int targetFd = -1;

  // Nobody will ever collect the response (sendFireAndForget(): the persistence bridges), so
  // the slot is reclaimed as soon as it arrives. Any other request stays until
  // waitForResponse() collects it, even when the service answers before the waiter registers
  // (that used to be taken for fire-and-forget and lost, giving a 404).
  bool fireAndForget = false;
};

using MessageHandler =
    std::function<void(const std::string& serviceId, const rapidjson::Document& message)>;

class ServiceGateway {
private:
  // Configuration
  int tcpPort = 8080;
  std::string unixSocketPath = "/tmp/service_gateway.sock";

  // Core components
  ServiceRegistry registry;

  // Network threads
  std::thread tcpListener;
  std::thread unixListener;
  std::atomic<bool> running{false};
  // When start() ran: /health reports the time since it. steady_clock's own epoch is the host's
  // boot on Linux, so it can't be sent as is
  std::atomic<std::chrono::steady_clock::time_point> startedAt{};
  std::atomic<int> tcpServerFd{-1}; // closed in stop() to unblock accept()
  std::atomic<int> unixServerFd{-1};

  // Connection management
  std::map<int, ClientConnection> activeConnections;
  mutable std::mutex connectionsMutex;

  // One reader thread per connection, joined by stop() (it uses `this` until it returns): none
  // outlives the gateway. `done` is set as it returns, so a new connection joins the ended ones.
  struct ReaderThread {
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
  };
  std::list<ReaderThread> readers_;
  mutable std::mutex readersMutex_;
  void joinFinishedReaders();

  // Request management
  std::map<std::string, PendingRequest> pendingRequests;
  mutable std::mutex requestsMutex;
  std::atomic<uint64_t> requestIdCounter{0};
  std::map<std::string, std::shared_ptr<std::condition_variable>> responseWaiters_;

  // Message handlers
  std::map<std::string, MessageHandler> messageHandlers;

  // Health check thread
  std::thread healthCheckThread;

  // Periodic metrics snapshot thread (publishes metrics.snapshot to EventBus)
  std::thread metricsSnapshotThread_;

  // Per-capability metrics
  rdws::metrics::MetricsTracker metrics_;

  // Dynamic routing rules
  EventRouter router_;

  // Internal pub/sub bus
  EventBus bus_;

  // Runtime configuration
  GatewayConfig config_;

public:
  explicit ServiceGateway(int port = 8080, std::string unixSocket = "/tmp/service_gateway.sock",
                          std::string routesFile = "", std::string configFile = "");
  ServiceGateway() = delete;
  ~ServiceGateway();

  // Lifecycle management
  bool start();
  void stop();
  bool isRunning() const {
    return running.load();
  }

  // Network listeners
  void startTcpListener();
  void startUnixListener();
  void startHealthChecker();

  // Connection management
  void handleNewConnection(int clientFd, const std::string& address, const std::string& type);
  void handleClientMessage(int clientFd, const std::string& message);
  void closeConnection(int clientFd);

  // Protocol handlers
  bool handleIdentifyMessage(int clientFd, const rapidjson::Document& message);
  bool handlePingMessage(int clientFd, const rapidjson::Document& message);
  bool handleResponseMessage(int clientFd, const rapidjson::Document& message);
  bool handleInvokeMessage(int clientFd, const rapidjson::Document& message);

  // Request routing
  // The caller collects the response with waitForResponse(). Empty when the request wasn't sent:
  // `refusal`, when given, then says why (no service, or the capability's maxConcurrentRequests).
  std::string sendRequest(const std::string& capability, const rapidjson::Document& requestData,
                          LoadBalancingStrategy strategy = LoadBalancingStrategy::LEAST_LOADED,
                          std::string* refusal = nullptr);
  // Nobody waits for the response; its slot is reclaimed on arrival.
  std::string sendFireAndForget(const std::string& capability,
                                const rapidjson::Document& requestData,
                                LoadBalancingStrategy strategy = LoadBalancingStrategy::ROUND_ROBIN);
  // fd of the identified connection of `serviceId`, -1 when it isn't connected
  int connectedFd(const std::string& serviceId);
  rapidjson::Document getRequestStatus(const std::string& requestId) const;
  PendingRequest
  waitForResponse(const std::string& requestId,
                  std::chrono::milliseconds timeout = std::chrono::milliseconds(30000));

  // Monitoring and management
  rapidjson::Document getGatewayStatus() const;
  rapidjson::Document getConnectionStatus() const;
  rapidjson::Document getMetrics() const;
  rapidjson::Document getHealth() const;
  void recordMetric(const std::string& capability, double latencyMs, bool success,
                    bool timedOut = false);
  size_t getActiveConnectionCount() const;
  size_t getTrackedRequestCount() const;
  // Reader threads not joined yet (a finished one is joined at the next connection, or by stop())
  size_t getReaderThreadCount() const;

  // Message handlers registration
  void setMessageHandler(const std::string& messageType, MessageHandler handler);

  // Registry access
  ServiceRegistry& getRegistry() {
    return registry;
  }

  // EventRouter access
  EventRouter& getEventRouter() {
    return router_;
  }

  // EventBus access
  EventBus& getBus() {
    return bus_;
  }

  // GatewayConfig access
  GatewayConfig& getConfig() {
    return config_;
  }
  const GatewayConfig& getConfig() const {
    return config_;
  }

  const ServiceRegistry& getRegistry() const {
    return registry;
  }

private:
  std::string dispatchRequest(const std::string& capability, const rapidjson::Document& requestData,
                              LoadBalancingStrategy strategy, bool fireAndForget,
                              std::string* refusal);
  // With requestsMutex held: false (and `refusal` set) when a capability with a
  // maxConcurrentRequests already has that many requests queued or in flight. Checked where the
  // request is added, under the same lock, so two can't both take the last slot.
  bool admitLocked(const std::string& capability, std::string& refusal) const;

  // Helper methods
  // One frame to a connection, whole, after the frames other threads are sending to it; false when
  // the connection is closed or gone
  bool sendMessage(int socketFd, const std::string& message);
  static std::string requestStateToString(RequestState state);
  std::string generateRequestId();

  void cleanupExpiredRequests();
  void performHealthCheck();

  // Socket helpers
  static int createTcpSocket();
  static int createUnixSocket();
  void setSocketNonBlocking(int socketFd);
};

// Compatibility alias for phase-in rename Broker -> Gateway.
using ServiceBroker = ServiceGateway;

} // namespace servicegateway

// Namespace-level compatibility alias for phase-in rename Broker -> Gateway.
namespace servicebroker = servicegateway;

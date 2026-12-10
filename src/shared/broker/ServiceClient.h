// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ServiceIdentity.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <rapidjson/document.h>
#include <string>
#include <thread>
#include <vector>

namespace servicegateway {

using RequestHandler = std::function<rapidjson::Document(const rapidjson::Document& request)>;

// Runs `handler` one request at a time, for a service whose requests share one database
// connection: libpqxx takes one transaction at a time on it, and holding the lock for the whole
// request keeps two requests from interleaving inside a transaction. The mutex belongs to the
// service, not to the client: a reconnect makes a new client while the old one's workers may
// still be running.
[[nodiscard]] RequestHandler serialized(std::mutex& mutex, RequestHandler handler);

// Result of a synchronous cross-service call made via ServiceClient::invoke().
struct InvokeResult {
  bool success = false;
  int statusCode = 0;
  std::string responsePayload; // raw JSON of the "data" field on success
  std::string errorMessage;    // set when success is false
};

class ServiceClient {
private:
  ServiceIdentity identity;
  std::string gatewayAddress; // "tcp://localhost:8080" or "unix:///tmp/service_gateway.sock"
  // Written by connect()/disconnect() on the client's run() thread, read from
  // invoke()/sendMessage() by arbitrary caller threads — must be atomic so a
  // reconnect's new fd is visible to infrequent callers (e.g. a credential
  // fetch invoked every ~30min from a separate thread).
  std::atomic<int> socketFd{-1};

  std::atomic<bool> connected{false};
  std::atomic<bool> registered{false};
  std::atomic<bool> stopRequested{false};

  // Half-open connection detection: a gateway that hangs, or a network that drops without
  // closing the connection, leaves recv() blocked forever, and PINGs still "succeed" into the
  // kernel buffer. Any inbound message (PONG, REQUEST, INVOKE_RESPONSE, ACK) proves the
  // connection alive; pingLoop drops the connection after deadAfter_ of silence, and run()
  // reconnects. Set by connect() and messageLoop(), read by pingLoop().
  std::atomic<std::chrono::steady_clock::time_point> lastHeard_{};
  std::chrono::milliseconds pingInterval_{std::chrono::seconds(30)};
  std::chrono::milliseconds deadAfter_{std::chrono::seconds(75)}; // two lost PONGs + margin

  std::thread messageThread;
  std::thread pingThread;

  RequestHandler requestHandler;

  // Written by the request workers, read by the ping loop and the message loop. The message loop
  // is the only one that adds to currentLoad_, so its check against the cap can't be raced.
  std::atomic<uint32_t> currentLoad_{0};
  std::atomic<uint32_t> totalRequests_{0};
  std::atomic<uint32_t> errorCount_{0};

  // Serializes writes to socketFd — handleRequest() now dispatches the handler onto
  // its own thread (see below), so responses/invokes can be sent concurrently with
  // each other and with the message loop's own writes.
  mutable std::mutex sendMutex_;

  // Guards shutdown()/close() of socketFd against each other, never held across a blocking call:
  // disconnect() can come from any thread (stop(), the ping loop) while closeSocket() runs on the
  // run() thread, and a shutdown() on an fd already closed could hit a socket that reused its
  // number. Lock order: sendMutex_ before fdMutex_.
  std::mutex fdMutex_;

  // Threads spawned by handleRequest() to run the request handler off the message
  // loop (see handleRequest for why). `done` flips to true right before the worker
  // returns, so finished entries can be reaped (joined + erased) without blocking.
  struct RequestWorker {
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> done;
  };
  std::vector<RequestWorker> requestThreads_;
  std::mutex requestThreadsMutex_;

  // Pending outbound invoke() calls awaiting an INVOKE_RESPONSE, keyed by requestId.
  struct PendingInvoke {
    bool done = false;
    InvokeResult result;
  };
  std::atomic<uint64_t> invokeCounter{0};
  std::map<std::string, std::shared_ptr<PendingInvoke>> pendingInvokes;
  std::mutex invokeMutex;
  std::condition_variable invokeCv;

public:
  explicit ServiceClient(ServiceIdentity serviceIdentity,
                         std::string address = "unix:///tmp/service_gateway.sock");
  ~ServiceClient();

  // Connection management
  bool connect();
  // Drops the connection: shutdown() wakes the message loop's recv() and any blocked send(). The
  // fd is closed later by the run() thread, once the message loop has returned (closeSocket()):
  // closing it here, from another thread, could let the loop read from a socket that took the
  // closed fd's number.
  void disconnect();
  [[nodiscard]] bool isConnected() const {
    return connected.load();
  }
  [[nodiscard]] bool isRegistered() const {
    return registered.load();
  }

  // Service registration
  [[nodiscard]] bool registerService() const;

  // Request handling. At most identity.maxConcurrent requests run at once (0: no cap); one over
  // that is answered 503 at once, not queued, so a slow service fails fast instead of holding
  // the gateway's threads.
  void setRequestHandler(const RequestHandler& handler);

  [[nodiscard]] uint32_t currentLoad() const {
    return currentLoad_.load();
  }
  [[nodiscard]] uint32_t totalRequests() const {
    return totalRequests_.load();
  }
  [[nodiscard]] uint32_t errorCount() const {
    return errorCount_.load();
  }

  // PING period and how long a silent broker is tolerated before reconnecting (defaults
  // 30 s / 75 s). Call before run(); tests use short values.
  void setHeartbeat(std::chrono::milliseconds pingInterval, std::chrono::milliseconds deadAfter);

  // Communication
  [[nodiscard]] bool sendPing() const;
  [[nodiscard]] bool sendPing(const rapidjson::Document& stats) const;
  [[nodiscard]] bool sendResponse(const std::string& requestId,
                                  const rapidjson::Document& response) const;

  // Synchronous call to another service's capability, routed through the gateway
  // (ServiceGateway::handleInvokeMessage) — hides requestId generation, correlation
  // and timeout from the caller. Blocks the calling thread until the response
  // arrives or the timeout elapses.
  [[nodiscard]] InvokeResult invoke(const std::string& capability, const rapidjson::Document& data,
                                    std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

  // Main event loop. Reconnects with backoff on connection loss; keeps retrying
  // until stop() is called.
  void run();
  void stop();

private:
  // Socket management
  [[nodiscard]] int createConnection() const;
  // Closes socketFd. Only when no message loop runs on it: on the run() thread after joining it,
  // before a new connection, or in the destructor.
  void closeSocket();
  [[nodiscard]] bool sendMessage(const rapidjson::Document& message) const;
  void messageLoop();
  void pingLoop();
  void markHeard();
  [[nodiscard]] std::chrono::milliseconds sinceHeard() const;
  // Blocks in small increments (so stop() can interrupt promptly) for `backoff`,
  // then doubles it up to a cap. Returns the next backoff to use.
  std::chrono::milliseconds waitBeforeReconnect(std::chrono::milliseconds backoff) const;

  // Message handlers
  void handleMessage(const std::string& message);
  void handleRequest(const rapidjson::Document& message);
  void handleInvokeResponse(const rapidjson::Document& message);
  static void handlePong(const rapidjson::Document& message);
  void joinRequestThreads();
};

} // namespace servicegateway

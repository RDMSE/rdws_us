// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

// ServiceClient under a stream of short requests: each runs on a thread of its own, and the
// client reaps the finished ones while others are finishing. Reaping one that wasn't joined
// aborts the process; not reaping leaves every thread's stack mapped.

#include "broker/ServiceClient.h"

#include <gtest/gtest.h>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

using servicegateway::ServiceClient;
using servicegateway::ServiceIdentity;

namespace {

constexpr int kRequests = 20000;
constexpr int kBatch = 50;

// The process's virtual size: a finished thread that was never joined still holds its stack
std::uint64_t virtualBytes() {
  std::uint64_t pages = 0;
  std::ifstream("/proc/self/statm") >> pages;
  return pages * static_cast<std::uint64_t>(::sysconf(_SC_PAGESIZE));
}

// The broker's end of one connection, read and written by the test itself
class BrokerEnd {
public:
  explicit BrokerEnd(const std::string& path) : path_(path) {
    ::unlink(path_.c_str());
    listenFd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path_.c_str(), sizeof(addr.sun_path) - 1);
    if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(listenFd_, 1) != 0) {
      ADD_FAILURE() << "fake broker could not listen on " << path_;
    }
    // A client that never comes or stops answering fails the test instead of hanging it
    setReceiveTimeout(listenFd_);
  }
  ~BrokerEnd() {
    ::close(fd_);
    ::close(listenFd_);
    ::unlink(path_.c_str());
  }
  BrokerEnd(const BrokerEnd&) = delete;
  BrokerEnd& operator=(const BrokerEnd&) = delete;

  bool accept() {
    fd_ = ::accept(listenFd_, nullptr, nullptr);
    if (fd_ >= 0) {
      setReceiveTimeout(fd_);
    }
    return fd_ >= 0;
  }

  bool send(const std::string& messages) const {
    return ::send(fd_, messages.data(), messages.size(), MSG_NOSIGNAL) ==
           static_cast<ssize_t>(messages.size());
  }

  // Reads until `count` more messages of this type came; false when the client goes quiet
  bool receive(const std::string& type, int count) {
    char buffer[65536];
    while (true) {
      std::string::size_type pos;
      while (count > 0 && (pos = pending_.find('\n')) != std::string::npos) {
        if (pending_.substr(0, pos).find("\"" + type + "\"") != std::string::npos) {
          --count;
        }
        pending_.erase(0, pos + 1);
      }
      if (count == 0) {
        return true;
      }
      const ssize_t n = ::recv(fd_, buffer, sizeof(buffer), 0);
      if (n <= 0) {
        return false;
      }
      pending_.append(buffer, static_cast<size_t>(n));
    }
  }

private:
  static void setReceiveTimeout(int fd) {
    const timeval limit{.tv_sec = 5, .tv_usec = 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
  }

  std::string path_;
  std::string pending_;
  int listenFd_ = -1;
  int fd_ = -1;
};

} // namespace

TEST(ServiceClientRequests, ManyShortRequestsAreAllAnsweredAndTheirThreadsReaped) {
  const auto path = "/tmp/rdws_requests_" + std::to_string(::getpid()) + ".sock";
  BrokerEnd broker(path);

  ServiceIdentity id;
  id.serviceName = "requests_test";
  id.serviceId = "requests_test";
  id.capabilities = {"requests.test"};
  id.maxConcurrent = 0; // no cap: none may be refused
  ServiceClient client(id, "unix://" + path);
  client.setRequestHandler([](const rapidjson::Document&) {
    rapidjson::Document answer;
    answer.SetObject();
    return answer;
  });
  std::thread runner([&client] { client.run(); });

  bool ok = broker.accept() && broker.receive("IDENTIFY", 1) &&
            broker.send(R"({"type":"ACKNOWLEDGED","serviceId":"requests_test","status":"registered"})"
                        "\n");
  EXPECT_TRUE(ok) << "the client did not register";

  std::uint64_t before = 0;
  for (int sent = 0; ok && sent < kRequests; sent += kBatch) {
    std::string batch;
    for (int i = 0; i < kBatch; ++i) {
      batch += R"({"type":"REQUEST","requestId":"r)" + std::to_string(sent + i) +
               R"(","data":{"capability":"requests.test"}})"
               "\n";
    }
    ok = broker.send(batch) && broker.receive("RESPONSE", kBatch);
    EXPECT_TRUE(ok) << "no answer after " << sent << " requests";
    if (sent == kRequests / 2) {
      before = virtualBytes(); // by now the allocator and the stack cache have settled
    }
  }
  const auto after = virtualBytes();

  client.stop();
  runner.join();
  // The second half would add thousands of stacks (tens of GB) if they weren't reaped
  EXPECT_LT(after, before + (std::uint64_t{4} << 30));
}

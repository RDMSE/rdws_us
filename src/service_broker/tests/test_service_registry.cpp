// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

// ServiceRegistry: the paths that call another public method while holding the registry's lock, and
// what its lookups hand out once the lock is released.

#include "Services/ServiceRegistry.h"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <thread>

using namespace servicegateway;
using namespace std::chrono_literals;

namespace {

ServiceIdentity service(const std::string& id, const std::string& capability) {
  ServiceIdentity s;
  s.serviceId = id;
  s.serviceName = "test_service";
  s.machineName = "local";
  s.environment = "test";
  s.capabilities = {capability};
  return s;
}

// Runs `work` in a thread of its own; false when it hasn't finished in time. A thread stuck on the
// lock can't be stopped: it is left behind with the registry, which is never freed then.
bool finishesWithin(std::chrono::milliseconds limit, std::function<void()> work) {
  auto done = std::make_shared<std::promise<void>>();
  auto finished = done->get_future();
  std::thread([done, work = std::move(work)] {
    work();
    done->set_value();
  }).detach();
  return finished.wait_for(limit) == std::future_status::ready;
}

} // namespace

TEST(ServiceRegistry, RegisterTheSameIdAgain_Updates) {
  auto* registry = new ServiceRegistry(); // leaked if the call hangs
  ASSERT_TRUE(registry->registerService(service("svc_1", "old.capability")));

  bool updated = false;
  ASSERT_TRUE(finishesWithin(2s, [&] {
    updated = registry->registerService(service("svc_1", "new.capability"));
  })) << "registerService hung on an id already registered";

  EXPECT_TRUE(updated);
  EXPECT_EQ(registry->getServiceCount(), 1u);
  EXPECT_TRUE(registry->findServicesByCapability("old.capability").empty());
  EXPECT_EQ(registry->findServicesByCapability("new.capability"),
            std::vector<std::string>{"svc_1"});
  delete registry;
}

TEST(ServiceRegistry, RemoveUnhealthy_RemovesOnlyTheExpired) {
  auto* registry = new ServiceRegistry(); // leaked if the call hangs
  auto expired = service("svc_old", "some.capability");
  expired.lastPing = std::chrono::steady_clock::now() - 2min;
  ASSERT_TRUE(registry->registerService(expired));
  ASSERT_TRUE(registry->registerService(service("svc_new", "some.capability")));

  ASSERT_TRUE(finishesWithin(2s, [&] { registry->removeUnhealthyServices(60s); }))
      << "removeUnhealthyServices hung on an expired service";

  EXPECT_EQ(registry->getAllServiceIds(), std::vector<std::string>{"svc_new"});
  EXPECT_EQ(registry->findServicesByCapability("some.capability"),
            std::vector<std::string>{"svc_new"});
  delete registry;
}

// The lookup hands out a copy: still whole after the service has left the registry
TEST(ServiceRegistry, FindById_ReturnsACopyThatOutlivesTheService) {
  ServiceRegistry registry;
  ASSERT_TRUE(registry.registerService(service("svc_1", "some.capability")));

  const auto found = registry.findServiceById("svc_1");
  ASSERT_TRUE(found.has_value());
  ASSERT_TRUE(registry.unregisterService("svc_1"));
  ASSERT_TRUE(registry.registerService(service("svc_2", "other.capability")));

  EXPECT_EQ(found->serviceId, "svc_1");
  EXPECT_EQ(found->capabilities, std::vector<std::string>{"some.capability"});
  EXPECT_FALSE(registry.findServiceById("svc_1").has_value());
}

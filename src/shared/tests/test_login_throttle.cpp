// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "services/auth_service/LoginThrottle.h"

#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <string>
#include <thread>
#include <vector>

using rdws::auth::LoginThrottle;
using namespace std::chrono_literals;

namespace {

const LoginThrottle::Clock::time_point kStart{};

// Fails `times` logins in a row; returns whether the last one blocked the username.
bool fail(LoginThrottle& throttle, const std::string& username, int times,
          LoginThrottle::Clock::time_point now = kStart) {
  bool blocked = false;
  for (int i = 0; i < times; ++i) {
    EXPECT_FALSE(throttle.begin(username, now).has_value()) << "attempt " << i + 1;
    blocked = throttle.onFailure(username, now);
  }
  return blocked;
}

} // namespace

TEST(LoginThrottle, BlocksAfterFiveConsecutiveFailures) {
  LoginThrottle throttle;
  EXPECT_FALSE(fail(throttle, "ana", 4));
  EXPECT_TRUE(fail(throttle, "ana", 1));
  EXPECT_EQ(throttle.begin("ana", kStart), 60s);
  EXPECT_EQ(throttle.begin("ana", kStart + 59500ms), 1s);
}

TEST(LoginThrottle, AllowsAFreshSetOfAttemptsWhenTheBlockExpires) {
  LoginThrottle throttle;
  fail(throttle, "ana", 5);
  EXPECT_FALSE(fail(throttle, "ana", 4, kStart + 60s));
  EXPECT_TRUE(fail(throttle, "ana", 1, kStart + 60s));
}

TEST(LoginThrottle, RefusedAttemptsDoNotExtendTheBlock) {
  LoginThrottle throttle;
  fail(throttle, "ana", 5);
  EXPECT_TRUE(throttle.begin("ana", kStart + 30s).has_value());
  EXPECT_FALSE(throttle.begin("ana", kStart + 60s).has_value());
}

TEST(LoginThrottle, SuccessResetsTheCount) {
  LoginThrottle throttle;
  fail(throttle, "ana", 4);
  ASSERT_FALSE(throttle.begin("ana", kStart).has_value());
  throttle.onSuccess("ana");
  EXPECT_EQ(throttle.size(), 0U);
  EXPECT_FALSE(fail(throttle, "ana", 4));
}

TEST(LoginThrottle, ABlockDoesNotAffectOtherUsernames) {
  LoginThrottle throttle;
  fail(throttle, "ana", 5);
  EXPECT_FALSE(throttle.begin("bia", kStart).has_value());
}

TEST(LoginThrottle, AnErrorDoesNotCountAsAFailure) {
  LoginThrottle throttle;
  for (int i = 0; i < 10; ++i) {
    ASSERT_FALSE(throttle.begin("ana", kStart).has_value());
    throttle.onError("ana");
  }
  EXPECT_EQ(throttle.size(), 0U);
}

TEST(LoginThrottle, ParallelAttemptsCannotPassTheLimit) {
  LoginThrottle throttle;
  std::atomic<int> allowed{0};
  std::vector<std::thread> threads;
  threads.reserve(20);
  for (int i = 0; i < 20; ++i) {
    threads.emplace_back([&] {
      if (!throttle.begin("ana", kStart)) {
        ++allowed;
      }
    });
  }
  for (auto& thread : threads) {
    thread.join();
  }
  EXPECT_EQ(allowed, 5);
}

TEST(LoginThrottle, AFloodOfUsernamesStaysBoundedAndKeepsTheBlock) {
  LoginThrottle throttle({.maxFailures = 5, .blockFor = 60s, .maxEntries = 10});
  fail(throttle, "ana", 5);
  for (int i = 0; i < 100; ++i) {
    fail(throttle, "made-up-" + std::to_string(i), 1, kStart + 1s);
  }
  EXPECT_EQ(throttle.size(), 10U);
  EXPECT_TRUE(throttle.begin("ana", kStart + 1s).has_value());
}

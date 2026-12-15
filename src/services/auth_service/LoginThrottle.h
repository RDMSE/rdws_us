// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include <chrono>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace rdws::auth {

// Limits password guessing: after maxFailures consecutive failures, a username is refused for
// blockFor, whatever the password. Kept in memory, so a restart clears it. Thread safe.
//
// Every allowed attempt must end in exactly one of onSuccess, onFailure or onError. Attempts still
// running count against the limit: otherwise a burst of parallel requests would all be let
// through before the first failure is recorded.
class LoginThrottle {
public:
  using Clock = std::chrono::steady_clock;

  struct Limits {
    int maxFailures = 5;
    std::chrono::seconds blockFor{60};
    std::size_t maxEntries = 10000;
  };

  LoginThrottle() = default;
  explicit LoginThrottle(const Limits& limits) : limits_(limits) {}

  // nullopt: go ahead and check the password. Otherwise, refuse: how long until the next try.
  [[nodiscard]] std::optional<std::chrono::seconds> begin(const std::string& username,
                                                          Clock::time_point now = Clock::now()) {
    const std::scoped_lock lock(mutex_);
    const std::string key = keyOf(username);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
      if (entries_.size() >= limits_.maxEntries && !evictOne(now)) {
        return std::chrono::seconds(1);
      }
      it = entries_.emplace(key, Entry{}).first;
    }

    Entry& entry = it->second;
    if (entry.blockedUntil) {
      if (now < *entry.blockedUntil) {
        return std::chrono::ceil<std::chrono::seconds>(*entry.blockedUntil - now);
      }
      entry.blockedUntil.reset();
      entry.failures = 0;
    }
    if (entry.failures + entry.running >= limits_.maxFailures) {
      return std::chrono::seconds(1);
    }
    ++entry.running;
    entry.lastUsed = now;
    return std::nullopt;
  }

  void onSuccess(const std::string& username) {
    const std::scoped_lock lock(mutex_);
    if (const auto it = entries_.find(keyOf(username)); it != entries_.end()) {
      it->second.failures = 0;
      finish(it);
    }
  }

  // True when this failure blocked the username.
  [[nodiscard]] bool onFailure(const std::string& username, Clock::time_point now = Clock::now()) {
    const std::scoped_lock lock(mutex_);
    const auto it = entries_.find(keyOf(username));
    if (it == entries_.end()) {
      return false;
    }
    Entry& entry = it->second;
    ++entry.failures;
    finish(it);
    if (entry.failures < limits_.maxFailures || entry.blockedUntil) {
      return false;
    }
    entry.blockedUntil = now + limits_.blockFor;
    return true;
  }

  // The password was never checked (e.g. the database is down): doesn't count.
  void onError(const std::string& username) {
    const std::scoped_lock lock(mutex_);
    if (const auto it = entries_.find(keyOf(username)); it != entries_.end()) {
      finish(it);
    }
  }

  [[nodiscard]] std::size_t size() const {
    const std::scoped_lock lock(mutex_);
    return entries_.size();
  }

private:
  struct Entry {
    int failures = 0;
    int running = 0;
    std::optional<Clock::time_point> blockedUntil;
    Clock::time_point lastUsed;
  };
  using Entries = std::unordered_map<std::string, Entry>;

  // users.username holds 255 characters: a longer name can't exist, so cutting it only bounds the
  // memory an entry takes.
  static std::string keyOf(const std::string& username) {
    constexpr std::size_t kMaxKeyBytes = 1024;
    return username.substr(0, kMaxKeyBytes);
  }

  // Ends a running attempt, and drops an entry with nothing left to remember.
  void finish(Entries::iterator it) {
    --it->second.running;
    if (it->second.running == 0 && it->second.failures == 0) {
      entries_.erase(it);
    }
  }

  // Makes room by dropping the least recently used entry. Running attempts and active blocks stay:
  // otherwise a flood of made-up usernames would lift a block.
  bool evictOne(Clock::time_point now) {
    auto victim = entries_.end();
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
      const Entry& entry = it->second;
      if (entry.running > 0 || (entry.blockedUntil && now < *entry.blockedUntil)) {
        continue;
      }
      if (victim == entries_.end() || entry.lastUsed < victim->second.lastUsed) {
        victim = it;
      }
    }
    if (victim == entries_.end()) {
      return false;
    }
    entries_.erase(victim);
    return true;
  }

  Limits limits_{};
  mutable std::mutex mutex_;
  Entries entries_;
};

} // namespace rdws::auth

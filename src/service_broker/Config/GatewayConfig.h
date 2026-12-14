// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include "../Services/ServiceRegistry.h" // LoadBalancingStrategy

#include <chrono>
#include <mutex>
#include <optional>
#include <rapidjson/document.h>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace servicegateway {

// ─── Per-capability configuration ────────────────────────────────────────────

struct CapabilityConfig {
  /// Maximum time to wait for a service response.  0 = use global default.
  std::chrono::milliseconds timeoutMs{0};
  /// Load balancing strategy.  Set to std::nullopt to use global default.
  std::optional<LoadBalancingStrategy> loadBalancing;
  /// Maximum simultaneous in-flight requests for this capability.
  /// 0 = unlimited.
  int maxConcurrentRequests{0};
};

// ─── GatewayConfig ────────────────────────────────────────────────────────────

/// Thread-safe, dynamically updatable gateway configuration.
///
/// Supports:
///   - Global defaults for timeout and load balancing strategy.
///   - Per-capability overrides (timeout, LB, concurrency limit).
///   - Named feature flags (bool).
///   - Optional JSON file persistence (load on startup, save on change).
///
/// JSON file format:
/// @code
/// {
///   "defaults": {
///     "timeoutMs": 30000,
///     "loadBalancing": "least_loaded",
///     "maxConcurrentRequests": 0
///   },
///   "capabilities": {
///     "heavy-job": { "timeoutMs": 120000, "loadBalancing": "least_loaded" },
///     "greeting":  { "timeoutMs": 5000,   "loadBalancing": "round_robin" }
///   },
///   "features": {
///     "metrics_collection": true,
///     "request_logging":    true,
///     "rate_limiting":      false
///   }
/// }
/// @endcode
class GatewayConfig {
public:
  /// Construct with optional path for persistence.
  explicit GatewayConfig(std::string persistPath = "");

  // ── Factory ────────────────────────────────────────────────────────────
  /// Load from a JSON file.  Returns default config on any error (logs warning).
  static GatewayConfig fromFile(const std::string& path);

  // ── Lookup ─────────────────────────────────────────────────────────────
  /// Resolved config for a capability, merging per-cap overrides with defaults.
  [[nodiscard]] CapabilityConfig forCapability(const std::string& capability) const;

  /// Effective timeout for a capability (never zero — falls back to global default).
  [[nodiscard]] std::chrono::milliseconds timeoutFor(const std::string& capability) const;

  /// Effective load balancing strategy for a capability.
  [[nodiscard]] LoadBalancingStrategy lbStrategyFor(const std::string& capability) const;

  // ── Changes ────────────────────────────────────────────────────────────
  // Each change is saved to the persistence file right away (when there is one). If the save
  // fails, the change is undone and the call returns false, so memory and file never disagree.

  // ── Global defaults ────────────────────────────────────────────────────
  [[nodiscard]] CapabilityConfig defaults() const;
  [[nodiscard]] bool setDefaults(const CapabilityConfig& cfg);

  // ── Per-capability overrides ───────────────────────────────────────────
  /// The override as stored, without the defaults merged in (nullopt when there is none).
  [[nodiscard]] std::optional<CapabilityConfig> capabilityOverride(const std::string& capability) const;
  [[nodiscard]] bool setCapabilityConfig(const std::string& capability, const CapabilityConfig& cfg);
  [[nodiscard]] bool removeCapabilityConfig(const std::string& capability);

  // ── Feature flags ──────────────────────────────────────────────────────
  [[nodiscard]] bool isEnabled(const std::string& feature, bool defaultValue = true) const;
  [[nodiscard]] bool setFeature(const std::string& feature, bool enabled);

  // ── Serialisation ──────────────────────────────────────────────────────
  [[nodiscard]] rapidjson::Document toJson() const;
  void loadFromJson(const rapidjson::Document& doc);

  // ── Persistence ────────────────────────────────────────────────────────
  /// Writes the whole config to a temporary file next to the persistence file and renames it
  /// over it, so a crash halfway never leaves a truncated file. True without a persistence path.
  [[nodiscard]] bool save() const;
  [[nodiscard]] bool hasPersistPath() const {
    return !persistPath_.empty();
  }

  // ── String ↔ enum helpers (public for use in HTTP handlers + tests) ────
  static std::string lbStrategyToString(LoadBalancingStrategy s);
  static LoadBalancingStrategy lbStrategyFromString(const std::string& s);

private:
  // Applies change() under the lock, then saves; restores the previous state if the save fails.
  // changeMutex_ keeps the changes in line, so a rollback never undoes someone else's change.
  template <typename Change> bool changeAndSave(Change change);

  // unique_ptr keeps the mutexes heap-allocated so GatewayConfig is movable.
  mutable std::unique_ptr<std::shared_mutex> mutex_ = std::make_unique<std::shared_mutex>();
  std::unique_ptr<std::mutex> changeMutex_ = std::make_unique<std::mutex>();
  CapabilityConfig defaults_;
  std::unordered_map<std::string, CapabilityConfig> capabilities_;
  std::unordered_map<std::string, bool> features_;
  std::string persistPath_;
};

} // namespace servicegateway

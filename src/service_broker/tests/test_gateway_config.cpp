// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "../Config/GatewayConfig.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <gtest/gtest.h>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include "../utils/json_helper.h"

namespace servicegateway {

using namespace std::chrono_literals;

// ─── Helpers ──────────────────────────────────────────────────────────────────

static std::string docToString(const rapidjson::Document& doc) {
  return rdws::utils::json::docToString(doc);
}

static std::string tmpPath() {
  return (std::filesystem::temp_directory_path() / "rdws_test_config.json").string();
}

// ─── Default construction ─────────────────────────────────────────────────────

TEST(GatewayConfigDefaults, DefaultTimeoutIs30s) {
  GatewayConfig cfg;
  EXPECT_EQ(cfg.timeoutFor("any-cap"), 30000ms);
}

TEST(GatewayConfigDefaults, DefaultLbStrategy_IsLeastLoaded) {
  GatewayConfig cfg;
  EXPECT_EQ(cfg.lbStrategyFor("any-cap"), LoadBalancingStrategy::LEAST_LOADED);
}

TEST(GatewayConfigDefaults, DefaultFeatureFlags_MetricsEnabled) {
  GatewayConfig cfg;
  EXPECT_TRUE(cfg.isEnabled("metrics_collection"));
  EXPECT_TRUE(cfg.isEnabled("request_logging"));
  EXPECT_FALSE(cfg.isEnabled("rate_limiting"));
}

TEST(GatewayConfigDefaults, UnknownFeature_ReturnsDefaultValue) {
  GatewayConfig cfg;
  EXPECT_TRUE(cfg.isEnabled("nonexistent_feature", true));
  EXPECT_FALSE(cfg.isEnabled("nonexistent_feature", false));
}

// ─── Per-capability overrides ─────────────────────────────────────────────────

TEST(GatewayConfigCapability, SetTimeout_OverridesDefault) {
  GatewayConfig cfg;
  CapabilityConfig cap;
  cap.timeoutMs = 5000ms;
  ASSERT_TRUE(cfg.setCapabilityConfig("greeting", cap));
  EXPECT_EQ(cfg.timeoutFor("greeting"), 5000ms);
}

TEST(GatewayConfigCapability, UnsetCapability_FallsBackToDefault) {
  GatewayConfig cfg;
  CapabilityConfig cap;
  cap.timeoutMs = 5000ms;
  ASSERT_TRUE(cfg.setCapabilityConfig("greeting", cap));
  // "other" has no override — should use default 30s.
  EXPECT_EQ(cfg.timeoutFor("other"), 30000ms);
}

TEST(GatewayConfigCapability, SetLbStrategy_OverridesDefault) {
  GatewayConfig cfg;
  CapabilityConfig cap;
  cap.loadBalancing = LoadBalancingStrategy::ROUND_ROBIN;
  ASSERT_TRUE(cfg.setCapabilityConfig("fast-cap", cap));
  EXPECT_EQ(cfg.lbStrategyFor("fast-cap"), LoadBalancingStrategy::ROUND_ROBIN);
}

TEST(GatewayConfigCapability, RemoveCapability_RevertsToDefault) {
  GatewayConfig cfg;
  CapabilityConfig cap;
  cap.timeoutMs = 1000ms;
  ASSERT_TRUE(cfg.setCapabilityConfig("greeting", cap));
  ASSERT_TRUE(cfg.removeCapabilityConfig("greeting"));
  EXPECT_EQ(cfg.timeoutFor("greeting"), 30000ms);
}

TEST(GatewayConfigCapability, PartialOverride_ZeroTimeout_DoesNotOverrideDefault) {
  GatewayConfig cfg;
  CapabilityConfig cap;
  cap.timeoutMs = 0ms; // 0 = "not set"
  cap.loadBalancing = LoadBalancingStrategy::RANDOM;
  ASSERT_TRUE(cfg.setCapabilityConfig("cap", cap));
  // timeout should still be default
  EXPECT_EQ(cfg.timeoutFor("cap"), 30000ms);
  // LB should be overridden
  EXPECT_EQ(cfg.lbStrategyFor("cap"), LoadBalancingStrategy::RANDOM);
}

TEST(GatewayConfigCapability, MaxConcurrentRequests_ZeroMeansUnlimited) {
  GatewayConfig cfg;
  const CapabilityConfig resolved = cfg.forCapability("any");
  EXPECT_EQ(resolved.maxConcurrentRequests, 0);
}

TEST(GatewayConfigCapability, SetMaxConcurrent_OverridesDefault) {
  GatewayConfig cfg;
  CapabilityConfig cap;
  cap.maxConcurrentRequests = 10;
  ASSERT_TRUE(cfg.setCapabilityConfig("heavy", cap));
  EXPECT_EQ(cfg.forCapability("heavy").maxConcurrentRequests, 10);
}

// ─── Feature flags ────────────────────────────────────────────────────────────

TEST(GatewayConfigFeatures, SetFeature_EnablesFlag) {
  GatewayConfig cfg;
  ASSERT_TRUE(cfg.setFeature("rate_limiting", true));
  EXPECT_TRUE(cfg.isEnabled("rate_limiting"));
}

TEST(GatewayConfigFeatures, SetFeature_DisablesFlag) {
  GatewayConfig cfg;
  ASSERT_TRUE(cfg.setFeature("metrics_collection", false));
  EXPECT_FALSE(cfg.isEnabled("metrics_collection"));
}

// ─── Serialisation ────────────────────────────────────────────────────────────

TEST(GatewayConfigJson, ToJson_ContainsDefaults) {
  GatewayConfig cfg;
  const rapidjson::Document doc = cfg.toJson();
  ASSERT_TRUE(doc.HasMember("defaults"));
  EXPECT_TRUE(doc["defaults"].HasMember("timeoutMs"));
}

TEST(GatewayConfigJson, ToJson_ContainsFeatures) {
  GatewayConfig cfg;
  const rapidjson::Document doc = cfg.toJson();
  ASSERT_TRUE(doc.HasMember("features"));
  EXPECT_TRUE(doc["features"].HasMember("metrics_collection"));
}

TEST(GatewayConfigJson, ToJson_ContainsCapabilities) {
  GatewayConfig cfg;
  CapabilityConfig cap;
  cap.timeoutMs = 7000ms;
  ASSERT_TRUE(cfg.setCapabilityConfig("my-cap", cap));

  const rapidjson::Document doc = cfg.toJson();
  ASSERT_TRUE(doc.HasMember("capabilities"));
  ASSERT_TRUE(doc["capabilities"].HasMember("my-cap"));
  EXPECT_EQ(doc["capabilities"]["my-cap"]["timeoutMs"].GetInt64(), 7000);
}

TEST(GatewayConfigJson, LoadFromJson_RoundTrip) {
  GatewayConfig original;
  CapabilityConfig cap;
  cap.timeoutMs = 9000ms;
  cap.loadBalancing = LoadBalancingStrategy::ROUND_ROBIN;
  ASSERT_TRUE(original.setCapabilityConfig("svc", cap));
  ASSERT_TRUE(original.setFeature("rate_limiting", true));

  const rapidjson::Document doc = original.toJson();

  GatewayConfig restored;
  restored.loadFromJson(doc);

  EXPECT_EQ(restored.timeoutFor("svc"), 9000ms);
  EXPECT_EQ(restored.lbStrategyFor("svc"), LoadBalancingStrategy::ROUND_ROBIN);
  EXPECT_TRUE(restored.isEnabled("rate_limiting"));
}

// ─── File persistence ─────────────────────────────────────────────────────────

TEST(GatewayConfigFile, SaveAndLoad_RoundTrip) {
  const std::string path = tmpPath();

  GatewayConfig original(path);
  CapabilityConfig cap;
  cap.timeoutMs = 12000ms;
  cap.loadBalancing = LoadBalancingStrategy::FASTEST_RESPONSE;
  ASSERT_TRUE(original.setCapabilityConfig("analytics", cap));
  ASSERT_TRUE(original.setFeature("request_logging", false));
  ASSERT_TRUE(original.save());

  GatewayConfig loaded = GatewayConfig::fromFile(path);
  EXPECT_EQ(loaded.timeoutFor("analytics"), 12000ms);
  EXPECT_EQ(loaded.lbStrategyFor("analytics"), LoadBalancingStrategy::FASTEST_RESPONSE);
  EXPECT_FALSE(loaded.isEnabled("request_logging"));

  std::filesystem::remove(path);
}

TEST(GatewayConfigFile, FromFile_NonExistent_UsesDefaults) {
  GatewayConfig cfg = GatewayConfig::fromFile("/tmp/rdws_does_not_exist_12345.json");
  EXPECT_EQ(cfg.timeoutFor("x"), 30000ms);
}

// ─── String conversions ───────────────────────────────────────────────────────

TEST(GatewayConfigLbString, RoundTrip_AllStrategies) {
  const std::vector<LoadBalancingStrategy> strategies = {
      LoadBalancingStrategy::ROUND_ROBIN,
      LoadBalancingStrategy::LEAST_LOADED,
      LoadBalancingStrategy::FASTEST_RESPONSE,
      LoadBalancingStrategy::RANDOM,
  };
  for (const auto s : strategies) {
    const std::string str = GatewayConfig::lbStrategyToString(s);
    EXPECT_EQ(GatewayConfig::lbStrategyFromString(str), s);
  }
}

TEST(GatewayConfigLbString, UnknownString_DefaultsToLeastLoaded) {
  EXPECT_EQ(GatewayConfig::lbStrategyFromString("nonexistent"),
            LoadBalancingStrategy::LEAST_LOADED);
}

// ─── setDefaults propagation ──────────────────────────────────────────────────

TEST(GatewayConfigDefaults, SetDefaults_PropagatesGlobally) {
  GatewayConfig cfg;
  CapabilityConfig newDefaults;
  newDefaults.timeoutMs = 60000ms;
  newDefaults.loadBalancing = LoadBalancingStrategy::RANDOM;
  ASSERT_TRUE(cfg.setDefaults(newDefaults));

  // All capabilities without override should use the new default.
  EXPECT_EQ(cfg.timeoutFor("anything"), 60000ms);
  EXPECT_EQ(cfg.lbStrategyFor("anything"), LoadBalancingStrategy::RANDOM);
}

// ─── Persistence of each change ───────────────────────────────────────────────

namespace {
// A directory of its own under the temp dir, removed at the end of the test
struct ScratchDir {
  std::filesystem::path path;
  explicit ScratchDir(const std::string& name)
      : path(std::filesystem::temp_directory_path() / name) {
    std::filesystem::remove_all(path);
    std::filesystem::create_directories(path);
  }
  ~ScratchDir() { std::filesystem::remove_all(path); }
};
} // namespace

TEST(GatewayConfigFile, EachChangeIsSavedWithoutCallingSave) {
  const ScratchDir dir("rdws_cfg_each_change");
  const auto path = (dir.path / "gateway.json").string();

  GatewayConfig cfg(path);
  CapabilityConfig cap;
  cap.timeoutMs = 7000ms;
  ASSERT_TRUE(cfg.setCapabilityConfig("analytics", cap));
  ASSERT_TRUE(cfg.setFeature("rate_limiting", true));

  const GatewayConfig loaded = GatewayConfig::fromFile(path);
  EXPECT_EQ(loaded.timeoutFor("analytics"), 7000ms);
  EXPECT_TRUE(loaded.isEnabled("rate_limiting"));
  EXPECT_FALSE(std::filesystem::exists(path + ".tmp"));
}

TEST(GatewayConfigFile, AFailedSaveUndoesTheChange) {
  // No such directory: every save fails
  GatewayConfig cfg("/nonexistent-rdws-dir/gateway.json");
  CapabilityConfig cap;
  cap.timeoutMs = 7000ms;

  EXPECT_FALSE(cfg.setCapabilityConfig("analytics", cap));
  EXPECT_FALSE(cfg.capabilityOverride("analytics").has_value());
  EXPECT_EQ(cfg.timeoutFor("analytics"), 30000ms);

  EXPECT_FALSE(cfg.setFeature("rate_limiting", true));
  EXPECT_FALSE(cfg.isEnabled("rate_limiting"));

  CapabilityConfig defaults;
  defaults.timeoutMs = 1000ms;
  EXPECT_FALSE(cfg.setDefaults(defaults));
  EXPECT_EQ(cfg.defaults().timeoutMs, 30000ms);
}

TEST(GatewayConfigFile, AFailedSaveLeavesTheFileAsItWas) {
  const ScratchDir dir("rdws_cfg_failed_save");
  const auto path = (dir.path / "gateway.json").string();

  GatewayConfig cfg(path);
  CapabilityConfig cap;
  cap.timeoutMs = 7000ms;
  ASSERT_TRUE(cfg.setCapabilityConfig("analytics", cap));
  std::ifstream before(path);
  const std::string saved((std::istreambuf_iterator<char>(before)), {});

  // The temporary file can't be created (a directory is in its place), so the next save fails
  std::filesystem::create_directory(path + ".tmp");
  EXPECT_FALSE(cfg.removeCapabilityConfig("analytics"));
  EXPECT_EQ(cfg.timeoutFor("analytics"), 7000ms);

  std::ifstream after(path);
  EXPECT_EQ(std::string((std::istreambuf_iterator<char>(after)), {}), saved);
}

TEST(GatewayConfigCapability, OverrideIsStoredWithoutTheDefaults) {
  GatewayConfig cfg;
  EXPECT_FALSE(cfg.capabilityOverride("analytics").has_value());

  CapabilityConfig cap;
  cap.timeoutMs = 7000ms;
  ASSERT_TRUE(cfg.setCapabilityConfig("analytics", cap));

  const auto stored = cfg.capabilityOverride("analytics");
  ASSERT_TRUE(stored.has_value());
  EXPECT_EQ(stored->timeoutMs, 7000ms);
  EXPECT_FALSE(stored->loadBalancing.has_value()); // the default's, not copied in
}

} // namespace servicegateway

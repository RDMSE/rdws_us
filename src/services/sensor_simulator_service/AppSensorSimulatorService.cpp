// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

//
// SensorSimulatorService — standalone tool (Plano_SensorSimulatorService.md), not a
// gateway capability provider. Direct DB connection for reading its own device/sensor
// config (like the other services), plus a ServiceClient used only as a client (empty
// capability list) to call the internal device_credential.get_active capability before
// each transmission cycle (Plano_DeviceCredentials.md §5 — no cache, fresh credential
// per cycle).
//
// Scope restricted to a single device at startup (--device-id), matching the "one
// instance per simulated device" scheduling model.
//

#include "../../shared/broker/ServiceClient.h"
#include "../../shared/config/config.h"
#include "../../shared/coap/coap_dtls_client.h"
#include "../../shared/crypto/credential_cipher.h"
#include "../../shared/database/postgresql_database.h"
#include "../../shared/repository/DeviceConfigRepository.h"
#include "../../shared/repository/DeviceRepository.h"
#include "../../shared/senml/conversion.h"
#include "../../shared/utils/json_helper.h"
#include "../../shared/utils/logger.h"
#include "rdws_version.h"

#include <httplib.h>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace servicegateway;
using namespace rdws::database;
namespace json = rdws::utils::json;
namespace logger = rdws::utils::logger;
namespace utils = rdws::utils;

namespace {

// MVP plausible-value ranges by sensor type — the fine-grained internal-sampling-vs-
// transmission-rate design for volatile sensors (wind avg/gust/direction, see
// Plano_Ingestion.md "Amostragem interna vs. taxa de transmissão") is intentionally not
// implemented here yet; this generates one plausible value per sensor per tick.
struct Range {
  double min;
  double max;
};

const std::unordered_map<std::string, Range> kRangesByType = {
    {"temperature", {-5.0, 40.0}},
    {"moisture", {0.0, 100.0}},
    {"ph", {3.0, 9.0}},
    {"humidity", {0.0, 100.0}},
    {"luminosity", {0.0, 100000.0}},
    {"other", {0.0, 100.0}},
};

std::string nowIso8601() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
  gmtime_r(&t, &tm);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

std::string dataFilePath(const std::string& dataDir, const std::string& deviceId,
                         const std::string& sensorId) {
  return dataDir + "/" + deviceId + "_" + sensorId + ".data";
}

// device_configurations.config fields (Plano_Ingestion.md "amostragem interna vs. taxa
// de transmissão"): sampling_interval_s controls how often a reading is generated,
// report_interval_s how often accumulated readings are sent via CoAP/DTLS.
int readIntConfig(const std::string& configJson, const char* field, int defaultValue) {
  if (configJson.empty()) {
    return defaultValue;
  }
  rapidjson::Document doc;
  if (doc.Parse(configJson.c_str()).HasParseError() || !doc.IsObject()) {
    return defaultValue;
  }
  return json::getInt(doc, field).value_or(defaultValue);
}

// Optional `position: {"lat": ..., "lon": ...}` in the device config: the simulator then sends
// it as SenML `lat`/`lon` records every cycle, so a simulated device exercises the position
// path (devices.location) that no real station uses yet. nullopt when absent.
std::optional<std::pair<double, double>> readPosition(const std::string& configJson) {
  if (configJson.empty()) {
    return std::nullopt;
  }
  rapidjson::Document doc;
  if (doc.Parse(configJson.c_str()).HasParseError() || !doc.IsObject()) {
    return std::nullopt;
  }
  const auto* position = json::getObject(doc, "position");
  if (position == nullptr) {
    return std::nullopt;
  }
  const auto lat = json::getNumber(*position, "lat");
  const auto lon = json::getNumber(*position, "lon");
  if (!lat || !lon) {
    return std::nullopt;
  }
  return std::make_pair(*lat, *lon);
}

// Builds a one-off JSON object body for HTTP responses via JsonObj (so field values
// get proper JSON escaping, unlike hand-built "{\"key\":\"" + value + "\"}" strings).
template <typename Build> std::string toJson(Build&& build) {
  rapidjson::Document doc(rapidjson::kObjectType);
  json::JsonObj obj(doc.GetAllocator());
  build(obj);
  rapidjson::Value value = obj.take();
  doc.Swap(value);
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  doc.Accept(writer);
  return buffer.GetString();
}

} // namespace

class AppSensorSimulatorService {
public:
  AppSensorSimulatorService(std::string deviceId, std::string gatewayAddress,
                            std::string ingestionHost, uint16_t ingestionPort,
                            std::string dataDir, int httpControlPort)
      : deviceId_(std::move(deviceId)), gatewayAddress_(std::move(gatewayAddress)),
        ingestionHost_(std::move(ingestionHost)), ingestionPort_(ingestionPort),
        dataDir_(std::move(dataDir)), httpControlPort_(httpControlPort), deviceRepo_(db_),
        deviceConfigRepo_(db_) {}

  // The device's simulated sensors, once the database answers; nullopt if stopped while waiting.
  // The database may come up after this container (a restart of the host's Docker): waiting beats
  // aborting into a restart loop.
  std::optional<std::vector<rdws::device::SimulatedSensor>> waitForSensors() {
    for (int wait = 1;; wait = std::min(wait * 2, kMaxDatabaseWaitSec)) {
      try {
        return deviceRepo_.findSimulatedSensorsByDeviceId(deviceId_);
      } catch (const std::exception& e) {
        logger::warn("Database not reachable yet, waiting",
                     "device_id=" + deviceId_ + " retry_in_s=" + std::to_string(wait) + " " +
                         e.what());
      }
      for (int i = 0; i < wait; ++i) {
        if (stopRequested_.load()) {
          return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
      }
    }
  }

  bool initialize() {
    const auto sensors = waitForSensors();
    if (!sensors) {
      return false; // stopped while waiting
    }
    if (sensors->empty()) {
      logger::error("No simulated sensors found for device",
                    "device_id=" + deviceId_ +
                        " (device must exist with is_simulated=true and have sensors)");
      return false;
    }
    sensors_ = *sensors;

    std::filesystem::create_directories(dataDir_);

    // Client-only ServiceClient: empty capability list — never serves any capability,
    // just calls device_credential.get_active through the gateway before each cycle.
    ServiceIdentity identity;
    identity.serviceName = "sensor_simulator_service";
    identity.serviceId = "simulator_" + deviceId_;
    identity.machineName = "localhost";
    identity.version = rdws::version();
    identity.environment = rdws::Config().getEnvironment();
    identity.maxConcurrent = 1;
    identity.capabilities = {};
    credentialClient_ = std::make_unique<ServiceClient>(identity, gatewayAddress_);

    return true;
  }

  void run() {
    running_.store(true);

    clientThread_ = std::thread([this] { credentialClient_->run(); });

    generationThread_ = std::thread([this] { generationLoop(); });
    transmissionThread_ = std::thread([this] { transmissionLoop(); });

    setupHttpControl();
    logger::info("SensorSimulatorService listening",
                "device_id=" + deviceId_ + " control_port=" + std::to_string(httpControlPort_));
    httpServer_.listen("0.0.0.0", httpControlPort_);

    logger::info("SensorSimulatorService stopped", "device_id=" + deviceId_);
  }

  void shutdown() {
    stopRequested_.store(true);
    running_.store(false);
    httpServer_.stop(); // no new /trigger requests can arrive after this returns
    if (generationThread_.joinable()) generationThread_.join();
    if (transmissionThread_.joinable()) transmissionThread_.join();
    if (credentialClient_) credentialClient_->stop();
    if (clientThread_.joinable()) clientThread_.join();

    // Join any manual-trigger threads still in flight so transmitNow() can't
    // outlive this object (it touches db_/deviceConfigRepo_ via member state).
    std::scoped_lock lock(triggerThreadsMutex_);
    for (auto& [thread, done] : triggerThreads_) {
      if (thread.joinable()) thread.join();
    }
    triggerThreads_.clear();
  }

private:
  std::string deviceId_;
  std::string gatewayAddress_;
  std::string ingestionHost_;
  uint16_t ingestionPort_;
  std::string dataDir_;
  int httpControlPort_;

  PostgreSQLDatabase db_;
  rdws::device::DeviceRepository deviceRepo_;
  rdws::device_config::DeviceConfigRepository deviceConfigRepo_;
  std::vector<rdws::device::SimulatedSensor> sensors_;
  uint64_t seq_ = 0;                       // SenML seq, one per transmission
  std::mt19937 diagRng_{std::random_device{}()}; // synthetic RSSI

  std::unique_ptr<ServiceClient> credentialClient_;
  std::thread clientThread_;
  std::thread generationThread_;
  std::thread transmissionThread_;
  httplib::Server httpServer_;

  std::atomic<bool> running_{false};
  std::atomic<bool> stopRequested_{false}; // also while initialize() waits for the database
  static constexpr int kMaxDatabaseWaitSec = 30;

  // Manual /trigger threads (setupHttpControl below) — tracked so shutdown() can join
  // them instead of detaching, which would let transmitNow() outlive this object.
  std::vector<std::pair<std::thread, std::shared_ptr<std::atomic<bool>>>> triggerThreads_;
  std::mutex triggerThreadsMutex_;

  std::mutex deviceFileMutex_; // guards all <device_id>_<sensor_id>.data files for this device
  // libpqxx connections aren't safe for concurrent use from multiple threads —
  // generationLoop() and transmissionLoop() both query deviceConfigRepo_ (same db_
  // connection) on their own threads, so every access needs this held.
  std::mutex dbMutex_;

  static constexpr int kDefaultSamplingIntervalSec = 30;

  // ─── Generation ──────────────────────────────────────────────────────────

  void generationLoop() {
    std::mt19937 rng(std::random_device{}());
    while (running_.load()) {
      int intervalSec = kDefaultSamplingIntervalSec;
      try {
        {
          std::scoped_lock lock(deviceFileMutex_);
          for (const auto& sensor : sensors_) {
            appendReading(sensor, rng);
          }
        }
        std::scoped_lock dbLock(dbMutex_);
        const auto config = deviceConfigRepo_.findByDeviceId(deviceId_);
        intervalSec = std::max(1, readIntConfig(config ? config->config : std::string{},
                                                "sampling_interval_s", kDefaultSamplingIntervalSec));
      } catch (const std::exception& e) {
        // A transient DB/network hiccup shouldn't take down the whole process — log
        // and retry next tick instead of letting the exception escape the thread
        // (uncaught here would call std::terminate).
        logger::error("SensorSimulatorService: generation cycle failed, will retry",
                      "device_id=" + deviceId_ + " error=" + e.what());
      }
      for (int i = 0; i < intervalSec && running_.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
      }
    }
  }

  // Bounded random walk instead of an independent uniform draw per tick — a real
  // sensor's successive readings are correlated (temperature doesn't jump 30 degrees
  // in 30s); each step nudges the previous value by a small fraction of the sensor's
  // range and clamps back into [min, max].
  std::unordered_map<std::string, double> lastValueBySensor_;

  void appendReading(const rdws::device::SimulatedSensor& sensor, std::mt19937& rng) {
    const auto it = kRangesByType.find(sensor.sensorType);
    const Range range = it != kRangesByType.end() ? it->second : Range{0.0, 100.0};

    auto [entry, isNew] = lastValueBySensor_.try_emplace(sensor.sensorId);
    if (isNew) {
      std::uniform_real_distribution<double> initial(range.min, range.max);
      entry->second = initial(rng);
    } else {
      const double maxStep = (range.max - range.min) * 0.05; // ~5% of range per tick
      std::uniform_real_distribution<double> step(-maxStep, maxStep);
      entry->second = std::clamp(entry->second + step(rng), range.min, range.max);
    }
    const double value = entry->second;

    const std::string path = dataFilePath(dataDir_, deviceId_, sensor.sensorId);
    rapidjson::Document doc(rapidjson::kArrayType);
    loadJsonArray(path, doc);
    if (!doc.IsArray()) {
      // Same defensive reasoning as in transmitNow() — never trust file content
      // blindly (e.g. cross-process corruption).
      doc.SetArray();
    }

    auto& alloc = doc.GetAllocator();
    json::JsonObj reading(alloc);
    reading.set("timestamp", nowIso8601()).set("value", value);
    doc.PushBack(reading.take(), alloc);

    writeJsonArray(path, doc);
  }

  static void loadJsonArray(const std::string& path, rapidjson::Document& doc) {
    std::ifstream in(path);
    if (!in) {
      doc.SetArray();
      return;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string content = ss.str();
    if (content.empty() || doc.Parse(content.c_str()).HasParseError() || !doc.IsArray()) {
      doc.SetArray();
    }
  }

  static void writeJsonArray(const std::string& path, const rapidjson::Document& doc) {
    // Pretty-printed (one field/entry per line) purely for human readability when
    // inspecting the file manually (e.g. `tail -f`/`cat`) — parsing (loadJsonArray)
    // doesn't care either way. The wire payload in transmitNow() stays compact.
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    doc.Accept(writer);
    std::ofstream out(path, std::ios::trunc);
    out << buffer.GetString();
  }

  // ─── Transmission ────────────────────────────────────────────────────────

  static constexpr int kDefaultReportIntervalSec = 21600; // 4x/day, matches old default

  void transmissionLoop() {
    while (running_.load()) {
      int intervalSec = kDefaultReportIntervalSec;
      try {
        std::scoped_lock dbLock(dbMutex_);
        const auto config = deviceConfigRepo_.findByDeviceId(deviceId_);
        intervalSec = std::max(60, readIntConfig(config ? config->config : std::string{},
                                                 "report_interval_s", kDefaultReportIntervalSec));
      } catch (const std::exception& e) {
        logger::error("SensorSimulatorService: reading transmission interval failed, using default",
                      "device_id=" + deviceId_ + " error=" + e.what());
      }

      for (int i = 0; i < intervalSec && running_.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
      }
      if (!running_.load()) {
        break;
      }
      try {
        transmitNow();
      } catch (const std::exception& e) {
        logger::error("SensorSimulatorService: transmission cycle failed, will retry",
                      "device_id=" + deviceId_ + " error=" + e.what());
      }
    }
  }

  // Readings per SenML pack. The firmware sends 10 per POST (1 KiB buffer); the simulator
  // goes through libcoap's Block1, but each pack still opens its own DTLS session, so a
  // normal cycle (~180 readings at 30 min / 10 s sampling) should stay one pack. The bound is
  // what matters: before, the whole buffer went in a single POST, and when the server got
  // slow it kept failing and growing (24 000-reading packs, minutes each).
  static constexpr size_t kMaxReadingsPerPack = 200;

  // Pauses generation (holds deviceFileMutex_), fetches a fresh credential and sends the
  // buffered readings oldest first, in packs of at most kMaxReadingsPerPack, like the
  // firmware's uplink cycle. Stops at the first pack that doesn't get a 2.xx; only what was
  // delivered leaves the buffer files, the rest waits for the next cycle.
  void transmitNow() {
    std::scoped_lock lock(deviceFileMutex_);

    // SenML pack (Plano_Telemetria.md, 2a): base record with bn/bt/seq, one record per
    // buffered reading with the value converted from sensors.unit to its SenML unit, and —
    // in the first pack of the cycle — a synthetic diagnostic snapshot at the current time,
    // as the firmware sends.
    struct PackEntry {
      size_t sensorIndex;
      std::string timestamp; // as buffered, to write back what isn't sent
      double rawValue;
      double time;
      rdws::senml::SenmlValue value;
    };
    std::vector<PackEntry> entries;

    for (size_t i = 0; i < sensors_.size(); ++i) {
      const auto& sensor = sensors_[i];
      const std::string path = dataFilePath(dataDir_, deviceId_, sensor.sensorId);
      rapidjson::Document sensorReadings(rapidjson::kArrayType);
      loadJsonArray(path, sensorReadings);
      // Defensive: loadJsonArray should always leave an array (falls back to
      // SetArray() on any parse issue), but never trust file content blindly —
      // e.g. two simulator instances pointed at the same data dir/device would
      // corrupt each other's writes (the mutex only serializes within this
      // process). Treat anything unexpected as "no data" instead of asserting.
      if (!sensorReadings.IsArray() || sensorReadings.Empty()) {
        continue;
      }
      for (auto& reading : sensorReadings.GetArray()) {
        const auto timestamp = utils::json::getString(reading, "timestamp");
        const auto value = utils::json::getNumber(reading, "value");
        const auto time = timestamp ? rdws::senml::fromIso8601(*timestamp) : std::nullopt;

        if (!time || !value) {
          logger::warn("SensorSimulatorService: skipping malformed reading entry",
                       "device_id=" + deviceId_ + " sensor_id=" + sensor.sensorId);
          continue;
        }
        entries.push_back({i, *timestamp, *value, *time,
                           rdws::senml::fromSensorUnit(*value, sensor.unit, sensor.sensorType)});
      }
    }

    const auto readingsCount = entries.size();
    if (readingsCount == 0) {
      logger::info("Nothing to transmit", "device_id=" + deviceId_);
      return;
    }
    std::stable_sort(entries.begin(), entries.end(),
                     [](const auto& a, const auto& b) { return a.time < b.time; });

    const auto credential = fetchActiveCredential();
    if (!credential) {
      logger::error("Skipping transmission: could not fetch active credential",
                    "device_id=" + deviceId_);
      return;
    }

    // rec_cfg: the firmware sends the version each file was written under; the simulator
    // keeps no such thing per reading, so it's the version at send time.
    std::optional<std::pair<double, double>> position;
    std::optional<int> configVersion;
    try {
      std::scoped_lock dbLock(dbMutex_);
      const auto config = deviceConfigRepo_.findByDeviceId(deviceId_);
      position = readPosition(config ? config->config : std::string{});
      if (config) {
        configVersion = config->version;
      }
    } catch (const std::exception& e) {
      logger::warn("SensorSimulatorService: reading config failed, sending no position/rec_cfg",
                   "device_id=" + deviceId_ + " error=" + e.what());
    }

    size_t sent = 0;
    int packs = 0;
    std::string failure;
    while (sent < readingsCount) {
      const size_t end = std::min(sent + kMaxReadingsPerPack, readingsCount);
      const auto payload =
          buildPack(entries, sent, end, /*withDiagnostics=*/packs == 0, position, configVersion);
      const std::vector<uint8_t> payloadBytes(payload.begin(), payload.end());

      rdws::coap::CoapDtlsClient coapClient(ingestionHost_, ingestionPort_);
      if (!coapClient.sendConfirmable(credential->pskIdentity, credential->pskKeyPlaintext,
                                      payloadBytes, rdws::coap::kContentFormatSenmlJson)) {
        failure = coapClient.lastResponseCode();
        break;
      }
      sent = end;
      ++packs;
    }

    // Rewrite every sensor's buffer with what wasn't delivered (empty when all of it was).
    std::vector<rapidjson::Document> remaining(sensors_.size());
    for (auto& doc : remaining) {
      doc.SetArray();
    }
    for (size_t i = sent; i < readingsCount; ++i) {
      auto& doc = remaining[entries[i].sensorIndex];
      json::JsonObj reading(doc.GetAllocator());
      reading.set("timestamp", entries[i].timestamp).set("value", entries[i].rawValue);
      doc.PushBack(reading.take(), doc.GetAllocator());
    }
    for (size_t i = 0; i < sensors_.size(); ++i) {
      writeJsonArray(dataFilePath(dataDir_, deviceId_, sensors_[i].sensorId), remaining[i]);
    }

    const std::string ctx = "device_id=" + deviceId_ + " readings=" + std::to_string(sent) +
                            " packs=" + std::to_string(packs);
    if (sent < readingsCount) {
      logger::error("CoAP/DTLS transmission failed, keeping buffered readings",
                    ctx + " kept=" + std::to_string(readingsCount - sent) +
                        " response=" + failure);
      return;
    }
    logger::info("Transmission successful", ctx);
  }

  // One SenML pack with entries [begin, end) (sorted by time), compact JSON. The diagnostics
  // and the position (lat/lon, RFC 8428 units) go only in the first pack of a cycle.
  template <typename Entries>
  std::string buildPack(const Entries& entries, size_t begin, size_t end, bool withDiagnostics,
                        const std::optional<std::pair<double, double>>& position,
                        std::optional<int> configVersion) {
    const double bt = entries[begin].time; // entries are sorted: the oldest in the pack
    const auto now = static_cast<double>(std::time(nullptr));

    rapidjson::Document payload(rapidjson::kArrayType);
    auto& alloc = payload.GetAllocator();
    auto record = [&](const std::string& name, double value, double time,
                      const std::string& unit = {}) {
      json::JsonObj rec(alloc);
      rec.set("n", name);
      if (!unit.empty()) {
        rec.set("u", unit);
      }
      rec.set("v", value);
      if (time != bt) {
        rec.set("t", time - bt);
      }
      payload.PushBack(rec.take(), alloc);
    };

    {
      json::JsonObj base(alloc);
      base.set("bn", deviceId_ + "/")
          .set("bt", static_cast<int64_t>(bt))
          .set("n", "seq")
          .set("v", static_cast<int64_t>(++seq_));
      payload.PushBack(base.take(), alloc);
    }
    if (configVersion) {
      record("rec_cfg", *configVersion, bt);
    }
    for (size_t i = begin; i < end; ++i) {
      record(sensors_[entries[i].sensorIndex].sensorId, entries[i].value.value, entries[i].time,
             entries[i].value.unit);
    }
    if (withDiagnostics) {
      // Synthetic diagnostics: one "boot" per process, RSSI wandering in a typical Wi-Fi range
      std::uniform_int_distribution<int> rssi(-85, -55);
      record("boot_count", 1, now);
      record("rssi", rssi(diagRng_), now);
      if (position) {
        record("lat", position->first, now, "lat");
        record("lon", position->second, now, "lon");
      }
    }

    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    payload.Accept(writer);
    return buffer.GetString();
  }

  struct FetchedCredential {
    std::string pskIdentity;
    std::string pskKeyPlaintext;
  };

  [[nodiscard]] std::optional<FetchedCredential> fetchActiveCredential() const {
    rapidjson::Document req(rapidjson::kObjectType);
    json::JsonObj reqObj(req.GetAllocator());
    reqObj.set("device_id", deviceId_);
    rapidjson::Value reqValue = reqObj.take();
    req.Swap(reqValue);

    const auto result = credentialClient_->invoke("device_credential.get_active", req);
    if (!result.success) {
      logger::error("device_credential.get_active failed", result.errorMessage);
      return std::nullopt;
    }

    // responsePayload is the callee's whole handler response envelope
    // ({"success":...,"statusCode":...,"data":{...}}), not just the inner payload —
    // same shape documented/consumed by FieldServiceClient::exists().
    rapidjson::Document envelope;
    if (envelope.Parse(result.responsePayload.c_str()).HasParseError() || !envelope.IsObject()) {
      return std::nullopt;
    }
    const auto* dataObj = json::getObject(envelope, "data");
    if (dataObj == nullptr) {
      return std::nullopt;
    }
    const auto pskIdentity = json::getString(*dataObj, "psk_identity");
    const auto pskKeyHex = json::getString(*dataObj, "psk_key");
    if (!pskIdentity || !pskKeyHex) {
      return std::nullopt;
    }
    const auto keyBytes = rdws::crypto::fromHex(*pskKeyHex);
    return FetchedCredential{*pskIdentity, std::string(keyBytes.begin(), keyBytes.end())};
  }

  // ─── HTTP control API (manual trigger) ──────────────────────────────────

  void setupHttpControl() {
    httpServer_.Post(R"(/simulate/([^/?]+)/trigger)",
                     [this](const httplib::Request& req, httplib::Response& res) {
                       const std::string requestedDeviceId = req.matches[1];
                       if (requestedDeviceId != deviceId_) {
                         res.status = 404;
                         res.set_content(toJson([&](json::JsonObj& body) {
                                           body.set("error", "This instance only simulates device_id " +
                                                                  deviceId_);
                                         }),
                                        "application/json");
                         return;
                       }
                       auto done = std::make_shared<std::atomic<bool>>(false);
                       std::thread triggerThread([this, done] {
                         try {
                           transmitNow();
                         } catch (const std::exception& e) {
                           logger::error("SensorSimulatorService: manual trigger transmission failed",
                                        "device_id=" + deviceId_ + " error=" + e.what());
                         }
                         done->store(true);
                       });
                       {
                         std::scoped_lock lock(triggerThreadsMutex_);
                         // Reap threads that finished since the last trigger, so this
                         // vector doesn't grow unbounded across many manual triggers.
                         triggerThreads_.erase(
                             std::remove_if(triggerThreads_.begin(), triggerThreads_.end(),
                                            [](auto& entry) {
                                              if (!entry.second->load()) return false;
                                              if (entry.first.joinable()) entry.first.join();
                                              return true;
                                            }),
                             triggerThreads_.end());
                         triggerThreads_.emplace_back(std::move(triggerThread), done);
                       }
                       res.status = 202;
                       res.set_content(toJson([](json::JsonObj& body) {
                                        body.set("status", "triggered");
                                       }),
                                      "application/json");
                     });
  }
};

static AppSensorSimulatorService* gService = nullptr;

void signalHandler(int sig) {
  if (gService && (sig == SIGTERM || sig == SIGINT)) {
    gService->shutdown();
  }
}

int main(int argc, char* argv[]) {
  std::string deviceId;
  std::string gatewayAddress = "unix:///tmp/rdws_gateway.sock";

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--device-id" && i + 1 < argc) {
      deviceId = argv[++i];
    } else if (arg == "--gateway" && i + 1 < argc) {
      gatewayAddress = argv[++i];
    }
  }

  if (deviceId.empty()) {
    std::fprintf(stderr, "Usage: sensor_simulator_service --device-id <id> [--gateway <addr>]\n");
    return 1;
  }

  logger::init("sensor_simulator_service", "info", "simulator_" + deviceId);

  rdws::Config(); // loads .env for native/dev runs before plain getenv() below

  const std::string ingestionHost = rdws::Config::getEnvVarOrDefault("INGESTION_HOST", "localhost");
  const uint16_t ingestionPort =
      static_cast<uint16_t>(std::stoi(rdws::Config::getEnvVarOrDefault("INGESTION_PORT", "5684")));
  const std::string dataDir = rdws::Config::getEnvVarOrDefault("SIMULATOR_DATA_DIR", "./sim_data");
  const int httpControlPort =
      std::stoi(rdws::Config::getEnvVarOrDefault("SIMULATOR_CONTROL_PORT", "9100"));

  AppSensorSimulatorService service(deviceId, gatewayAddress, ingestionHost, ingestionPort,
                                    dataDir, httpControlPort);
  gService = &service;
  signal(SIGTERM, signalHandler);
  signal(SIGINT, signalHandler);

  if (!service.initialize()) {
    logger::error("Failed to initialize SensorSimulatorService", "device_id=" + deviceId);
    return 1;
  }
  service.run();
  return 0;
}

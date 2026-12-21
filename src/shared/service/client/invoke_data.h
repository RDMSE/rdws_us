// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "../../broker/ServiceClient.h"
#include "../../types/service_result.h"
#include "../../utils/json_helper.h"
#include "../../utils/logger.h"

#include <memory>
#include <rapidjson/document.h>
#include <string>
#include <vector>

namespace rdws::service {

// Calls an internal capability and gives the "data" of its answer. The error keeps the
// status the other service answered with (404 stays 404), or 502/503 when it couldn't answer.
[[nodiscard]] inline rdws::types::ServiceResult<rapidjson::Document>
invokeData(const std::unique_ptr<servicegateway::ServiceClient>& client,
           const std::string& capability, const rapidjson::Document& data) {
  using Result = rdws::types::ServiceResult<rapidjson::Document>;
  namespace json = rdws::utils::json;
  if (!client || !client->isConnected()) {
    rdws::utils::logger::error("Not connected to gateway", capability);
    return Result::error("Not connected to gateway", 503);
  }
  const auto result = client->invoke(capability, data);
  // The whole handler response: {"success", "statusCode", "data" | "error"}
  rapidjson::Document envelope;
  if (!result.responsePayload.empty()) {
    envelope.Parse(result.responsePayload.c_str());
  }
  const bool parsed = !envelope.HasParseError() && envelope.IsObject();
  if (parsed && json::getBool(envelope, "success").value_or(false) &&
      envelope.HasMember("data")) {
    rapidjson::Document out;
    out.CopyFrom(envelope["data"], out.GetAllocator());
    return Result::success(std::move(out));
  }
  if (parsed && envelope.HasMember("statusCode")) {
    return Result::error(json::getString(envelope, "error").value_or(capability + " failed"),
                         json::getInt(envelope, "statusCode").value_or(502));
  }
  if (!result.success) {
    rdws::utils::logger::warn(capability + " invoke failed", result.errorMessage);
    return Result::error(result.errorMessage, result.statusCode != 0 ? result.statusCode : 502);
  }
  rdws::utils::logger::warn("Unexpected answer", capability);
  return Result::error("Unexpected answer from " + capability, 502);
}

// The strings `key` of an array of objects, skipping the ones without it
[[nodiscard]] inline std::vector<std::string> stringsOf(const rapidjson::Value& array,
                                                        const char* key) {
  std::vector<std::string> out;
  if (!array.IsArray()) {
    return out;
  }
  for (const auto& item : array.GetArray()) {
    if (auto v = rdws::utils::json::getString(item, key)) {
      out.push_back(std::move(*v));
    }
  }
  return out;
}

// {key: [values...]}
[[nodiscard]] inline rapidjson::Document listRequest(const char* key,
                                                     const std::vector<std::string>& values) {
  rapidjson::Document data;
  auto& alloc = data.GetAllocator();
  rapidjson::Value list(rapidjson::kArrayType);
  for (const auto& v : values) {
    list.PushBack(rapidjson::Value(v.c_str(), alloc), alloc);
  }
  rapidjson::Value dataValue = rdws::utils::json::JsonObj(alloc).setValue(key, std::move(list)).take();
  data.Swap(dataValue);
  return data;
}

} // namespace rdws::service

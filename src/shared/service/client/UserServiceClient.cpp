// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "UserServiceClient.h"

#include "../../broker/ServiceClient.h"
#include "../../utils/json_helper.h"
#include "../../utils/logger.h"

namespace json = rdws::utils::json;
namespace logger = rdws::utils::logger;

namespace rdws::auth {

using Result = rdws::types::ServiceResult<std::vector<UserRef>>;

Result UserServiceClient::byUsername(const std::string& username) {
  rapidjson::Document data;
  data.SetObject();
  data.AddMember("username", rapidjson::Value(username.c_str(), data.GetAllocator()),
                 data.GetAllocator());
  return ask(std::move(data));
}

Result UserServiceClient::byIds(const std::vector<std::string>& ids) {
  if (ids.empty()) {
    return Result::success({});
  }
  rapidjson::Document data;
  data.SetObject();
  auto& alloc = data.GetAllocator();
  rapidjson::Value list(rapidjson::kArrayType);
  for (const auto& id : ids) {
    list.PushBack(rapidjson::Value(id.c_str(), alloc), alloc);
  }
  data.AddMember("ids", list, alloc);
  return ask(std::move(data));
}

Result UserServiceClient::ask(rapidjson::Document data) {
  if (!client_ || !client_->isConnected()) {
    logger::error("UserServiceClient: not connected to gateway");
    return Result::error("Not connected to gateway", 503);
  }
  const auto result = client_->invoke("user.ref", data);
  if (!result.success) {
    logger::warn("UserServiceClient: user.ref invoke failed", result.errorMessage);
    return Result::error(result.errorMessage, result.statusCode != 0 ? result.statusCode : 502);
  }

  // The whole handler response ({"success", "statusCode", "data" | "error"})
  rapidjson::Document envelope;
  envelope.Parse(result.responsePayload.c_str());
  if (envelope.HasParseError() || !envelope.IsObject() ||
      !json::getBool(envelope, "success").value_or(false) || !envelope.HasMember("data") ||
      !envelope["data"].IsArray()) {
    logger::warn("UserServiceClient: unexpected answer from user.ref");
    return Result::error("Unexpected answer from user.ref", 502);
  }

  std::vector<UserRef> users;
  for (const auto& u : envelope["data"].GetArray()) {
    users.push_back({.id = json::getString(u, "id").value_or(""),
                     .username = json::getString(u, "username").value_or(""),
                     .role = json::getString(u, "role").value_or(""),
                     .active = json::getBool(u, "active").value_or(false)});
  }
  return Result::success(std::move(users));
}

} // namespace rdws::auth

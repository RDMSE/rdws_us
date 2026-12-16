// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "FarmService.h"

namespace rdws::farm {

std::vector<Farm> FarmService::findAll() {
  return repo_.findAll();
}

std::optional<Farm> FarmService::findById(const std::string& id) {
  return repo_.findById(id);
}

std::optional<Farm> FarmService::findByPublicId(const std::string& publicId) {
  return repo_.findByPublicId(publicId);
}

std::string FarmService::checkTimezone(const std::string& timezone) {
  if (timezone.empty() || repo_.isKnownTimezone(timezone)) {
    return {};
  }
  return "Unknown timezone: " + timezone + " (use an IANA name, e.g. America/Sao_Paulo)";
}

rdws::types::ServiceResult<std::string> FarmService::create(FarmCreate data) {
  using Result = rdws::types::ServiceResult<std::string>;
  if (const auto error = checkTimezone(data.timezone); !error.empty()) {
    return Result::error(error, 400);
  }
  if (const auto problem = rdws::geo::areaFromOutline(repo_, data.outline, data.area);
      !problem.empty()) {
    return Result::error(problem, 400);
  }
  const std::string id = repo_.create(data);
  if (id.empty()) {
    return Result::error("Failed to create farm", 500);
  }
  return Result::success(id, 201);
}

rdws::types::OperationResult FarmService::update(const std::string& publicId,
                                                FarmUpdate data) {
  using rdws::types::OperationResult;
  using rdws::types::OperationStatus;
  if (const auto error = checkTimezone(data.timezone); !error.empty()) {
    return OperationResult::error(error, 400);
  }
  if (data.area && !data.outline) {
    const auto farm = repo_.findByPublicId(publicId);
    if (!farm) {
      return OperationResult::error("Farm not found", 404);
    }
    if (!farm->geometry.empty()) {
      return OperationResult::error(rdws::geo::kAreaWithOutline, 400);
    }
  }
  if (const auto problem = rdws::geo::areaFromOutline(repo_, data.outline, data.area);
      !problem.empty()) {
    return OperationResult::error(problem, 400);
  }
  if (!repo_.update(publicId, data)) {
    return OperationResult::error("Farm not found", 404);
  }
  return OperationResult::success(OperationStatus{.ok = true, .message = "Updated"});
}

bool FarmService::remove(const std::string& publicId) {
  return repo_.remove(publicId);
}

} // namespace rdws::farm

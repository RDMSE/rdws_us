// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#ifndef RDWS_US_SCHEMA_EXPORT_H
#define RDWS_US_SCHEMA_EXPORT_H

#include <map>
#include <string>

namespace servicegateway::schemas {

// What schemas/ at the root of the repository must hold: file name -> content. One file per
// capability, plus the weather_station config, which DeviceConfigService validates.
// Throws std::runtime_error if a schema isn't valid JSON.
[[nodiscard]] std::map<std::string, std::string> exportedSchemaFiles();

} // namespace servicegateway::schemas

#endif // RDWS_US_SCHEMA_EXPORT_H

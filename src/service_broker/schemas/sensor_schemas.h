// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#ifndef RDWS_US_SENSOR_SCHEMAS_H
#define RDWS_US_SENSOR_SCHEMAS_H

#include <string>

namespace servicegateway::schemas {

// `type` is a database enum (sensor_type): a value added by a migration must be added here too.

// JSON Schema for the `sensor.create` capability request body.
const std::string SENSOR_CREATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "sensor.create",
        "properties": {
            "device_id": {
                "type": "string",
                "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            },
            "type": {
                "type": "string",
                "enum": ["temperature", "moisture", "ph", "humidity", "luminosity", "pressure", "co2", "other"]
            },
            "unit": {
                "type": "string",
                "minLength": 1,
                "maxLength": 32
            }
        },
        "required": ["device_id", "type", "unit"]
    })";

// JSON Schema for the `sensor.update` capability request body.
const std::string SENSOR_UPDATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "sensor.update",
        "properties": {
            "type": {
                "type": "string",
                "enum": ["temperature", "moisture", "ph", "humidity", "luminosity", "pressure", "co2", "other"]
            },
            "unit": {
                "type": "string",
                "minLength": 1,
                "maxLength": 32
            }
        },
        "required": ["type", "unit"]
    })";

} // namespace servicegateway::schemas

#endif // RDWS_US_SENSOR_SCHEMAS_H

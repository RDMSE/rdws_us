// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#ifndef RDWS_US_DEVICE_SCHEMAS_H
#define RDWS_US_DEVICE_SCHEMAS_H

#include <string>

namespace servicegateway::schemas {

// `type` and `status` are database enums (device_type, device_status): a value added by a
// migration must be added here too.

// JSON Schema for the `device.create` capability request body.
// installation_date's precise ISO-8601 format is still validated in
// AppDeviceService.cpp — this schema only enforces basic shape.
const std::string DEVICE_CREATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "device.create",
        "properties": {
            "field_id": {
                "type": "string",
                "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            },
            "name": {
                "type": ["string", "null"],
                "pattern": "\\S",
                "maxLength": 100
            },
            "type": {
                "type": "string",
                "enum": ["weather_station", "single_sensor", "gateway", "other"]
            },
            "status": {
                "type": "string",
                "enum": ["active", "inactive", "maintenance"]
            },
            "installation_date": {
                "type": "string"
            },
            "is_simulated": {
                "type": "boolean"
            },
            "location": {
                "type": "object",
                "properties": {
                    "lat": { "type": "number", "minimum": -90, "maximum": 90 },
                    "lng": { "type": "number", "minimum": -180, "maximum": 180 }
                },
                "required": ["lat", "lng"]
            }
        },
        "required": ["field_id", "type"]
    })";

// JSON Schema for the `device.update` capability request body.
const std::string DEVICE_UPDATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "device.update",
        "properties": {
            "name": {
                "type": ["string", "null"],
                "pattern": "\\S",
                "maxLength": 100
            },
            "type": {
                "type": "string",
                "enum": ["weather_station", "single_sensor", "gateway", "other"]
            },
            "status": {
                "type": "string",
                "enum": ["active", "inactive", "maintenance"]
            },
            "elevation_m": {
                "type": ["number", "null"],
                "minimum": -500,
                "maximum": 9000
            },
            "location": {
                "type": ["object", "null"],
                "properties": {
                    "lat": { "type": "number", "minimum": -90, "maximum": 90 },
                    "lng": { "type": "number", "minimum": -180, "maximum": 180 }
                },
                "required": ["lat", "lng"]
            }
        },
        "required": ["type", "status"]
    })";

} // namespace servicegateway::schemas

#endif // RDWS_US_DEVICE_SCHEMAS_H

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#ifndef RDWS_US_FARM_SCHEMAS_H
#define RDWS_US_FARM_SCHEMAS_H

#include <string>

namespace servicegateway::schemas {

// JSON Schema for the `farm.create` capability request body.
const std::string FARM_CREATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "farm.create",
        "properties": {
            "name": {
                "type": "string",
                "minLength": 1,
                "maxLength": 255
            },
            "location": {
                "type": "object",
                "properties": {
                    "lat": { "type": "number", "minimum": -90, "maximum": 90 },
                    "lng": { "type": "number", "minimum": -180, "maximum": 180 }
                },
                "required": ["lat", "lng"]
            },
            "timezone": {
                "type": "string",
                "minLength": 1
            },
            "area_ha": {
                "type": "number",
                "minimum": 0,
                "maximum": 99999999
            },
            "geometry": {
                "type": "object",
                "required": ["type", "coordinates"],
                "properties": {
                    "type": { "type": "string", "enum": ["Polygon", "MultiPolygon"] },
                    "coordinates": { "type": "array", "minItems": 1, "maxItems": 5000 }
                }
            }
        },
        "required": ["name"]
    })";

// JSON Schema for the `farm.update` capability request body.
const std::string FARM_UPDATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "farm.update",
        "properties": {
            "name": {
                "type": "string",
                "minLength": 1,
                "maxLength": 255
            },
            "location": {
                "type": "object",
                "properties": {
                    "lat": { "type": "number", "minimum": -90, "maximum": 90 },
                    "lng": { "type": "number", "minimum": -180, "maximum": 180 }
                },
                "required": ["lat", "lng"]
            },
            "timezone": {
                "type": "string",
                "minLength": 1
            },
            "area_ha": {
                "type": ["number", "null"],
                "minimum": 0,
                "maximum": 99999999
            },
            "geometry": {
                "type": ["object", "null"],
                "required": ["type", "coordinates"],
                "properties": {
                    "type": { "type": "string", "enum": ["Polygon", "MultiPolygon"] },
                    "coordinates": { "type": "array", "minItems": 1, "maxItems": 5000 }
                }
            }
        },
        "required": ["name"]
    })";

// JSON Schema for the `farm_member.set` capability request body (PUT /farms/{id}/members/{username}).
const std::string FARM_MEMBER_SET_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "farm_member.set",
        "properties": {
            "role": { "type": "string", "enum": ["owner", "operator", "viewer"] }
        },
        "required": ["role"]
    })";

} // namespace servicegateway::schemas

#endif // RDWS_US_FARM_SCHEMAS_H

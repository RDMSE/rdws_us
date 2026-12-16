// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#ifndef RDWS_US_FIELD_SCHEMAS_H
#define RDWS_US_FIELD_SCHEMAS_H

#include <string>

namespace servicegateway::schemas {

// JSON Schema for the `field.create` capability request body.
const std::string FIELD_CREATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "field.create",
        "properties": {
            "farm_id": {
                "type": "string",
                "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            },
            "name": {
                "type": "string",
                "minLength": 1,
                "maxLength": 255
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
                    "type": { "type": "string", "enum": ["Polygon"] },
                    "coordinates": {
                        "type": "array",
                        "minItems": 1,
                        "items": {
                            "type": "array",
                            "minItems": 4,
                            "maxItems": 5000,
                            "items": {
                                "type": "array",
                                "minItems": 2,
                                "maxItems": 3,
                                "items": { "type": "number" }
                            }
                        }
                    }
                }
            }
        },
        "required": ["farm_id", "name"]
    })";

// JSON Schema for the `field.update` capability request body.
const std::string FIELD_UPDATE_SCHEMA = R"({
        "$schema": "http://json-schema.org/draft-07/schema#",
        "type": "object",
        "title": "field.update",
        "properties": {
            "name": {
                "type": "string",
                "minLength": 1,
                "maxLength": 255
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
                    "type": { "type": "string", "enum": ["Polygon"] },
                    "coordinates": {
                        "type": "array",
                        "minItems": 1,
                        "items": {
                            "type": "array",
                            "minItems": 4,
                            "maxItems": 5000,
                            "items": {
                                "type": "array",
                                "minItems": 2,
                                "maxItems": 3,
                                "items": { "type": "number" }
                            }
                        }
                    }
                }
            }
        },
        "required": ["name"]
    })";

} // namespace servicegateway::schemas

#endif // RDWS_US_FIELD_SCHEMAS_H

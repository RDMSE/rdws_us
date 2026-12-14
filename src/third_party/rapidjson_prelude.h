// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only
//
// Included ahead of everything else (-include, by rapidjson_wrapper) in every translation unit that
// sees RapidJSON. valijson defines RAPIDJSON_ASSERT (throwing std::runtime_error instead of assert())
// only when its adapter comes before any RapidJSON header; in a unit where RapidJSON came first the
// default assert() stayed. The same inline RapidJSON functions were then compiled with two different
// bodies in one binary (an ODR violation, the linker keeps either), and the build warned. With this
// first, every unit has valijson's definition.
#pragma once

#include <valijson/adapters/rapidjson_adapter.hpp>

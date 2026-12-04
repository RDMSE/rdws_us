// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "utils/validation.h"

#include <gtest/gtest.h>

using rdws::utils::isNumericId;

TEST(IdValidationTest, RejectsEmptyValue) { EXPECT_FALSE(isNumericId("")); }

TEST(IdValidationTest, RejectsNonDigitCharacters) {
  EXPECT_FALSE(isNumericId("12a3"));
  EXPECT_FALSE(isNumericId("-123"));
}

TEST(IdValidationTest, AcceptsValidBigintRangeValues) {
  EXPECT_TRUE(isNumericId("0"));
  EXPECT_TRUE(isNumericId("42"));
  EXPECT_TRUE(isNumericId("9223372036854775807"));
}

TEST(IdValidationTest, RejectsValuesAboveBigintMax) {
  EXPECT_FALSE(isNumericId("9223372036854775808"));
  EXPECT_FALSE(isNumericId("10000000000000000000"));
}

TEST(IdValidationTest, AcceptsLongValueWhenLeadingZerosKeepRangeValid) {
  EXPECT_TRUE(isNumericId("000000000000000000001"));
}

using rdws::utils::isUuid;

TEST(UuidValidationTest, AcceptsCanonicalFormEitherCase) {
  EXPECT_TRUE(isUuid("3f2b8c1e-9d4a-4b7e-8a21-0c5d6e7f8a9b"));
  EXPECT_TRUE(isUuid("3F2B8C1E-9D4A-4B7E-8A21-0C5D6E7F8A9B"));
}

TEST(UuidValidationTest, RejectsNumericIdsAndMalformedValues) {
  EXPECT_FALSE(isUuid(""));
  EXPECT_FALSE(isUuid("12"));
  EXPECT_FALSE(isUuid("3f2b8c1e9d4a4b7e8a210c5d6e7f8a9b"));     // no dashes
  EXPECT_FALSE(isUuid("3f2b8c1e-9d4a-4b7e-8a21-0c5d6e7f8a9"));   // one short
  EXPECT_FALSE(isUuid("3f2b8c1e-9d4a-4b7e-8a21-0c5d6e7f8a9bc")); // one long
  EXPECT_FALSE(isUuid("3f2b8c1e-9d4a-4b7e-8a21-0c5d6e7f8a9g"));  // not hex
  EXPECT_FALSE(isUuid("3f2b8c1e-9d4a-4b7e-8a210-c5d6e7f8a9b"));  // dash misplaced
}

using rdws::utils::isBuildId;
using rdws::utils::isUtcSeconds;

TEST(Validation, IsBuildId) {
  EXPECT_TRUE(isBuildId("88617c1940aa8b12"));
  EXPECT_FALSE(isBuildId("88617C1940AA8B12")); // stations and firmware_images use lowercase
  EXPECT_FALSE(isBuildId("88617c1940aa8b1"));
  EXPECT_FALSE(isBuildId("88617c1940aa8b123"));
  EXPECT_FALSE(isBuildId("88617c1940aa8b1g"));
  EXPECT_FALSE(isBuildId(""));
}

TEST(Validation, IsUtcSeconds) {
  EXPECT_TRUE(isUtcSeconds("2026-12-04T09:23:00Z"));
  EXPECT_TRUE(isUtcSeconds("2026-02-30T23:59:59Z")); // past the month's end: not checked
  EXPECT_FALSE(isUtcSeconds("2026-12-04T09:23:00"));
  EXPECT_FALSE(isUtcSeconds("2026-12-04 09:23:00Z"));
  EXPECT_FALSE(isUtcSeconds("2026-12-04T09:23:00.5Z"));
  EXPECT_FALSE(isUtcSeconds("2026-13-04T09:23:00Z"));
  EXPECT_FALSE(isUtcSeconds("2026-00-04T09:23:00Z"));
  EXPECT_FALSE(isUtcSeconds("2026-12-32T09:23:00Z"));
  EXPECT_FALSE(isUtcSeconds("2026-12-04T24:00:00Z"));
  EXPECT_FALSE(isUtcSeconds("2026-12-04T09:60:00Z"));
  EXPECT_FALSE(isUtcSeconds("2026-12-04T09:23:60Z"));
  EXPECT_FALSE(isUtcSeconds("'; DROP TABLE x;--Z"));
}

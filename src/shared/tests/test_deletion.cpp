// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

// The preview parameter of the deletes. The counts and the delete itself need a database: the e2e
// tests cover them.

#include "deletion.h"

#include <gtest/gtest.h>

using rdws::database::parsePreview;

TEST(DeletePreview, AbsentOrTrueOnlyPreviews) {
  EXPECT_EQ(parsePreview(""), true);
  EXPECT_EQ(parsePreview("true"), true);
}

TEST(DeletePreview, OnlyFalseDeletes) {
  EXPECT_EQ(parsePreview("false"), false);
}

TEST(DeletePreview, AnythingElseIsRefused) {
  for (const auto* value : {"False", "FALSE", "0", "1", "no", "yes", "TRUE", " false", "false ",
                            "f", "null"}) {
    EXPECT_FALSE(parsePreview(value).has_value()) << value;
  }
}

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

#include "../schemas/schema_export.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <map>
#include <string>

// The committed files are what other clients use. If this fails, regenerate them:
// schemas/README.md.
TEST(SchemaExport, CommittedFilesAreUpToDate) {
  std::map<std::string, std::string> committed;
  for (const auto& entry : std::filesystem::directory_iterator(RDWS_SCHEMAS_DIR)) {
    if (entry.path().extension() == ".json") {
      std::ifstream file(entry.path(), std::ios::binary);
      committed.emplace(entry.path().filename().string(),
                        std::string(std::istreambuf_iterator<char>(file), {}));
    }
  }

  const auto expected = servicegateway::schemas::exportedSchemaFiles();
  for (const auto& [name, content] : expected) {
    ASSERT_TRUE(committed.contains(name)) << "missing file: schemas/" << name;
    EXPECT_EQ(committed.at(name), content) << "out of date: schemas/" << name;
  }
  for (const auto& [name, content] : committed) {
    EXPECT_TRUE(expected.contains(name)) << "no such schema any more: schemas/" << name;
  }
}

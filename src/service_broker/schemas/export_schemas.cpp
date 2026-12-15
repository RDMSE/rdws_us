// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

// Writes the request schemas as JSON files: export_schemas <directory>

#include "schema_export.h"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>

int main(int argc, char* argv[]) {
  if (argc != 2) {
    std::cerr << "usage: export_schemas <directory>\n";
    return 2;
  }
  try {
    const std::filesystem::path directory = argv[1];
    std::filesystem::create_directories(directory);
    for (const auto& [name, content] : servicegateway::schemas::exportedSchemaFiles()) {
      std::ofstream file(directory / name, std::ios::binary);
      file << content;
      file.close();
      if (!file) {
        std::cerr << "could not write " << (directory / name).string() << "\n";
        return 1;
      }
    }
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
  return 0;
}

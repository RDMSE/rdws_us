// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: AGPL-3.0-only

// credential_rekey: moves every device PSK stored in device_credentials (psk_key_enc) from one
// CREDENTIAL_ENCRYPTION_KEY to another, for a key rotation (Plano_Deployment.md, "Rotação de
// segredos"). Not a service: a one-off run in the services image, with RDWS_SERVICE=credential_rekey.
//
//   credential_rekey            dry run: checks that the old key opens every row, changes nothing
//   credential_rekey --apply    re-encrypts every row with the new key, in one transaction
//
// The keys come from the environment only (CREDENTIAL_ENCRYPTION_KEY_OLD/_NEW, 32 bytes each),
// never from argv; the database from the usual DB_* variables. All or nothing: a row the old key
// can't open aborts the run with nothing changed. Exit codes: 0 done, 1 a row failed or a database
// error, 2 bad usage or keys.

#include "../../shared/config/config.h"
#include "../../shared/crypto/credential_cipher.h"
#include "../../shared/crypto/credential_rekey.h"
#include "../../shared/database/postgresql_database.h"

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

using rdws::crypto::CredentialCipher;
using rdws::crypto::EncryptedBlob;

std::optional<std::string> keyFromEnv(const char* name) {
  const char* value = std::getenv(name);
  if (value == nullptr || std::string(value).size() != 32) {
    std::cerr << name << " must be set to exactly 32 bytes\n";
    return std::nullopt;
  }
  return std::string(value);
}

} // namespace

int main(int argc, char* argv[]) {
  const bool apply = argc == 2 && std::string(argv[1]) == "--apply";
  if (argc > 2 || (argc == 2 && !apply)) {
    std::cerr << "usage: credential_rekey [--apply]   (keys in CREDENTIAL_ENCRYPTION_KEY_OLD/_NEW)\n";
    return 2;
  }

  rdws::Config(); // loads .env for native runs, like the services
  const auto oldKey = keyFromEnv("CREDENTIAL_ENCRYPTION_KEY_OLD");
  const auto newKey = keyFromEnv("CREDENTIAL_ENCRYPTION_KEY_NEW");
  if (!oldKey || !newKey) {
    return 2;
  }
  if (*oldKey == *newKey) {
    std::cerr << "the old and the new key are the same\n";
    return 2;
  }

  try {
    rdws::database::PostgreSQLDatabase db;
    db.beginTransaction();
    // Revoked credentials too: they are encrypted with the old key as well
    auto rows = db.execQuery("SELECT id, encode(psk_key_enc, 'hex') AS blob_hex "
                             "FROM device_credentials ORDER BY id FOR UPDATE");
    std::vector<EncryptedBlob> stored;
    while (rows && rows->next()) {
      stored.push_back({.id = rows->getString("id"),
                        .blob = rdws::crypto::fromHex(rows->getString("blob_hex"))});
    }

    const auto result =
        rdws::crypto::rekey(stored, CredentialCipher(*oldKey), CredentialCipher(*newKey));
    if (!result.failedIds.empty()) {
      db.rollbackTransaction();
      std::cerr << result.failedIds.size() << " of " << stored.size()
                << " credentials don't decrypt with the old key (device_credentials.id:";
      for (const auto& id : result.failedIds) {
        std::cerr << ' ' << id;
      }
      std::cerr << "); nothing changed\n";
      return 1;
    }

    if (!apply) {
      db.rollbackTransaction();
      std::cout << "dry run: the old key opens all " << stored.size()
                << " credentials; nothing changed (run with --apply to re-encrypt)\n";
      return 0;
    }

    std::vector<std::string> commands;
    std::vector<std::vector<std::string>> params;
    for (const auto& [id, blob] : result.reencrypted) {
      commands.emplace_back("UPDATE device_credentials SET psk_key_enc = decode($1, 'hex') "
                            "WHERE id = $2");
      params.push_back({rdws::crypto::toHex(blob), id});
    }
    if (!commands.empty() && !db.execBatch(commands, params)) { // it rolled back
      std::cerr << "database error while writing; nothing changed: " << db.getLastError() << '\n';
      return 1;
    }
    db.commitTransaction();
    std::cout << "re-encrypted " << result.reencrypted.size()
              << " credentials with the new key; set CREDENTIAL_ENCRYPTION_KEY to it now\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "error, nothing changed: " << e.what() << '\n';
    return 1;
  }
}

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "credential_rekey.h"

namespace rdws::crypto {

RekeyResult rekey(const std::vector<EncryptedBlob>& blobs, const CredentialCipher& oldKey,
                  const CredentialCipher& newKey) {
  RekeyResult result;
  std::vector<EncryptedBlob> reencrypted;
  reencrypted.reserve(blobs.size());

  for (const auto& [id, blob] : blobs) {
    std::string plaintext;
    try {
      plaintext = oldKey.decrypt(blob);
    } catch (const CredentialCipherError&) {
      result.failedIds.push_back(id);
      continue;
    }
    auto fresh = newKey.encrypt(plaintext);
    if (newKey.decrypt(fresh) != plaintext) {
      throw CredentialCipherError("re-encrypted blob does not decrypt back for id " + id);
    }
    reencrypted.push_back({.id = id, .blob = std::move(fresh)});
  }

  if (result.failedIds.empty()) {
    result.reencrypted = std::move(reencrypted);
  }
  return result;
}

} // namespace rdws::crypto

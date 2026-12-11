// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "credential_cipher.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rdws::crypto {

// One stored secret: its row id and the blob as stored (nonce || ciphertext || tag)
struct EncryptedBlob {
  std::string id;
  std::vector<uint8_t> blob;
};

struct RekeyResult {
  std::vector<EncryptedBlob> reencrypted; // same order and ids as the input; empty on failure
  std::vector<std::string> failedIds;     // rows the old key could not decrypt
};

// Re-encrypts every blob from `oldKey` to `newKey`, all or nothing: when any blob fails to
// decrypt with the old key, `reencrypted` is empty and `failedIds` lists them. Each new blob is
// checked to decrypt back to the same plaintext with the new key before it is returned.
[[nodiscard]] RekeyResult rekey(const std::vector<EncryptedBlob>& blobs,
                                const CredentialCipher& oldKey, const CredentialCipher& newKey);

} // namespace rdws::crypto

// SPDX-FileCopyrightText: 2026 Rafael Dias
// SPDX-License-Identifier: Apache-2.0

#include "crypto/credential_cipher.h"
#include "crypto/credential_rekey.h"

#include <gtest/gtest.h>

using rdws::crypto::CredentialCipher;
using rdws::crypto::CredentialCipherError;

namespace {
std::string make32ByteKey(char fill = 'k') { return std::string(32, fill); }
} // namespace

TEST(CredentialCipherTest, EncryptDecryptRoundTrip) {
  CredentialCipher cipher(make32ByteKey());
  const std::string plaintext = "super-secret-psk-value";

  const auto blob = cipher.encrypt(plaintext);
  const auto decrypted = cipher.decrypt(blob);

  EXPECT_EQ(decrypted, plaintext);
}

TEST(CredentialCipherTest, CiphertextDoesNotContainPlaintext) {
  CredentialCipher cipher(make32ByteKey());
  const std::string plaintext = "super-secret-psk-value";

  const auto blob = cipher.encrypt(plaintext);
  const std::string blobStr(blob.begin(), blob.end());

  EXPECT_EQ(blobStr.find(plaintext), std::string::npos);
}

TEST(CredentialCipherTest, DifferentNoncePerEncryptCall) {
  CredentialCipher cipher(make32ByteKey());
  const std::string plaintext = "same-plaintext";

  const auto blob1 = cipher.encrypt(plaintext);
  const auto blob2 = cipher.encrypt(plaintext);

  EXPECT_NE(blob1, blob2);
}

TEST(CredentialCipherTest, RejectsWrongKeyLength) {
  EXPECT_THROW(CredentialCipher("too-short"), CredentialCipherError);
}

TEST(CredentialCipherTest, DecryptFailsWithWrongKey) {
  CredentialCipher cipher(make32ByteKey('a'));
  const auto blob = cipher.encrypt("some-secret");

  CredentialCipher wrongCipher(make32ByteKey('b'));
  EXPECT_THROW(wrongCipher.decrypt(blob), CredentialCipherError);
}

TEST(CredentialCipherTest, DecryptFailsOnTamperedCiphertext) {
  CredentialCipher cipher(make32ByteKey());
  auto blob = cipher.encrypt("some-secret");
  blob[blob.size() - 1] ^= 0xFF; // flip a byte inside the tag

  EXPECT_THROW(cipher.decrypt(blob), CredentialCipherError);
}

// ── Re-encryption to a new key (credential_rekey) ───────────────────────────────

TEST(CredentialRekeyTest, EveryBlobMovesToTheNewKey) {
  const CredentialCipher oldKey(make32ByteKey('o'));
  const CredentialCipher newKey(make32ByteKey('n'));
  const std::vector<rdws::crypto::EncryptedBlob> stored = {
      {.id = "1", .blob = oldKey.encrypt("psk-one")}, {.id = "7", .blob = oldKey.encrypt("psk-two")}};

  const auto result = rdws::crypto::rekey(stored, oldKey, newKey);

  ASSERT_TRUE(result.failedIds.empty());
  ASSERT_EQ(result.reencrypted.size(), 2u);
  EXPECT_EQ(result.reencrypted[0].id, "1");
  EXPECT_EQ(newKey.decrypt(result.reencrypted[0].blob), "psk-one");
  EXPECT_EQ(result.reencrypted[1].id, "7");
  EXPECT_EQ(newKey.decrypt(result.reencrypted[1].blob), "psk-two");
  EXPECT_THROW((void)oldKey.decrypt(result.reencrypted[0].blob), CredentialCipherError);
}

// One blob the old key can't open: nothing is re-encrypted, and the culprit is named
TEST(CredentialRekeyTest, ABlobOfAnotherKeyAbortsEverything) {
  const CredentialCipher oldKey(make32ByteKey('o'));
  const CredentialCipher newKey(make32ByteKey('n'));
  const CredentialCipher otherKey(make32ByteKey('x'));
  const std::vector<rdws::crypto::EncryptedBlob> stored = {
      {.id = "1", .blob = oldKey.encrypt("psk-one")}, {.id = "2", .blob = otherKey.encrypt("psk-x")}};

  const auto result = rdws::crypto::rekey(stored, oldKey, newKey);

  EXPECT_TRUE(result.reencrypted.empty());
  EXPECT_EQ(result.failedIds, std::vector<std::string>{"2"});
}

TEST(CredentialRekeyTest, NothingStoredIsNotAFailure) {
  const auto result = rdws::crypto::rekey({}, CredentialCipher(make32ByteKey('o')),
                                          CredentialCipher(make32ByteKey('n')));
  EXPECT_TRUE(result.reencrypted.empty());
  EXPECT_TRUE(result.failedIds.empty());
}

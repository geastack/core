// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <vector>

namespace gea::host {

using CryptoBytes = std::vector<std::uint8_t>;

// Cryptography for app code (TS `Cryptography`, core index.d.ts): the
// primitives a device protocol or an end-to-end link needs. Hashing, HMAC,
// HKDF, AES-CTR and random bytes are portable (host/crypto.cpp); P-256 key
// agreement comes from the platform (Security.framework on Apple hosts) and
// returns empty bytes where there is none.
struct CryptographyFacade {
  CryptoBytes sha256(const CryptoBytes &data) const;
  CryptoBytes hmacSha256(const CryptoBytes &key, const CryptoBytes &data) const;
  // RFC 5869 extract-then-expand; `length` is at most 8160 bytes.
  CryptoBytes hkdfSha256(const CryptoBytes &keyMaterial, const CryptoBytes &salt, const CryptoBytes &info,
                         double length) const;
  // AES-128/192/256 in counter mode with a 16-byte big-endian counter block.
  // Encrypting and decrypting are the same operation. Empty on a bad key or counter.
  CryptoBytes aesCtr(const CryptoBytes &key, const CryptoBytes &counter, const CryptoBytes &data) const;
  CryptoBytes randomBytes(double length) const;
  // A new P-256 key pair: the 65-byte uncompressed public key (0x04 || X || Y)
  // followed by the 32-byte private scalar -- 97 bytes, ANSI X9.63. The first
  // 65 bytes are what the peer needs.
  CryptoBytes p256GenerateKey() const;
  // ECDH: the 32-byte shared X coordinate for our 97-byte key and the peer's
  // 65-byte public key. Empty when either key is malformed or P-256 is unsupported.
  CryptoBytes p256SharedSecret(const CryptoBytes &privateKey, const CryptoBytes &peerPublicKey) const;
  bool p256Supported() const;
};

inline constexpr CryptographyFacade Cryptography{};

namespace crypto_platform {
// Platform hooks; host/crypto.cpp holds weak fallbacks.
bool randomFill(std::uint8_t *bytes, std::size_t length);
CryptoBytes p256GenerateKey();
CryptoBytes p256SharedSecret(const CryptoBytes &privateKey, const CryptoBytes &peerPublicKey);
bool p256Supported();
}  // namespace crypto_platform

}  // namespace gea::host

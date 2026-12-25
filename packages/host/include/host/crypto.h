// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

namespace gea::host {

using CryptoBytes = std::vector<std::uint8_t>;

// Cryptography for app code (TS `Cryptography`, core index.d.ts): the
// primitives a device protocol or an end-to-end link needs. Hashing, HMAC,
// HKDF, AES-CTR and random bytes are portable (host/crypto.cpp). AES-GCM comes
// from mbedTLS on ESP-IDF (host/crypto_esp.cpp) and from vendored BearSSL
// everywhere else (host/crypto_bearssl.c). P-256 key agreement comes from the
// platform (Security.framework on Apple hosts, mbedTLS on ESP-IDF) and returns
// empty bytes where there is none.
struct CryptographyFacade {
  CryptoBytes sha256(const CryptoBytes &data) const;
  CryptoBytes hmacSha256(const CryptoBytes &key, const CryptoBytes &data) const;
  // RFC 5869 extract-then-expand; `length` is at most 8160 bytes.
  CryptoBytes hkdfSha256(const CryptoBytes &keyMaterial, const CryptoBytes &salt, const CryptoBytes &info,
                         double length) const;
  // AES-128/192/256 in counter mode with a 16-byte big-endian counter block.
  // Encrypting and decrypting are the same operation. Empty on a bad key or counter.
  CryptoBytes aesCtr(const CryptoBytes &key, const CryptoBytes &counter, const CryptoBytes &data) const;
  // AES-GCM (NIST SP 800-38D) with a 16- or 32-byte key, a 12-byte nonce and a
  // 16-byte tag: the ciphertext followed by the tag, `plaintext.size() + 16`
  // bytes. Empty on a bad key or nonce, or a plaintext over GCM's 2^36 - 32
  // byte limit.
  CryptoBytes aesGcmSeal(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &plaintext,
                         const CryptoBytes &aad) const;
  // The plaintext of aesGcmSeal's output, or nothing when the tag does not
  // verify (checked in constant time), `sealed` is shorter than the tag, or the
  // key or nonce is malformed. An empty plaintext is a success, so an empty
  // result never means failure.
  std::optional<CryptoBytes> aesGcmOpen(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &sealed,
                                        const CryptoBytes &aad) const;
  CryptoBytes randomBytes(double length) const;
  // A new P-256 key pair: the 65-byte uncompressed public key (0x04 || X || Y)
  // followed by the 32-byte private scalar -- 97 bytes, ANSI X9.63. The first
  // 65 bytes are what the peer needs.
  CryptoBytes p256GenerateKey() const;
  // ECDH: the 32-byte shared X coordinate for our 97-byte key and the peer's
  // 65-byte public key. Empty when either key is malformed, the peer's point is
  // not on the curve, or P-256 is unsupported.
  CryptoBytes p256SharedSecret(const CryptoBytes &privateKey, const CryptoBytes &peerPublicKey) const;
  bool p256Supported() const;
};

inline constexpr CryptographyFacade Cryptography{};

namespace crypto_platform {
// Platform hooks. host/crypto.cpp holds weak fallbacks (/dev/urandom, BearSSL
// AES-GCM, no P-256) that Apple hosts override in part (host/crypto_apple.mm).
// On ESP-IDF crypto.cpp defines none of them and host/crypto_esp.cpp defines
// all of them: the framework is a static archive there, and an archive member
// is only linked for a symbol nothing else defines, weakly or not.
bool randomFill(std::uint8_t *bytes, std::size_t length);
// Called with a 16- or 32-byte key and a 12-byte nonce. `sealed` receives the
// ciphertext followed by the 16-byte tag.
bool aesGcmSeal(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &plaintext, const CryptoBytes &aad,
                CryptoBytes &sealed);
// Called with a 16- or 32-byte key, a 12-byte nonce and at least 16 bytes of
// `sealed`. False when the tag does not verify.
bool aesGcmOpen(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &sealed, const CryptoBytes &aad,
                CryptoBytes &plaintext);
CryptoBytes p256GenerateKey();
CryptoBytes p256SharedSecret(const CryptoBytes &privateKey, const CryptoBytes &peerPublicKey);
bool p256Supported();
}  // namespace crypto_platform

}  // namespace gea::host

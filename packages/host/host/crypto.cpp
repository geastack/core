// SPDX-License-Identifier: Apache-2.0
// Portable cryptography for the `Cryptography` host API (host/crypto.h):
// SHA-256 (FIPS 180-4), HMAC (RFC 2104), HKDF (RFC 5869) and AES-CTR
// (FIPS 197 / SP 800-38A). AES-GCM, P-256 and the random source go through the
// crypto_platform hooks at the end: mbedTLS on ESP-IDF, weak fallbacks for the
// hosts that do not override them.
#include "host/crypto.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

#if defined(ESP_PLATFORM)
#include "esp_random.h"
#endif

// mbedTLS's PSA Crypto API, where the component that compiles this file
// requires mbedtls, itself or through esp-tls. host/crypto_bearssl.c has the
// same condition.
#if defined(ESP_PLATFORM) && __has_include("psa/crypto.h")
#define GEA_CRYPTO_PSA 1
#include "mbedtls/platform_util.h"
#include "psa/crypto.h"
#else
// host/crypto_bearssl.c
extern "C" {
void gea_crypto_aes_gcm_seal(const unsigned char *key, std::size_t key_length, const unsigned char *nonce,
                             const unsigned char *aad, std::size_t aad_length, unsigned char *data,
                             std::size_t length, unsigned char *tag);
int gea_crypto_aes_gcm_open(const unsigned char *key, std::size_t key_length, const unsigned char *nonce,
                            const unsigned char *aad, std::size_t aad_length, unsigned char *data,
                            std::size_t length, const unsigned char *tag);
}
#endif

namespace gea::host {
namespace {

// MARK: SHA-256

constexpr std::array<std::uint32_t, 64> kRound = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

inline std::uint32_t rotr(std::uint32_t value, int bits) { return (value >> bits) | (value << (32 - bits)); }

class Sha256 {
 public:
  void update(const std::uint8_t *data, std::size_t length) {
    for (std::size_t index = 0; index < length; index++) {
      block_[used_++] = data[index];
      if (used_ == 64) {
        compress();
        used_ = 0;
      }
    }
    total_ += length;
  }

  std::array<std::uint8_t, 32> finish() {
    const std::uint64_t bits = total_ * 8;
    const std::uint8_t one = 0x80;
    const std::uint8_t zero = 0;
    update(&one, 1);
    while (used_ != 56) update(&zero, 1);
    std::uint8_t length[8];
    for (int index = 0; index < 8; index++) length[index] = static_cast<std::uint8_t>(bits >> (56 - 8 * index));
    update(length, 8);
    std::array<std::uint8_t, 32> digest{};
    for (int word = 0; word < 8; word++) {
      for (int byte = 0; byte < 4; byte++) {
        digest[word * 4 + byte] = static_cast<std::uint8_t>(state_[word] >> (24 - 8 * byte));
      }
    }
    return digest;
  }

 private:
  void compress() {
    std::uint32_t w[64];
    for (int index = 0; index < 16; index++) {
      w[index] = (std::uint32_t(block_[index * 4]) << 24) | (std::uint32_t(block_[index * 4 + 1]) << 16) |
                 (std::uint32_t(block_[index * 4 + 2]) << 8) | std::uint32_t(block_[index * 4 + 3]);
    }
    for (int index = 16; index < 64; index++) {
      const std::uint32_t s0 = rotr(w[index - 15], 7) ^ rotr(w[index - 15], 18) ^ (w[index - 15] >> 3);
      const std::uint32_t s1 = rotr(w[index - 2], 17) ^ rotr(w[index - 2], 19) ^ (w[index - 2] >> 10);
      w[index] = w[index - 16] + s0 + w[index - 7] + s1;
    }
    std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
    for (int index = 0; index < 64; index++) {
      const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const std::uint32_t choose = (e & f) ^ (~e & g);
      const std::uint32_t t1 = h + s1 + choose + kRound[index] + w[index];
      const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t2 = s0 + majority;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }

  std::uint32_t state_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                             0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::uint8_t block_[64] = {};
  std::size_t used_ = 0;
  std::uint64_t total_ = 0;
};

CryptoBytes hmac(const CryptoBytes &key, const std::uint8_t *data, std::size_t length) {
  std::uint8_t block[64] = {};
  if (key.size() > 64) {
    Sha256 hash;
    hash.update(key.data(), key.size());
    const auto digest = hash.finish();
    std::memcpy(block, digest.data(), digest.size());
  } else if (!key.empty()) {
    std::memcpy(block, key.data(), key.size());
  }
  std::uint8_t inner[64];
  std::uint8_t outer[64];
  for (int index = 0; index < 64; index++) {
    inner[index] = block[index] ^ 0x36;
    outer[index] = block[index] ^ 0x5c;
  }
  Sha256 first;
  first.update(inner, 64);
  first.update(data, length);
  const auto innerDigest = first.finish();
  Sha256 second;
  second.update(outer, 64);
  second.update(innerDigest.data(), innerDigest.size());
  const auto mac = second.finish();
  return CryptoBytes(mac.begin(), mac.end());
}

// MARK: AES (encryption direction only: CTR needs nothing else)

constexpr std::array<std::uint8_t, 256> kSbox = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82,
    0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26,
    0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96,
    0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0,
    0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb,
    0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf, 0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f,
    0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff,
    0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32,
    0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
    0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08, 0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6,
    0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e,
    0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e,
    0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf, 0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f,
    0xb0, 0x54, 0xbb, 0x16,
};

inline std::uint8_t xtime(std::uint8_t value) {
  return static_cast<std::uint8_t>((value << 1) ^ ((value & 0x80) ? 0x1b : 0x00));
}

class Aes {
 public:
  bool setKey(const CryptoBytes &key) {
    const std::size_t words = key.size() / 4;
    if (key.size() != 16 && key.size() != 24 && key.size() != 32) return false;
    rounds_ = static_cast<int>(words) + 6;
    const std::size_t total = 4 * static_cast<std::size_t>(rounds_ + 1);
    std::memcpy(schedule_, key.data(), key.size());
    std::uint8_t rcon = 1;
    for (std::size_t word = words; word < total; word++) {
      std::uint8_t temp[4];
      std::memcpy(temp, schedule_ + (word - 1) * 4, 4);
      if (word % words == 0) {
        const std::uint8_t first = temp[0];
        temp[0] = static_cast<std::uint8_t>(kSbox[temp[1]] ^ rcon);
        temp[1] = kSbox[temp[2]];
        temp[2] = kSbox[temp[3]];
        temp[3] = kSbox[first];
        rcon = xtime(rcon);
      } else if (words > 6 && word % words == 4) {
        for (auto &byte : temp) byte = kSbox[byte];
      }
      for (int index = 0; index < 4; index++) {
        schedule_[word * 4 + index] = schedule_[(word - words) * 4 + index] ^ temp[index];
      }
    }
    return true;
  }

  void encrypt(const std::uint8_t in[16], std::uint8_t out[16]) const {
    std::uint8_t state[16];
    std::memcpy(state, in, 16);
    addRoundKey(state, 0);
    for (int round = 1; round <= rounds_; round++) {
      for (auto &byte : state) byte = kSbox[byte];
      // ShiftRows on the column-major state.
      std::uint8_t shifted[16];
      for (int column = 0; column < 4; column++) {
        for (int row = 0; row < 4; row++) shifted[column * 4 + row] = state[((column + row) % 4) * 4 + row];
      }
      std::memcpy(state, shifted, 16);
      if (round != rounds_) {
        for (int column = 0; column < 4; column++) {
          std::uint8_t *c = state + column * 4;
          const std::uint8_t all = c[0] ^ c[1] ^ c[2] ^ c[3];
          const std::uint8_t first = c[0];
          c[0] ^= all ^ xtime(c[0] ^ c[1]);
          c[1] ^= all ^ xtime(c[1] ^ c[2]);
          c[2] ^= all ^ xtime(c[2] ^ c[3]);
          c[3] ^= all ^ xtime(c[3] ^ first);
        }
      }
      addRoundKey(state, round);
    }
    std::memcpy(out, state, 16);
  }

 private:
  void addRoundKey(std::uint8_t state[16], int round) const {
    for (int index = 0; index < 16; index++) state[index] ^= schedule_[round * 16 + index];
  }

  std::uint8_t schedule_[240] = {};
  int rounds_ = 0;
};

}  // namespace

CryptoBytes CryptographyFacade::sha256(const CryptoBytes &data) const {
  Sha256 hash;
  hash.update(data.data(), data.size());
  const auto digest = hash.finish();
  return CryptoBytes(digest.begin(), digest.end());
}

CryptoBytes CryptographyFacade::hmacSha256(const CryptoBytes &key, const CryptoBytes &data) const {
  return hmac(key, data.data(), data.size());
}

CryptoBytes CryptographyFacade::hkdfSha256(const CryptoBytes &keyMaterial, const CryptoBytes &salt,
                                           const CryptoBytes &info, double length) const {
  const std::size_t wanted = length > 0 ? static_cast<std::size_t>(length) : 0;
  if (wanted == 0 || wanted > 255 * 32) return {};
  const CryptoBytes pseudoRandomKey = hmac(salt, keyMaterial.data(), keyMaterial.size());
  CryptoBytes output;
  CryptoBytes previous;
  for (std::uint8_t counter = 1; output.size() < wanted; counter++) {
    CryptoBytes input = previous;
    input.insert(input.end(), info.begin(), info.end());
    input.push_back(counter);
    previous = hmac(pseudoRandomKey, input.data(), input.size());
    output.insert(output.end(), previous.begin(), previous.end());
  }
  output.resize(wanted);
  return output;
}

CryptoBytes CryptographyFacade::aesCtr(const CryptoBytes &key, const CryptoBytes &counter,
                                       const CryptoBytes &data) const {
  Aes aes;
  if (counter.size() != 16 || !aes.setKey(key)) return {};
  std::uint8_t block[16];
  std::uint8_t stream[16];
  std::memcpy(block, counter.data(), 16);
  CryptoBytes output(data.size());
  for (std::size_t offset = 0; offset < data.size(); offset += 16) {
    aes.encrypt(block, stream);
    const std::size_t count = std::min<std::size_t>(16, data.size() - offset);
    for (std::size_t index = 0; index < count; index++) output[offset + index] = data[offset + index] ^ stream[index];
    for (int index = 15; index >= 0 && ++block[index] == 0; index--) {
    }
  }
  return output;
}

namespace {

constexpr std::size_t kGcmTagLength = 16;
// SP 800-38D: at most 2^39 - 256 bits of plaintext under one nonce.
constexpr std::uint64_t kGcmMaxPlaintext = (std::uint64_t{1} << 36) - 32;

bool aesGcmKeyAndNonce(const CryptoBytes &key, const CryptoBytes &nonce) {
  return (key.size() == 16 || key.size() == 32) && nonce.size() == 12;
}

}  // namespace

CryptoBytes CryptographyFacade::aesGcmSeal(const CryptoBytes &key, const CryptoBytes &nonce,
                                           const CryptoBytes &plaintext, const CryptoBytes &aad) const {
  if (!aesGcmKeyAndNonce(key, nonce) || std::uint64_t{plaintext.size()} > kGcmMaxPlaintext) return {};
  CryptoBytes sealed;
  if (!crypto_platform::aesGcmSeal(key, nonce, plaintext, aad, sealed) ||
      sealed.size() != plaintext.size() + kGcmTagLength) {
    return {};
  }
  return sealed;
}

std::optional<CryptoBytes> CryptographyFacade::aesGcmOpen(const CryptoBytes &key, const CryptoBytes &nonce,
                                                          const CryptoBytes &sealed, const CryptoBytes &aad) const {
  if (!aesGcmKeyAndNonce(key, nonce) || sealed.size() < kGcmTagLength ||
      std::uint64_t{sealed.size() - kGcmTagLength} > kGcmMaxPlaintext) {
    return std::nullopt;
  }
  CryptoBytes plaintext;
  if (!crypto_platform::aesGcmOpen(key, nonce, sealed, aad, plaintext) ||
      plaintext.size() != sealed.size() - kGcmTagLength) {
    return std::nullopt;
  }
  return plaintext;
}

CryptoBytes CryptographyFacade::randomBytes(double length) const {
  const std::size_t wanted = length > 0 ? static_cast<std::size_t>(length) : 0;
  CryptoBytes bytes(wanted);
  if (wanted && !crypto_platform::randomFill(bytes.data(), bytes.size())) return {};
  return bytes;
}

CryptoBytes CryptographyFacade::p256GenerateKey() const { return crypto_platform::p256GenerateKey(); }

CryptoBytes CryptographyFacade::p256SharedSecret(const CryptoBytes &privateKey, const CryptoBytes &peerPublicKey) const {
  if (privateKey.size() != 97 || peerPublicKey.size() != 65 || peerPublicKey[0] != 0x04) return {};
  return crypto_platform::p256SharedSecret(privateKey, peerPublicKey);
}

bool CryptographyFacade::p256Supported() const { return crypto_platform::p256Supported(); }

namespace crypto_platform {
namespace {

// PSA and BearSSL take no null pointer, even for an empty input, and an empty
// vector's data() may be null.
const std::uint8_t *bytesOf(const CryptoBytes &bytes) {
  static const std::uint8_t none = 0;
  return bytes.empty() ? &none : bytes.data();
}

}  // namespace

// ESP-IDF counts the hardware RNG as a true RNG only while Wi-Fi or Bluetooth
// is running (or the bootloader's entropy source is re-enabled); otherwise its
// output is pseudo-random. PSA draws the randomness for its keys from the same
// generator (esp_hardware.c).
__attribute__((weak)) bool randomFill(std::uint8_t *bytes, std::size_t length) {
#if defined(ESP_PLATFORM)
  esp_fill_random(bytes, length);
  return true;
#else
  FILE *source = std::fopen("/dev/urandom", "rb");
  if (!source) return false;
  const std::size_t read = std::fread(bytes, 1, length, source);
  std::fclose(source);
  return read == length;
#endif
}

#if defined(GEA_CRYPTO_PSA)

namespace {

// ESP-IDF initializes PSA at startup; psa_crypto_init() returns at once when
// it already ran.
bool psaReady() { return psa_crypto_init() == PSA_SUCCESS; }

// A volatile PSA key, destroyed (and wiped) when it goes out of scope.
class PsaKey {
 public:
  PsaKey() = default;
  PsaKey(const PsaKey &) = delete;
  PsaKey &operator=(const PsaKey &) = delete;
  // Destroying the null key is a no-op.
  ~PsaKey() { psa_destroy_key(id_); }

  bool import(psa_key_type_t type, std::size_t bits, psa_key_usage_t usage, psa_algorithm_t algorithm,
              const std::uint8_t *data, std::size_t length) {
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, type);
    psa_set_key_bits(&attributes, bits);
    psa_set_key_usage_flags(&attributes, usage);
    psa_set_key_algorithm(&attributes, algorithm);
    return psa_import_key(&attributes, data, length, &id_) == PSA_SUCCESS;
  }

  bool generate(psa_key_type_t type, std::size_t bits, psa_key_usage_t usage, psa_algorithm_t algorithm) {
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, type);
    psa_set_key_bits(&attributes, bits);
    psa_set_key_usage_flags(&attributes, usage);
    psa_set_key_algorithm(&attributes, algorithm);
    return psa_generate_key(&attributes, &id_) == PSA_SUCCESS;
  }

  mbedtls_svc_key_id_t id() const { return id_; }

 private:
  mbedtls_svc_key_id_t id_{};
};

constexpr psa_key_type_t kP256KeyPair = PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1);

}  // namespace

bool aesGcmSeal(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &plaintext, const CryptoBytes &aad,
                CryptoBytes &sealed) {
  PsaKey aes;
  if (!psaReady() ||
      !aes.import(PSA_KEY_TYPE_AES, key.size() * 8, PSA_KEY_USAGE_ENCRYPT, PSA_ALG_GCM, key.data(), key.size())) {
    return false;
  }
  sealed.resize(plaintext.size() + 16);
  std::size_t length = 0;
  const psa_status_t status =
      psa_aead_encrypt(aes.id(), PSA_ALG_GCM, nonce.data(), nonce.size(), bytesOf(aad), aad.size(),
                       bytesOf(plaintext), plaintext.size(), sealed.data(), sealed.size(), &length);
  if (status != PSA_SUCCESS || length != sealed.size()) {
    sealed.clear();
    return false;
  }
  return true;
}

bool aesGcmOpen(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &sealed, const CryptoBytes &aad,
                CryptoBytes &plaintext) {
  PsaKey aes;
  if (!psaReady() ||
      !aes.import(PSA_KEY_TYPE_AES, key.size() * 8, PSA_KEY_USAGE_DECRYPT, PSA_ALG_GCM, key.data(), key.size())) {
    return false;
  }
  // psa_aead_decrypt compares the tag in constant time and reports a mismatch
  // as PSA_ERROR_INVALID_SIGNATURE.
  plaintext.resize(sealed.size() - 16);
  std::uint8_t none = 0;
  std::size_t length = 0;
  const psa_status_t status =
      psa_aead_decrypt(aes.id(), PSA_ALG_GCM, nonce.data(), nonce.size(), bytesOf(aad), aad.size(), sealed.data(),
                       sealed.size(), plaintext.empty() ? &none : plaintext.data(), plaintext.size(), &length);
  if (status != PSA_SUCCESS || length != plaintext.size()) {
    mbedtls_platform_zeroize(plaintext.data(), plaintext.size());
    plaintext.clear();
    return false;
  }
  return true;
}

CryptoBytes p256GenerateKey() {
  PsaKey pair;
  if (!psaReady() || !pair.generate(kP256KeyPair, 256, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_DERIVE, PSA_ALG_ECDH)) {
    return {};
  }
  // PSA exports the public key as 0x04 || X || Y and the private key as the
  // big-endian scalar: together the X9.63 layout crypto_apple.mm produces.
  CryptoBytes key(97);
  std::size_t publicLength = 0;
  std::size_t privateLength = 0;
  if (psa_export_public_key(pair.id(), key.data(), 65, &publicLength) != PSA_SUCCESS || publicLength != 65 ||
      psa_export_key(pair.id(), key.data() + 65, 32, &privateLength) != PSA_SUCCESS || privateLength != 32) {
    mbedtls_platform_zeroize(key.data(), key.size());
    return {};
  }
  return key;
}

CryptoBytes p256SharedSecret(const CryptoBytes &privateKey, const CryptoBytes &peerPublicKey) {
  PsaKey mine;
  if (!psaReady() ||
      !mine.import(kP256KeyPair, 256, PSA_KEY_USAGE_DERIVE, PSA_ALG_ECDH, privateKey.data() + 65, 32)) {
    return {};
  }
  // psa_raw_key_agreement imports the peer's key with mbedtls_ecp_check_pubkey,
  // so a point that is not on the curve fails here.
  CryptoBytes secret(32);
  std::size_t length = 0;
  if (psa_raw_key_agreement(PSA_ALG_ECDH, mine.id(), peerPublicKey.data(), peerPublicKey.size(), secret.data(),
                            secret.size(), &length) != PSA_SUCCESS ||
      length != 32) {
    mbedtls_platform_zeroize(secret.data(), secret.size());
    return {};
  }
  return secret;
}

bool p256Supported() {
#if defined(PSA_WANT_ALG_ECDH) && defined(PSA_WANT_ECC_SECP_R1_256) && \
    defined(PSA_WANT_KEY_TYPE_ECC_KEY_PAIR_GENERATE)
  return psaReady();
#else
  return false;
#endif
}

#else

__attribute__((weak)) bool aesGcmSeal(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &plaintext,
                                      const CryptoBytes &aad, CryptoBytes &sealed) {
  sealed.assign(plaintext.begin(), plaintext.end());
  sealed.resize(plaintext.size() + 16);
  gea_crypto_aes_gcm_seal(key.data(), key.size(), nonce.data(), bytesOf(aad), aad.size(), sealed.data(),
                          plaintext.size(), sealed.data() + plaintext.size());
  return true;
}

__attribute__((weak)) bool aesGcmOpen(const CryptoBytes &key, const CryptoBytes &nonce, const CryptoBytes &sealed,
                                      const CryptoBytes &aad, CryptoBytes &plaintext) {
  const std::size_t length = sealed.size() - 16;
  plaintext.assign(sealed.begin(), sealed.begin() + static_cast<std::ptrdiff_t>(length));
  unsigned char none = 0;
  if (gea_crypto_aes_gcm_open(key.data(), key.size(), nonce.data(), bytesOf(aad), aad.size(),
                              length ? plaintext.data() : &none, length, sealed.data() + length) != 1) {
    plaintext.clear();
    return false;
  }
  return true;
}

__attribute__((weak)) CryptoBytes p256GenerateKey() { return {}; }

__attribute__((weak)) CryptoBytes p256SharedSecret(const CryptoBytes &, const CryptoBytes &) { return {}; }

__attribute__((weak)) bool p256Supported() { return false; }

#endif

}  // namespace crypto_platform
}  // namespace gea::host

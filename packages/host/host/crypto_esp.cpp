// SPDX-License-Identifier: Apache-2.0
// ESP-IDF platform hooks for the `Cryptography` host API (host/crypto.h): the
// hardware random number generator, and AES-GCM and P-256 key agreement through
// mbedTLS's PSA Crypto API (with the AES and GCM hardware where the sdkconfig
// enables it). The ESP32 targets compile this beside host/crypto.cpp, which
// defines no hooks on ESP-IDF, so the linker takes every hook from here.
//
// ESP-IDF counts the hardware RNG as a true RNG only while Wi-Fi or Bluetooth
// is running (or the bootloader's entropy source is re-enabled); otherwise
// its output, and so a key generated from it, is pseudo-random. PSA draws its
// randomness from the same generator (esp_hardware.c).
#if defined(ESP_PLATFORM)

#include "host/crypto.h"

#include "esp_random.h"
#include "mbedtls/platform_util.h"
#include "psa/crypto.h"

namespace gea::host::crypto_platform {
namespace {

// ESP-IDF initializes PSA at startup; psa_crypto_init() returns at once when
// it already ran.
bool psaReady() { return psa_crypto_init() == PSA_SUCCESS; }

const std::uint8_t *bytesOf(const CryptoBytes &bytes) {
  static const std::uint8_t none = 0;
  return bytes.empty() ? &none : bytes.data();
}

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

bool randomFill(std::uint8_t *bytes, std::size_t length) {
  esp_fill_random(bytes, length);
  return true;
}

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

}  // namespace gea::host::crypto_platform

#endif

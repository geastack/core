// SPDX-License-Identifier: Apache-2.0
// AES-GCM for the `Cryptography` host API (host/crypto.h) on hosts without a
// platform AEAD: BearSSL's GCM over its constant-time AES and GHASH
// (vendor/bearssl, unmodified upstream files). host/crypto.cpp calls the two
// functions below. Where it takes AES-GCM from mbedTLS instead, this file is
// empty: a program host keeps every function the framework archive defines.
//
// AES and GHASH are the implementations BearSSL's own TLS engine picks when it
// has no CPU-specific instructions (br_ssl_engine_set_default_aes_gcm): the
// 64-bit bitsliced AES and 64-bit GHASH on 64-bit targets, the 32-bit ones
// elsewhere. Only those are compiled, as part of this file.
#if !(defined(ESP_PLATFORM) && __has_include("psa/crypto.h"))

#include "../vendor/bearssl/inner.h"

#include "../vendor/bearssl/dec32le.c"
#include "../vendor/bearssl/enc32le.c"
#include "../vendor/bearssl/gcm.c"

#if BR_64
#include "../vendor/bearssl/aes_ct64.c"
#include "../vendor/bearssl/aes_ct64_ctr.c"
#include "../vendor/bearssl/aes_ct64_enc.c"
typedef br_aes_ct64_ctr_keys gea_crypto_aes_keys;
#define gea_crypto_aes_init br_aes_ct64_ctr_init
#else
#include "../vendor/bearssl/aes_ct.c"
#include "../vendor/bearssl/aes_ct_ctr.c"
#include "../vendor/bearssl/aes_ct_enc.c"
typedef br_aes_ct_ctr_keys gea_crypto_aes_keys;
#define gea_crypto_aes_init br_aes_ct_ctr_init
#endif

#if BR_LOMUL
#include "../vendor/bearssl/ghash_ctmul32.c"
#define gea_crypto_ghash br_ghash_ctmul32
#elif BR_64
#include "../vendor/bearssl/ghash_ctmul64.c"
#define gea_crypto_ghash br_ghash_ctmul64
#else
#include "../vendor/bearssl/ghash_ctmul.c"
#define gea_crypto_ghash br_ghash_ctmul
#endif

static void gea_crypto_wipe(void *data, size_t length) {
  volatile unsigned char *bytes = (volatile unsigned char *)data;
  while (length-- > 0) *bytes++ = 0;
}

static void gea_crypto_gcm_start(br_gcm_context *gcm, gea_crypto_aes_keys *keys, const unsigned char *key,
                                 size_t key_length, const unsigned char *nonce, const unsigned char *aad,
                                 size_t aad_length) {
  gea_crypto_aes_init(keys, key, key_length);
  br_gcm_init(gcm, &keys->vtable, &gea_crypto_ghash);
  br_gcm_reset(gcm, nonce, 12);
  br_gcm_aad_inject(gcm, aad, aad_length);
  br_gcm_flip(gcm);
}

// Encrypts `data` in place and writes the 16-byte tag. The caller has checked
// that the key is 16 or 32 bytes and the nonce 12, and passes non-null
// pointers even for empty buffers.
void gea_crypto_aes_gcm_seal(const unsigned char *key, size_t key_length, const unsigned char *nonce,
                             const unsigned char *aad, size_t aad_length, unsigned char *data, size_t length,
                             unsigned char *tag) {
  br_gcm_context gcm;
  gea_crypto_aes_keys keys;
  gea_crypto_gcm_start(&gcm, &keys, key, key_length, nonce, aad, aad_length);
  br_gcm_run(&gcm, 1, data, length);
  br_gcm_get_tag(&gcm, tag);
  gea_crypto_wipe(&gcm, sizeof gcm);
  gea_crypto_wipe(&keys, sizeof keys);
}

// Decrypts `data` in place and checks the 16-byte tag in constant time
// (br_gcm_check_tag). 1 when the tag verifies; otherwise 0, with `data` wiped.
int gea_crypto_aes_gcm_open(const unsigned char *key, size_t key_length, const unsigned char *nonce,
                            const unsigned char *aad, size_t aad_length, unsigned char *data, size_t length,
                            const unsigned char *tag) {
  br_gcm_context gcm;
  gea_crypto_aes_keys keys;
  gea_crypto_gcm_start(&gcm, &keys, key, key_length, nonce, aad, aad_length);
  br_gcm_run(&gcm, 0, data, length);
  const uint32_t valid = br_gcm_check_tag(&gcm, tag);
  gea_crypto_wipe(&gcm, sizeof gcm);
  gea_crypto_wipe(&keys, sizeof keys);
  if (!valid) gea_crypto_wipe(data, length);
  return valid ? 1 : 0;
}

#endif

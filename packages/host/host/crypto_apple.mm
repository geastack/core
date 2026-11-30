// SPDX-License-Identifier: Apache-2.0
// Apple platform hooks for the `Cryptography` host API (host/crypto.h): the
// system random source and P-256 key agreement from Security.framework.
#if defined(__APPLE__)

#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include "host/crypto.h"

__asm__(".linker_option \"-framework\", \"Security\"");

namespace gea::host::crypto_platform {
namespace {

CryptoBytes bytesOf(CFDataRef data) {
  if (!data) return {};
  const auto *start = CFDataGetBytePtr(data);
  return CryptoBytes(start, start + CFDataGetLength(data));
}

SecKeyRef keyOf(const CryptoBytes &bytes, CFStringRef keyClass) {
  NSData *data = [NSData dataWithBytes:bytes.data() length:bytes.size()];
  NSDictionary *attributes = @{
    (id)kSecAttrKeyType : (id)kSecAttrKeyTypeECSECPrimeRandom,
    (id)kSecAttrKeyClass : (__bridge id)keyClass,
    (id)kSecAttrKeySizeInBits : @256,
  };
  return SecKeyCreateWithData((__bridge CFDataRef)data, (__bridge CFDictionaryRef)attributes, nullptr);
}

}  // namespace

bool randomFill(std::uint8_t *bytes, std::size_t length) {
  return SecRandomCopyBytes(kSecRandomDefault, length, bytes) == errSecSuccess;
}

CryptoBytes p256GenerateKey() {
  NSDictionary *attributes = @{(id)kSecAttrKeyType : (id)kSecAttrKeyTypeECSECPrimeRandom, (id)kSecAttrKeySizeInBits : @256};
  SecKeyRef key = SecKeyCreateRandomKey((__bridge CFDictionaryRef)attributes, nullptr);
  if (!key) return {};
  // The private key's external representation is X9.63: 04 || X || Y || K.
  CFDataRef external = SecKeyCopyExternalRepresentation(key, nullptr);
  CFRelease(key);
  CryptoBytes bytes = bytesOf(external);
  if (external) CFRelease(external);
  return bytes.size() == 97 ? bytes : CryptoBytes{};
}

CryptoBytes p256SharedSecret(const CryptoBytes &privateKey, const CryptoBytes &peerPublicKey) {
  SecKeyRef mine = keyOf(privateKey, kSecAttrKeyClassPrivate);
  SecKeyRef theirs = keyOf(peerPublicKey, kSecAttrKeyClassPublic);
  CryptoBytes secret;
  if (mine && theirs) {
    CFDataRef shared = SecKeyCopyKeyExchangeResult(mine, kSecKeyAlgorithmECDHKeyExchangeStandard, theirs,
                                                   (__bridge CFDictionaryRef) @{}, nullptr);
    secret = bytesOf(shared);
    if (shared) CFRelease(shared);
  }
  if (mine) CFRelease(mine);
  if (theirs) CFRelease(theirs);
  return secret;
}

bool p256Supported() { return true; }

}  // namespace gea::host::crypto_platform

#endif

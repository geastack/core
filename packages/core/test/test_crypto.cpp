// SPDX-License-Identifier: Apache-2.0
// The portable `Cryptography` primitives (host/crypto.cpp) against published
// vectors: FIPS 180-4 SHA-256, RFC 4231 HMAC, RFC 5869 HKDF, SP 800-38A
// AES-CTR. P-256 runs where the platform provides it: an ECDH round trip.
#include "host/crypto.h"

#include <cstdio>
#include <string>

using gea::host::Cryptography;
using gea::host::CryptoBytes;

namespace {

int failures = 0;

CryptoBytes hex(const std::string &text) {
  CryptoBytes bytes;
  for (std::size_t index = 0; index + 1 < text.size(); index += 2) {
    bytes.push_back(static_cast<std::uint8_t>(std::stoi(text.substr(index, 2), nullptr, 16)));
  }
  return bytes;
}

CryptoBytes ascii(const std::string &text) { return CryptoBytes(text.begin(), text.end()); }

void expect(const char *name, const CryptoBytes &actual, const std::string &expected) {
  if (actual == hex(expected)) return;
  std::fprintf(stderr, "FAIL %s\n", name);
  failures++;
}

void check(const char *name, bool ok) {
  if (ok) return;
  std::fprintf(stderr, "FAIL %s\n", name);
  failures++;
}

}  // namespace

int main() {
  expect("sha256 abc", Cryptography.sha256(ascii("abc")),
         "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  expect("sha256 empty", Cryptography.sha256({}),
         "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  expect("sha256 two blocks",
         Cryptography.sha256(ascii("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  expect("hmac rfc4231 #1", Cryptography.hmacSha256(CryptoBytes(20, 0x0b), ascii("Hi There")),
         "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
  expect("hmac rfc4231 #6 long key",
         Cryptography.hmacSha256(CryptoBytes(131, 0xaa),
                                 ascii("Test Using Larger Than Block-Size Key - Hash Key First")),
         "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
  expect("hkdf rfc5869 #1",
         Cryptography.hkdfSha256(CryptoBytes(22, 0x0b), hex("000102030405060708090a0b0c"),
                                 hex("f0f1f2f3f4f5f6f7f8f9"), 42),
         "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
  const CryptoBytes counter = hex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
  const CryptoBytes plain = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
                                "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
  expect("aes-128-ctr sp800-38a", Cryptography.aesCtr(hex("2b7e151628aed2a6abf7158809cf4f3c"), counter, plain),
         "874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff"
         "5ae4df3edbd5d35e5b4f09020db03eab1e031dda2fbe03d1792170a0f3009cee");
  expect("aes-192-ctr sp800-38a",
         Cryptography.aesCtr(hex("8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b"), counter, plain),
         "1abc932417521ca24f2b0459fe7e6e0b090339ec0aa6faefd5ccc2c6f4ce8e94"
         "1e36b26bd1ebc670d1bd1d665620abf74f78a7f6d29809585a97daec58c6b050");
  expect("aes-256-ctr sp800-38a",
         Cryptography.aesCtr(hex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4"), counter, plain),
         "601ec313775789a5b7a7f504bbf3d228f443e3ca4d62b59aca84e990cacaf5c5"
         "2b0930daa23de94ce87017ba2d84988ddfc9c58db67aada613c2dd08457941a6");
  const CryptoBytes partial = Cryptography.aesCtr(hex("2b7e151628aed2a6abf7158809cf4f3c"), counter,
                                                  CryptoBytes(plain.begin(), plain.begin() + 20));
  expect("aes-ctr partial block", partial, "874d6191b620e3261bef6864990db6ce9806f66b");
  check("aes-ctr rejects bad key", Cryptography.aesCtr(CryptoBytes(15), counter, plain).empty());
  check("aes-ctr rejects bad counter", Cryptography.aesCtr(CryptoBytes(16), CryptoBytes(8), plain).empty());
  check("random bytes", Cryptography.randomBytes(32).size() == 32 &&
                            Cryptography.randomBytes(32) != Cryptography.randomBytes(32));

  if (Cryptography.p256Supported()) {
    const CryptoBytes alice = Cryptography.p256GenerateKey();
    const CryptoBytes bob = Cryptography.p256GenerateKey();
    check("p256 key shape", alice.size() == 97 && alice[0] == 0x04);
    const CryptoBytes alicePublic(alice.begin(), alice.begin() + 65);
    const CryptoBytes bobPublic(bob.begin(), bob.begin() + 65);
    const CryptoBytes one = Cryptography.p256SharedSecret(alice, bobPublic);
    const CryptoBytes two = Cryptography.p256SharedSecret(bob, alicePublic);
    check("p256 ecdh agrees", one.size() == 32 && one == two);
    check("p256 rejects short key", Cryptography.p256SharedSecret(CryptoBytes(32), bobPublic).empty());
  } else {
    check("p256 unsupported yields empty", Cryptography.p256GenerateKey().empty());
  }

  if (failures) return 1;
  std::printf("PASS crypto (sha256, hmac, hkdf, aes-ctr, random, p256=%s)\n",
              Cryptography.p256Supported() ? "yes" : "unsupported");
  return 0;
}

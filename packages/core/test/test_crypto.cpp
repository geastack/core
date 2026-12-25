// SPDX-License-Identifier: Apache-2.0
// The `Cryptography` primitives (host/crypto.h) against published vectors:
// FIPS 180-4 SHA-256, RFC 4231 HMAC, RFC 5869 HKDF, SP 800-38A AES-CTR, and
// AES-GCM from McGrew and Viega's GCM specification and NIST's CAVP. P-256 runs
// where the platform provides it: RFC 5903's ECDH vector, an off-curve peer
// and a round trip.
#include "host/crypto.h"

#include <cstdio>
#include <optional>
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

CryptoBytes concat(const CryptoBytes &first, const CryptoBytes &second) {
  CryptoBytes bytes = first;
  bytes.insert(bytes.end(), second.begin(), second.end());
  return bytes;
}

struct GcmVector {
  const char *name;
  const char *key;
  const char *nonce;
  const char *plaintext;
  const char *aad;
  const char *ciphertext;
  const char *tag;
};

// The 96-bit-IV cases of McGrew and Viega, "The Galois/Counter Mode of
// Operation (GCM)", revised May 31, 2005, Appendix B (test cases 1-4 are
// AES-128, 13-16 AES-256), and from NIST CAVP's gcmtestvectors.zip (CAVS 14.0)
// the first [PTlen = 0][AADlen = 128] vector of gcmEncryptExtIV128.rsp and
// gcmEncryptExtIV256.rsp and the first passing [PTlen = 128][AADlen = 128]
// vector of gcmDecrypt128.rsp and gcmDecrypt256.rsp.
const GcmVector kGcmVectors[] = {
    {"gcm mcgrew-viega #1", "00000000000000000000000000000000", "000000000000000000000000", "", "", "",
     "58e2fccefa7e3061367f1d57a4e7455a"},
    {"gcm mcgrew-viega #2", "00000000000000000000000000000000", "000000000000000000000000",
     "00000000000000000000000000000000", "", "0388dace60b6a392f328c2b971b2fe78", "ab6e47d42cec13bdf53a67b21257bddf"},
    {"gcm mcgrew-viega #3", "feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
     "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
     "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255",
     "",
     "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
     "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091473f5985",
     "4d5c2af327cd64a62cf35abd2ba6fab4"},
    {"gcm mcgrew-viega #4", "feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
     "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
     "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39",
     "feedfacedeadbeeffeedfacedeadbeefabaddad2",
     "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
     "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091",
     "5bc94fbc3221a5db94fae95ae7121a47"},
    {"gcm mcgrew-viega #13", "0000000000000000000000000000000000000000000000000000000000000000",
     "000000000000000000000000", "", "", "", "530f8afbc74536b9a963b4f1c4cb738b"},
    {"gcm mcgrew-viega #14", "0000000000000000000000000000000000000000000000000000000000000000",
     "000000000000000000000000", "00000000000000000000000000000000", "", "cea7403d4d606b6e074ec5d3baf39d18",
     "d0d1c8a799996bf0265b98b5d48ab919"},
    {"gcm mcgrew-viega #15", "feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308",
     "cafebabefacedbaddecaf888",
     "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
     "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255",
     "",
     "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa"
     "8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662898015ad",
     "b094dac5d93471bdec1a502270e3cc6c"},
    {"gcm mcgrew-viega #16", "feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308",
     "cafebabefacedbaddecaf888",
     "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
     "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39",
     "feedfacedeadbeeffeedfacedeadbeefabaddad2",
     "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa"
     "8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662",
     "76fc6ece0f4e1768cddf8853bb2d551b"},
    {"gcm cavp encrypt 128 empty plaintext", "77be63708971c4e240d1cb79e8d77feb", "e0e00f19fed7ba0136a797f3", "",
     "7a43ec1d9c0a5a78a0b16533a6213cab", "", "209fcc8d3675ed938e9c7166709dd946"},
    {"gcm cavp encrypt 256 empty plaintext", "78dc4e0aaf52d935c3c01eea57428f00ca1fd475f5da86a49c8dd73d68c8e223",
     "d79cf22d504cc793c3fb6c8a", "", "b96baa8c1c75a671bfb2d08d06be5f36", "", "3e5d486aa2e30b22e040b85723a06e76"},
    {"gcm cavp decrypt 128", "816e39070410cf2184904da03ea5075a", "32c367a3362613b27fc3e67e",
     "ecafe96c67a1646744f1c891f5e69427", "f2a30728ed874ee02983c294435d3c16", "552ebe012e7bcf90fcef712f8344e8f1",
     "ecaae9fc68276a45ab0ca3cb9dd9539f"},
    {"gcm cavp decrypt 256", "54e352ea1d84bfe64a1011096111fbe7668ad2203d902a01458c3bbd85bfce14",
     "df7c3bca00396d0c018495d9", "85fc3dfad9b5a8d3258e4fc44571bd3b", "7e968d71b50c1f11fd001f3fef49d045",
     "426e0efc693b7be1f3018db7ddbb7e4d", "ee8257795be6a1164d7e1d2d6cac77a7"},
};

// gcmDecrypt128.rsp and gcmDecrypt256.rsp: the first FAIL vector in each
// [PTlen = 128][AADlen = 128] group, given as ciphertext then tag.
const GcmVector kGcmForgeries[] = {
    {"gcm cavp decrypt 128 forgery", "867fc5d5476d5008f0703d81e3622255", "22945529dff947c3c9264df7", "",
     "261a9efd4f32bc3d07c115b4edcf8adf", "1c785025e5a2678e4b29b29276e395bb", "87fdf1261846164a950c37a3f2eea17d"},
    {"gcm cavp decrypt 256 forgery", "9a0343f850a6427120f764789ffec6d237447b898fbf51d2182f065d3861497d",
     "3deef6f453dd70d92143adcd", "", "dbb8226a624520863db6897017b2a4f8", "e93165935ac18e3a2845d15fe31a9286",
     "f5fc50d18766bc3d9e16dd136d45816b"},
};

void testAesGcm() {
  for (const GcmVector &vector : kGcmVectors) {
    const CryptoBytes key = hex(vector.key);
    const CryptoBytes nonce = hex(vector.nonce);
    const CryptoBytes plaintext = hex(vector.plaintext);
    const CryptoBytes aad = hex(vector.aad);
    const CryptoBytes sealed = concat(hex(vector.ciphertext), hex(vector.tag));
    const std::string name = vector.name;
    expect((name + " seal").c_str(), Cryptography.aesGcmSeal(key, nonce, plaintext, aad),
           std::string(vector.ciphertext) + vector.tag);
    const std::optional<CryptoBytes> opened = Cryptography.aesGcmOpen(key, nonce, sealed, aad);
    check((name + " open").c_str(), opened.has_value() && *opened == plaintext);
  }
  for (const GcmVector &vector : kGcmForgeries) {
    check(vector.name, !Cryptography.aesGcmOpen(hex(vector.key), hex(vector.nonce),
                                                 concat(hex(vector.ciphertext), hex(vector.tag)), hex(vector.aad))
                            .has_value());
  }

  // Test case 4 tampered: each part the tag covers, and the tag itself.
  const GcmVector &four = kGcmVectors[3];
  const CryptoBytes key = hex(four.key);
  const CryptoBytes nonce = hex(four.nonce);
  const CryptoBytes aad = hex(four.aad);
  const CryptoBytes sealed = concat(hex(four.ciphertext), hex(four.tag));
  CryptoBytes tamperedTag = sealed;
  tamperedTag.back() ^= 0x01;
  check("gcm rejects a tampered tag", !Cryptography.aesGcmOpen(key, nonce, tamperedTag, aad).has_value());
  CryptoBytes tamperedCiphertext = sealed;
  tamperedCiphertext[0] ^= 0x80;
  check("gcm rejects a tampered ciphertext", !Cryptography.aesGcmOpen(key, nonce, tamperedCiphertext, aad).has_value());
  CryptoBytes tamperedAad = aad;
  tamperedAad[0] ^= 0x01;
  check("gcm rejects tampered aad", !Cryptography.aesGcmOpen(key, nonce, sealed, tamperedAad).has_value());
  check("gcm rejects missing aad", !Cryptography.aesGcmOpen(key, nonce, sealed, {}).has_value());
  CryptoBytes otherNonce = nonce;
  otherNonce[11] ^= 0x01;
  check("gcm rejects another nonce", !Cryptography.aesGcmOpen(key, otherNonce, sealed, aad).has_value());

  // Test case 1 sealed nothing: the 16-byte tag alone opens to an empty
  // plaintext, and the same tag with one bit flipped is refused.
  const CryptoBytes emptySealed = hex(kGcmVectors[0].tag);
  const std::optional<CryptoBytes> empty =
      Cryptography.aesGcmOpen(CryptoBytes(16), CryptoBytes(12), emptySealed, {});
  check("gcm opens an empty plaintext", empty.has_value() && empty->empty());
  CryptoBytes emptyForged = emptySealed;
  emptyForged[0] ^= 0x01;
  check("gcm rejects a forged empty plaintext",
        !Cryptography.aesGcmOpen(CryptoBytes(16), CryptoBytes(12), emptyForged, {}).has_value());

  const CryptoBytes plaintext = hex(four.plaintext);
  check("gcm rejects a 24-byte key", Cryptography.aesGcmSeal(CryptoBytes(24), nonce, plaintext, aad).empty() &&
                                         !Cryptography.aesGcmOpen(CryptoBytes(24), nonce, sealed, aad).has_value());
  check("gcm rejects an 8-byte nonce", Cryptography.aesGcmSeal(key, CryptoBytes(8), plaintext, aad).empty() &&
                                           !Cryptography.aesGcmOpen(key, CryptoBytes(8), sealed, aad).has_value());
  check("gcm rejects a sealed input shorter than the tag",
        !Cryptography.aesGcmOpen(key, nonce, CryptoBytes(sealed.begin(), sealed.begin() + 15), aad).has_value());

  // Lengths around the block size, sealed and opened again.
  for (std::size_t length : {1, 15, 16, 17, 31, 33, 1000}) {
    CryptoBytes data(length);
    for (std::size_t index = 0; index < length; index++) data[index] = static_cast<std::uint8_t>(index * 7 + 3);
    const CryptoBytes roundKey = hex(kGcmVectors[7].key);
    const CryptoBytes roundSealed = Cryptography.aesGcmSeal(roundKey, nonce, data, aad);
    const std::optional<CryptoBytes> roundOpened = Cryptography.aesGcmOpen(roundKey, nonce, roundSealed, aad);
    check("gcm round trip", roundSealed.size() == length + 16 && roundOpened.has_value() && *roundOpened == data);
  }
}

// RFC 5903, section 8.1 (256-bit random ECP group): the initiator's private
// key i and public key (gix, giy), the responder's r and (grx, gry), and the
// shared secret girx.
const char *const kRfc5903I = "c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433";
const char *const kRfc5903Gi = "04"
                               "dad0b65394221cf9b051e1feca5787d098dfe637fc90b9ef945d0c3772581180"
                               "5271a0461cdb8252d61f1c456fa3e59ab1f45b33accf5f58389e0577b8990bb3";
const char *const kRfc5903R = "c6ef9c5d78ae012a011164acb397ce2088685d8f06bf9be0b283ab46476bee53";
const char *const kRfc5903Gr = "04"
                               "d12dfb5289c8d4f81208b70270398c342296970a0bccb74c736fc7554494bf63"
                               "56fbf3ca366cc23e8157854c13c58d6aac23f046ada30f8353e74f33039872ab";
const char *const kRfc5903Girx = "d6840f6b42f6edafd13116e0e12565202fef8e9ece7dce03812464d04b9442de";

void testP256() {
  const CryptoBytes initiator = concat(hex(kRfc5903Gi), hex(kRfc5903I));
  const CryptoBytes responder = concat(hex(kRfc5903Gr), hex(kRfc5903R));
  expect("p256 rfc5903 initiator", Cryptography.p256SharedSecret(initiator, hex(kRfc5903Gr)), kRfc5903Girx);
  expect("p256 rfc5903 responder", Cryptography.p256SharedSecret(responder, hex(kRfc5903Gi)), kRfc5903Girx);
  CryptoBytes offCurve = hex(kRfc5903Gr);
  offCurve.back() ^= 0x01;
  check("p256 rejects an off-curve peer", Cryptography.p256SharedSecret(initiator, offCurve).empty());
  CryptoBytes compressed = hex(kRfc5903Gr);
  compressed[0] = 0x02;
  check("p256 rejects a peer that is not uncompressed", Cryptography.p256SharedSecret(initiator, compressed).empty());

  const CryptoBytes alice = Cryptography.p256GenerateKey();
  const CryptoBytes bob = Cryptography.p256GenerateKey();
  check("p256 key shape", alice.size() == 97 && alice[0] == 0x04);
  const CryptoBytes alicePublic(alice.begin(), alice.begin() + 65);
  const CryptoBytes bobPublic(bob.begin(), bob.begin() + 65);
  const CryptoBytes one = Cryptography.p256SharedSecret(alice, bobPublic);
  const CryptoBytes two = Cryptography.p256SharedSecret(bob, alicePublic);
  check("p256 ecdh agrees", one.size() == 32 && one == two);
  // A generated key against the RFC's: both of its halves are consistent.
  const CryptoBytes mixed = Cryptography.p256SharedSecret(alice, hex(kRfc5903Gr));
  check("p256 generated key agrees with rfc5903",
        mixed.size() == 32 && mixed == Cryptography.p256SharedSecret(responder, alicePublic));
  check("p256 rejects short key", Cryptography.p256SharedSecret(CryptoBytes(32), bobPublic).empty());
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
  testAesGcm();

  if (Cryptography.p256Supported()) {
    testP256();
  } else {
    check("p256 unsupported yields empty", Cryptography.p256GenerateKey().empty());
  }

  if (failures) return 1;
  std::printf("PASS crypto (sha256, hmac, hkdf, aes-ctr, aes-gcm, random, p256=%s)\n",
              Cryptography.p256Supported() ? "yes" : "unsupported");
  return 0;
}

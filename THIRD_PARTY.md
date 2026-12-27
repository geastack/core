# Third-Party Notices

This repository vendors a small amount of third-party source so the engine
and host build reproducibly without fetching those sources at build time.

Unless a file says otherwise, code outside `packages/engine/vendor/` and
`packages/host/vendor/` is licensed under the GNU General Public License
version 3 only. Vendored third-party files keep their original copyright
notices and licence terms.

## stb_image

- Path: `packages/engine/vendor/stb/stb_image.h`
- Upstream: https://github.com/nothings/stb
- Licence: public domain or MIT, as stated in the file.

## stb_truetype

- Path: `packages/engine/vendor/stb/stb_truetype.h`
- Upstream: https://github.com/nothings/stb
- Licence: public domain or MIT, as stated in the file.

## AnimatedGIF

- Path: `packages/engine/vendor/AnimatedGIF/`
- Upstream: https://github.com/bitbank2/AnimatedGIF
- Licence: Apache-2.0, as stated in the files.

## BearSSL

- Path: `packages/host/vendor/bearssl/`
- Upstream: https://www.bearssl.org/git/BearSSL, commit
  7bea48e5e850ab4cafbe68d3765cdaba13a86d6f
- Licence: MIT, as stated in the files and `LICENSE.txt`.
- The files are unmodified. They come from upstream's `inc/`, `src/inner.h`,
  `src/config.h`, `src/symcipher/aes_ct*.c`, `src/hash/ghash_ctmul*.c`,
  `src/aead/gcm.c` and `src/codec/{dec,enc}32le.c`, and sit in one directory so
  their quoted includes resolve without an include flag.
  `packages/host/host/crypto_bearssl.c` includes the ones it uses.

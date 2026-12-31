#!/usr/bin/env bash
# fetchUploadFileAsync's request: URL parsing (http, https, any port), the
# request head (method, extra headers, exact Content-Length), the init an
# app's record lowers to, and the desktop upload through the fetch backend.
set -euo pipefail
cd "$(dirname "$0")/../../.."
source packages/core/test/test-env.sh
gea_require_plugin_build
out="$PWD/packages/geatsc-plugin-gea/dist" # the plugin package's normal build output
export TMPDIR="$out"
source packages/core/test/native-host.sh
"${CXX:-clang++}" -std=c++20 -pthread -fsanitize=address,undefined \
  -ffunction-sections "${GEA_HOST_LINK_GC[@]}" ${GEA_HOST_CXXFLAGS[@]+"${GEA_HOST_CXXFLAGS[@]}"} \
  -Ipackages/host/include -Ipackages/core/include \
  packages/core/test/test_fetch_upload.cpp packages/host/host/fetch.cpp -o "$out/test_fetch_upload"
rm -rf "$out/fetch-upload-files"
mkdir -p "$out/fetch-upload-files"
"$out/test_fetch_upload" "$(gea_native_path "$out/fetch-upload-files")"
rm -rf "$out/fetch-upload-files"

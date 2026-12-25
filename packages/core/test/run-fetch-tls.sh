#!/usr/bin/env bash
# fetch's TLS session resumption: the upload's session cache (one entry per
# host:port, one connection at a time), the origin two URLs must share to share
# a session, where a redirect's Location points, and the connect gate held
# only while a new connection connects (host/fetch_tls.h).
set -euo pipefail
cd "$(dirname "$0")/../../.."
source packages/core/test/test-env.sh
gea_require_plugin_build
out="$PWD/packages/geatsc-plugin-gea/dist" # the plugin package's normal build output
source packages/core/test/native-host.sh
"${CXX:-clang++}" -std=c++20 -pthread -fsanitize=address,undefined \
  ${GEA_HOST_CXXFLAGS[@]+"${GEA_HOST_CXXFLAGS[@]}"} \
  -Ipackages/host/include packages/core/test/test_fetch_tls.cpp -o "$out/test_fetch_tls"
"$out/test_fetch_tls"

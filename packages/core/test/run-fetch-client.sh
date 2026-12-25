#!/usr/bin/env bash
# fetch's ESP32 path (host/fetch.cpp) on the esp_http_client handle a task
# keeps: every request goes out as a new handle would send it, whatever the
# handle sent before, while the connection and the TLS session are reused. The
# ESP-IDF calls are stand-ins (fixtures/esp-http-client,
# fake_idf_http_client.cpp), so it runs on the desktop.
set -euo pipefail
cd "$(dirname "$0")/../../.."
source packages/core/test/test-env.sh
gea_require_plugin_build
out="$PWD/packages/geatsc-plugin-gea/dist" # the plugin package's normal build output
source packages/core/test/native-host.sh
"${CXX:-clang++}" -std=c++20 -pthread -fsanitize=address,undefined \
  -ffunction-sections "${GEA_HOST_LINK_GC[@]}" ${GEA_HOST_CXXFLAGS[@]+"${GEA_HOST_CXXFLAGS[@]}"} \
  -DESP_PLATFORM -DCONFIG_ESP_TLS_CLIENT_SESSION_TICKETS -DGEA_EMBEDDED_ENABLE_HTTPS=1 \
  -Ipackages/core/test/fixtures/esp-http-client -Ipackages/host/include -Ipackages/core/include \
  packages/core/test/test_fetch_client.cpp packages/core/test/fake_idf_http_client.cpp \
  packages/host/host/fetch.cpp -o "$out/test_fetch_client"
"$out/test_fetch_client"

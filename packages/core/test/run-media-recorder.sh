#!/usr/bin/env bash
# MediaRecorder.start(timeslice) in memory: chunk sizes, the streaming WAV
# header, the tail at stop(), dropped samples and Worker delivery; and a
# recorder with a path still writing its file.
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
  packages/core/test/test_media_recorder_chunks.cpp packages/host/host/media.cpp \
  packages/host/host/worker.cpp -o "$out/test_media_recorder_chunks"
rm -rf "$out/media-recorder-files"
mkdir -p "$out/media-recorder-files"
"$out/test_media_recorder_chunks" "$(gea_native_path "$out/media-recorder-files")"
rm -rf "$out/media-recorder-files"

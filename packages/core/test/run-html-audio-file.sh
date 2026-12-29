#!/usr/bin/env bash
# HTMLAudioElement file playback (currentTime, seek, duration, paused/ended)
# against a fake platform file player, plus the TypeScript lowering of those
# members to the native element.
set -euo pipefail
cd "$(dirname "$0")/../../.."
source packages/core/test/test-env.sh
gea_require_plugin_build
out="$PWD/packages/geatsc-plugin-gea/dist" # the plugin package's normal build output
export TMPDIR="$out"
source packages/core/test/native-host.sh
"${CXX:-clang++}" -std=c++20 -fsanitize=address,undefined -ffunction-sections "${GEA_HOST_LINK_GC[@]}" ${GEA_HOST_CXXFLAGS[@]+"${GEA_HOST_CXXFLAGS[@]}"} \
  -Ipackages/host/include -Ipackages/core/include -Ipackages/engine -Ipackages/engine/ui -Ipackages/elements/ui \
  packages/core/test/test_html_audio_file.cpp packages/host/host/audio.cpp packages/host/host/media.cpp packages/host/host/worker.cpp \
  -o "$out/test_html_audio_file"
"$out/test_html_audio_file"

# The members lower to the native element's own accessors, never gea::Value.
GEATSC2_GEA_PLUGIN="$out/host-shims" node "$GEA_COMPILER_CLI" compile \
  packages/core/test/test_html_audio_lowering.ts --out-dir "$out" --plugin "$out/index.js"
emitted="$out/test_html_audio_lowering.cpp"
for pattern in '\.currentTime()' '\.setCurrentTime(' '\.duration()' '\.ended()' '\.paused()'; do
  grep -q "$pattern" "$emitted" || { echo "missing $pattern in $emitted" >&2; exit 1; }
done
if grep -n 'gea::Value' "$emitted" | grep -iE 'audio|currentTime|duration|ended'; then
  echo "HTMLAudioElement members boxed into gea::Value" >&2
  exit 1
fi
echo "html audio file lowering: ok"

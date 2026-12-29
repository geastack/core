#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build/gea-lottie-example-pipeline"
CXX_BIN="${CXX:-clang++}"

source "$ROOT/packages/core/test/test-env.sh"
gea_require_plugin_build
source "$ROOT/packages/core/test/native-test-common.sh"
gea_require_app_project

mkdir -p "$BUILD_DIR"

node "$ROOT/packages/core/scripts/build-gea-vite-geatsc.mjs" \
  --app-dir "$GEA_APP_PROJECT/apps/lottie-jsx" \
  --out-dir "$BUILD_DIR" \
  --entry "index.tsx" \
  --gea-embedded-compat \
  --gea-ir-backend \
  --allow-any \
  --geatsc-gea-plugin "$GEA_TEST_PLUGIN_DIST/index.js"

# The real image host: it serves the embedded compiled programs to <lottie>.
gea_build_native_test \
  "$BUILD_DIR" \
  "$BUILD_DIR/gea-lottie-example-test" \
  "$ROOT/packages/core/test/test_gea_lottie_example_main.cpp" \
  "$ROOT/packages/host/host/image.cpp" \
  -DGEA_NATIVE_TEST_REAL_IMAGE_HOST=1

"$BUILD_DIR/gea-lottie-example-test"

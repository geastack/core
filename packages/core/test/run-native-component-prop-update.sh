#!/usr/bin/env bash
set -euo pipefail
export GEA_NATIVE_JOBS="${GEA_NATIVE_JOBS:-2}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
source "$ROOT/packages/core/test/test-env.sh"
gea_require_plugin_build
BUILD_DIR="$ROOT/packages/core/test/.build/native-component-prop-update"
CXX_BIN="${CXX:-clang++}"
: "${GEA_COMPILER_CLI:?Set GEA_COMPILER_CLI to the actual shared compiler dist/cli.js}"
node "$GEA_COMPILER_CLI" compile "$ROOT/packages/core/test/native-component-prop-update.tsx" --out-dir "$BUILD_DIR" --project "$ROOT/packages/core/test/tsconfig-native-component-prop-update.json" --plugin "$ROOT/packages/geatsc-plugin-gea/dist/index.js"
# The invocation must become the element it builds; a whole-subtree re-run is the defect.
if grep -q "reactiveNodeApply" "$BUILD_DIR"/*.cpp; then
  echo "FAIL BracketButton still re-renders its whole subtree on a prop change (reactiveNodeApply emitted)" >&2
  exit 1
fi
source "$ROOT/packages/core/test/native-test-common.sh"
gea_build_native_test "$BUILD_DIR" "$BUILD_DIR/native-component-prop-update" "$ROOT/packages/core/test/test_native_component_prop_update.cpp"
"$BUILD_DIR/native-component-prop-update"

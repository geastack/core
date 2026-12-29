#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
exec "$ROOT/packages/core/test/run-gea-native-app-pipeline.sh" \
  "gea-spread-props-pipeline" \
  "$ROOT/packages/core/test/fixtures/gea-spread-props" \
  "index.tsx" \
  "packages/core/test/test_gea_spread_props_main.cpp"

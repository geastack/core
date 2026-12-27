#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
exec "$ROOT/packages/core/test/run-gea-native-app-pipeline.sh" \
  "gea-row-item-write-pipeline" \
  "$ROOT/packages/core/test/fixtures/gea-row-item-write" \
  "index.tsx" \
  "packages/core/test/test_gea_row_item_write_main.cpp"

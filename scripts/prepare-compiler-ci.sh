#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root/packages/geatsc-plugin-gea"
npm ci --ignore-scripts
npm run build
echo "GEA_CORE=$root/packages/core" >> "$GITHUB_ENV"
echo "GEA_CORE_ROOT=$root" >> "$GITHUB_ENV"

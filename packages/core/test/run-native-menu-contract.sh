#!/usr/bin/env bash
# Menu, MenuItem and MenuBar.setMenu (runtime/menu.ts, runtime/host.ts)
# compiled by geatsc and run against a recording fake menu platform: shortcut
# parsing, setters that cross to native only on change, clicks deferred to the
# frame, onClick reassignment, destroy() from inside a click, and the unmount
# discard.
set -euo pipefail
[[ $# == 0 ]] || { echo 'No arguments' >&2;exit 2; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
source "$ROOT/packages/core/test/test-env.sh"
gea_require_plugin_build
BUILD_DIR="$ROOT/dist/native-menu-contract"
CXX_BIN="${CXX:-clang++}"
export GEA_NATIVE_JOBS="${GEA_NATIVE_JOBS:-2}"
: "${GEA_COMPILER_CLI:?Set GEA_COMPILER_CLI to the actual shared compiler dist/cli.js}"
node "$GEA_COMPILER_CLI" compile "$ROOT/packages/core/test/native-menu-contract.ts" --out-dir "$BUILD_DIR" --project "$ROOT/packages/core/test/tsconfig-native-menu.json" --plugin "$ROOT/packages/geatsc-plugin-gea/dist/index.js"
# Typed objects lower natively: the Menu and MenuItem class structs, and every
# native menu call, carry no boxed dynamic value.
generated="$(cat "$BUILD_DIR/geatsc-sources.txt")"
classes="$(awk '/^struct gea_class_decl_[A-Za-z0-9_]+ final \{/{block=$0; inside=1; next} inside{block=block "\n" $0; if ($0 == "};") {inside=0; if (block ~ /labelValue/ || block ~ /ArrayObject<gea::Ref<gea_class_decl/) print block}}' $generated)"
[[ "$classes" == *labelValue* && "$classes" == *clickValue* ]] || { echo 'native-menu-contract: FAIL (Menu/MenuItem class structs not found)' >&2; exit 1; }
if grep -q 'gea::Value\|gea_cpp_value' <<<"$classes" || grep 'gea::host::Menu\(Bar\)\?\.' $generated | grep -q 'gea::Value\|gea_cpp_value'; then
  echo 'native-menu-contract: FAIL (Menu/MenuItem lowered through a boxed value)' >&2
  exit 1
fi
source "$ROOT/packages/core/test/native-test-common.sh"
gea_build_native_test "$BUILD_DIR" "$BUILD_DIR/native-menu-contract-test" "$ROOT/packages/core/test/test_native_menu_contract.cpp" \
  "$ROOT/packages/host/host/menu.cpp" "$ROOT/packages/host/host/menu_bar.cpp"
expected='item 1 '\''Start Recording'\'' key=r mods=3 role=
item 2 '\''Low'\'' key= mods=0 role=
setChecked 2 true
item 3 '\''High'\'' key= mods=0 role=
setEnabled 3 false
create 4
append 4 2
append 4 3
item 5 '\''Quality'\'' key= mods=0 role=
setSymbol 5 dial.medium
setSubmenu 5 4
item 6 '\''Open'\'' key=enter mods=4 role=
separator 7
item 8 '\''Quit Casey'\'' key=q mods=1 role=quit
create 9
append 9 6
append 9 7
append 9 1
append 9 5
append 9 8
menuBar.setMenu 9
items 5 Start Recording true
create 10
item 11 '\''Self destruct'\'' key= mods=0 role=
append 10 11
-- nothing clicked
-- record clicked
record clicked true
setLabel 1 '\''Stop Recording'\''
setChecked 1 true
setVisible 5 false
-- record clicked again
record clicked false
setLabel 1 '\''Start Recording'\''
setChecked 1 false
setVisible 5 true
-- open clicked
open clicked 1
-- record clicked after the handler swap
second handler
-- open clicked again
open clicked 2
fired without handler
-- record clicked with no handler
-- quit clicked
-- self destruct clicked twice
destroying 1
release 11
release 10
destroyed 0
menuBar.setMenu -1
-- click discarded by unmount
ok'
actual="$("$BUILD_DIR/native-menu-contract-test")"
if [[ "$actual" != "$expected" ]]; then
  diff <(printf '%s\n' "$expected") <(printf '%s\n' "$actual") >&2 || true
  echo 'native-menu-contract: FAIL' >&2
  exit 1
fi
echo 'native-menu-contract: PASS'

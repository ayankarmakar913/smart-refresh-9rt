#!/usr/bin/env sh
set -eu

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
STAGE="$ROOT_DIR/dist/stage"
OUT_ZIP="$ROOT_DIR/dist/SmartRefresh9RT-v1.0.0.zip"

rm -rf "$STAGE" "$OUT_ZIP"
mkdir -p "$STAGE/bin" "$STAGE/webroot"

clang -O2 -Wall -Wextra -Werror "$ROOT_DIR/src/smart_refreshd.c" -ldl -o "$STAGE/bin/smart_refreshd"
llvm-strip "$STAGE/bin/smart_refreshd"

cp "$ROOT_DIR/scripts/rrctl" "$STAGE/bin/rrctl"
cp "$ROOT_DIR/scripts/module.prop" "$STAGE/module.prop"
cp "$ROOT_DIR/scripts/customize.sh" "$STAGE/customize.sh"
cp "$ROOT_DIR/scripts/service.sh" "$STAGE/service.sh"
cp "$ROOT_DIR/scripts/action.sh" "$STAGE/action.sh"
cp "$ROOT_DIR/scripts/uninstall.sh" "$STAGE/uninstall.sh"
cp "$ROOT_DIR/webroot/"* "$STAGE/webroot/"

chmod 644 "$STAGE/module.prop" "$STAGE/webroot/"*
chmod 755 "$STAGE/customize.sh" "$STAGE/service.sh" "$STAGE/action.sh" "$STAGE/uninstall.sh" \
          "$STAGE/bin/smart_refreshd" "$STAGE/bin/rrctl"

(
  cd "$STAGE"
  zip -9r "$OUT_ZIP" \
    module.prop \
    customize.sh \
    service.sh \
    action.sh \
    uninstall.sh \
    bin \
    webroot
)

rm -rf "$STAGE"
echo "Built module zip: $OUT_ZIP"
ls -lh "$OUT_ZIP"

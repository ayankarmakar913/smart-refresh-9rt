#!/usr/bin/env sh
set -eu

ROOT="$(cd "$(dirname "$0")" && pwd)"
ANDROID_JAR="${ANDROID_JAR:-$ROOT/android.jar}"
BUILD="$ROOT/build"
DIST="$ROOT/dist"
KEYSTORE="${KEYSTORE:-$ROOT/.debug.keystore}"
OUT_APK="$DIST/SmartRefresh9RT-LSPosed-v1.6.0.apk"

if [ ! -f "$ANDROID_JAR" ]; then
  echo "ERROR: android.jar not found at $ANDROID_JAR" >&2
  echo "Download API 35 android.jar and run: ANDROID_JAR=/path/to/android.jar sh build.sh" >&2
  exit 1
fi

rm -rf "$BUILD"
mkdir -p "$BUILD/stubs_cls" "$BUILD/app_cls" "$BUILD/dex" "$DIST"

# 1. Compile Xposed compile-only stubs (NOT bundled into APK)
javac --release 11 -cp "$ANDROID_JAR" -d "$BUILD/stubs_cls" \
  $(find "$ROOT/stubs" -name '*.java')

# 2. Compile module sources against android.jar + stubs
javac --release 11 -Xlint:all -cp "$ANDROID_JAR:$BUILD/stubs_cls" -d "$BUILD/app_cls" \
  $(find "$ROOT/src" -name '*.java')

# 3. Compile resources and link base APK with aapt2
aapt2 compile --dir "$ROOT/res" -o "$BUILD/res_compiled.zip"
aapt2 link \
  -I "$ANDROID_JAR" \
  --manifest "$ROOT/AndroidManifest.xml" \
  -A "$ROOT/assets" \
  -o "$BUILD/unsigned.apk" \
  "$BUILD/res_compiled.zip"

# 4. Dex ONLY module classes (never Xposed stubs!)
d8 --min-api 31 --lib "$ANDROID_JAR" --classpath "$BUILD/stubs_cls" \
  --output "$BUILD/dex" \
  $(find "$BUILD/app_cls" -name '*.class')

# 5. Add classes.dex to APK
(
  cd "$BUILD/dex"
  zip -u "$BUILD/unsigned.apk" classes.dex
)

# 6. Generate persistent local signing key once (not committed to git)
if [ ! -f "$KEYSTORE" ]; then
  keytool -genkeypair \
    -keystore "$KEYSTORE" \
    -storepass android \
    -keypass android \
    -alias sr9rt \
    -keyalg RSA \
    -keysize 2048 \
    -validity 10000 \
    -dname "CN=SmartRefresh9RT,O=Local,C=IN" >/dev/null 2>&1
fi

# 7. Sign APK (v3 scheme)
rm -f "$OUT_APK"
apksigner sign \
  --ks "$KEYSTORE" \
  --ks-pass pass:android \
  --key-pass pass:android \
  --out "$OUT_APK" \
  "$BUILD/unsigned.apk"

apksigner verify "$OUT_APK"
ls -lh "$OUT_APK"

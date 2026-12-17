#!/usr/bin/env bash
# Offline reproducible APK builder using Android SDK command-line tools.
# Produces a signed, zipaligned APK ready to install on Android 8+ (Xiaomi HyperOS).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
APP_DIR="$SCRIPT_DIR/app/src/main"
BUILD_DIR="$SCRIPT_DIR/build-cli"
DIST_DIR="$SCRIPT_DIR/../dist"

SDK="${ANDROID_HOME:-/opt/android-sdk}"
BUILD_TOOLS="$SDK/build-tools/35.0.0"
PLATFORM="$SDK/platforms/android-35/android.jar"

[ -d "$BUILD_TOOLS" ] || BUILD_TOOLS="$(ls -d "$SDK"/build-tools/* | sort -V | tail -n 1)"
[ -f "$PLATFORM" ] || PLATFORM="$(ls "$SDK"/platforms/android-*/android.jar | sort -V | tail -n 1)"

rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR/res_flat" "$BUILD_DIR/gen" "$BUILD_DIR/classes" "$BUILD_DIR/dex" "$DIST_DIR"

echo "[1/5] Compiling resources with aapt2..."
"$BUILD_TOOLS/aapt2" compile --dir "$APP_DIR/res" -o "$BUILD_DIR/res.zip"

echo "[2/5] Linking resources & generating R.java..."
"$BUILD_TOOLS/aapt2" link \
    -o "$BUILD_DIR/unsigned.apk" \
    -I "$PLATFORM" \
    --manifest "$APP_DIR/AndroidManifest.xml" \
    --java "$BUILD_DIR/gen" \
    --min-sdk-version 26 \
    --target-sdk-version 35 \
    "$BUILD_DIR/res.zip"

echo "[3/5] Compiling Java sources..."
javac -source 11 -target 11 \
    -classpath "$PLATFORM" \
    -d "$BUILD_DIR/classes" \
    "$BUILD_DIR/gen/com/mpcekran/app/R.java" \
    "$APP_DIR"/java/com/mpcekran/app/*.java

echo "[4/5] Converting bytecode to DEX with d8..."
"$BUILD_TOOLS/d8" \
    --min-api 26 \
    --lib "$PLATFORM" \
    --output "$BUILD_DIR/dex" \
    "$BUILD_DIR"/classes/com/mpcekran/app/*.class

(cd "$BUILD_DIR/dex" && zip -q "$BUILD_DIR/unsigned.apk" classes.dex)

echo "[5/5] Aligning & signing APK..."
"$BUILD_TOOLS/zipalign" -f 4 "$BUILD_DIR/unsigned.apk" "$BUILD_DIR/aligned.apk"

KEYSTORE="$SCRIPT_DIR/mpc-ekran-debug.jks"
if [ ! -f "$KEYSTORE" ]; then
    keytool -genkeypair -v \
        -keystore "$KEYSTORE" \
        -storepass mpcekran123 \
        -keypass mpcekran123 \
        -alias mpcekran \
        -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=MPC Ekran, OU=Audio, O=MPC-Ekran, L=Zagreb, C=HR" >/dev/null 2>&1
fi

OUT_APK="$DIST_DIR/MPC-Ekran-v1.0.apk"
"$BUILD_TOOLS/apksigner" sign \
    --ks "$KEYSTORE" \
    --ks-key-alias mpcekran \
    --ks-pass pass:mpcekran123 \
    --key-pass pass:mpcekran123 \
    --out "$OUT_APK" \
    "$BUILD_DIR/aligned.apk"

"$BUILD_TOOLS/apksigner" verify "$OUT_APK"
ls -lh "$OUT_APK"

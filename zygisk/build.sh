#!/usr/bin/env bash
# Builds the EasySpoof Zygisk module into a flashable Magisk/KernelSU zip (Linux/macOS).
# Needs: Android NDK r26+, Android SDK (platforms;android-34, build-tools;34.0.0), JDK 17+, zip.
#   export ANDROID_NDK_HOME=/path/to/ndk/26.x   ANDROID_SDK_ROOT=/path/to/sdk
#   ./zygisk/build.sh   ->   zygisk/dist/EasySpoof-Zygisk-<version>.zip
set -euo pipefail

proj="$(cd "$(dirname "$0")" && pwd)"
SDK="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-}}"
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
[ -x "$NDK/ndk-build" ] || { echo "ndk-build not found: set ANDROID_NDK_HOME"; exit 1; }
[ -n "$SDK" ] || { echo "set ANDROID_SDK_ROOT"; exit 1; }

android_jar="$SDK/platforms/android-34/android.jar"
d8="$SDK/build-tools/34.0.0/d8"
[ -f "$android_jar" ] || { echo "missing $android_jar"; exit 1; }
[ -x "$d8" ] || { echo "missing $d8"; exit 1; }

echo "==> ndk-build"
"$NDK/ndk-build" NDK_PROJECT_PATH="$proj" APP_BUILD_SCRIPT="$proj/jni/Android.mk" \
  NDK_APPLICATION_MK="$proj/jni/Application.mk" -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"

echo "==> javac + d8 (spoof.dex)"
rm -rf "$proj/build/dexclasses" "$proj/build/dex"
mkdir -p "$proj/build/dexclasses" "$proj/build/dex"
javac -source 8 -target 8 -Xlint:-options -cp "$android_jar" -d "$proj/build/dexclasses" \
  $(find "$proj/module/java" -name '*.java')
"$d8" --min-api 26 --lib "$android_jar" --output "$proj/build/dex" \
  $(find "$proj/build/dexclasses" -name '*.class')

ver="$(grep -E '^version=' "$proj/module/module.prop" | cut -d= -f2)"
stage="$proj/dist/stage"; dist="$proj/dist"
rm -rf "$stage"; mkdir -p "$stage/zygisk" "$stage/META-INF/com/google/android"

echo "==> staging"
cp "$proj/module/"{module.prop,customize.sh,targets.txt} "$stage/"
cp "$proj/module/META-INF/com/google/android/"{update-binary,updater-script} "$stage/META-INF/com/google/android/"
cp "$proj/libs/arm64-v8a/libeasyspoof.so" "$stage/zygisk/arm64-v8a.so"
cp "$proj/libs/x86_64/libeasyspoof.so"    "$stage/zygisk/x86_64.so"
cp "$proj/module/liblsplant_arm64.so" "$proj/module/liblsplant_x86_64.so" "$stage/"
cp "$proj/build/dex/classes.dex" "$stage/spoof.dex"

[ -f "$stage/module.prop" ] || { echo "module.prop missing in stage"; exit 1; }
zip_out="$dist/EasySpoof-Zygisk-$ver.zip"
rm -f "$zip_out"
( cd "$stage" && zip -r -X -9 "$zip_out" . )
echo "==> done: $zip_out"

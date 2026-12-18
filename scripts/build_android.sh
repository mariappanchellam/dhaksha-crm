#!/usr/bin/env bash
# Builds the Android app (APK) of the Dhaksha CRM application.
#   export ANDROID_SDK_ROOT=... ANDROID_NDK_ROOT=... JAVA_HOME=...
#   QT_ANDROID=~/Qt/6.11.1/android_arm64_v8a QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_android.sh [version-code]
# An APK installs only when it is signed. Set QT_ANDROID_KEYSTORE_PATH, QT_ANDROID_KEYSTORE_ALIAS and
# QT_ANDROID_KEYSTORE_STORE_PASS (and keep that keystore safe, outside the repository: an update must be
# signed with the same key). Without them the result is an unsigned APK.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${QT_ANDROID:?Set QT_ANDROID to the Qt Android kit, e.g. ~/Qt/6.11.1/android_arm64_v8a}"
: "${QT_DESKTOP:?Set QT_DESKTOP to the matching desktop Qt kit}"
: "${ANDROID_SDK_ROOT:?Set ANDROID_SDK_ROOT}"
: "${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT}"
VERSION_CODE="${1:-1}"
BUILD="${BUILD_DIR:-$ROOT/build/android}"
SIGN=OFF; [ -n "${QT_ANDROID_KEYSTORE_PATH:-}" ] && SIGN=ON
"$QT_ANDROID/bin/qt-cmake" -S "$ROOT/app" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DQT_HOST_PATH="$QT_DESKTOP" -DANDROID_SDK_ROOT="$ANDROID_SDK_ROOT" -DANDROID_NDK_ROOT="$ANDROID_NDK_ROOT" \
    -DQT_ANDROID_SIGN_APK=$SIGN -DCRM_APP_VERSION_CODE="$VERSION_CODE" ${EXTRA_CMAKE_ARGS:-}
# Gradle downloads its plug-ins from the internet; retry when the download server is busy.
for attempt in 1 2 3 4; do
    cmake --build "$BUILD" && break
    [ "$attempt" = 4 ] && exit 1
    echo "Build attempt $attempt failed, retrying in $((attempt * 30)) s ..."; sleep $((attempt * 30))
done
echo
find "$BUILD/android-build/build/outputs/apk" -name "*.apk"

#!/usr/bin/env bash
# 本机打 AIMS 客户端（macOS / Linux）。./build-client.sh [--android] [--dev]
set -euo pipefail
cd "$(dirname "$0")"
command -v node >/dev/null || { echo "缺少 Node.js 20+"; exit 1; }
command -v cargo >/dev/null || { echo "缺少 Rust：https://rustup.rs/"; exit 1; }
if [ "$(uname)" = Linux ] && ! pkg-config --exists webkit2gtk-4.1 2>/dev/null; then
  echo "缺少 webkit2gtk：sudo apt install libwebkit2gtk-4.1-dev libayatana-appindicator3-dev librsvg2-dev patchelf"; exit 1
fi
[ -f package-lock.json ] && npm ci --no-audit --no-fund || npm install --no-audit --no-fund
if [ "${1:-}" = --android ]; then
  : "${ANDROID_HOME:?需要 ANDROID_HOME}"
  export NDK_HOME="${NDK_HOME:-$(ls -d "$ANDROID_HOME"/ndk/* | sort -V | tail -1)}"
  rustup target add aarch64-linux-android armv7-linux-androideabi x86_64-linux-android i686-linux-android
  [ -d src-tauri/gen/android ] || npm run android:init
  node scripts/android-cleartext.mjs
  [ "${2:-}" = --dev ] && npm run android:dev || npm run android:build
  find src-tauri/gen/android/app/build/outputs \( -name '*.apk' -o -name '*.aab' \) -print
  exit 0
fi
[ "${1:-}" = --dev ] && exec npm run app:dev
node scripts/check-release.mjs ${ALLOW_UNSIGNED:+--allow-unsigned}
npm run typecheck && npm test
if [ "$(uname)" = Darwin ]; then npm run tauri build -- --target universal-apple-darwin; else npm run app:build; fi
find src-tauri/target -path '*release/bundle*' \( -name '*.dmg' -o -name '*.deb' -o -name '*.rpm' -o -name '*.AppImage' \) -print

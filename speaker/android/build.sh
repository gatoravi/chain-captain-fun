#!/bin/bash
# Builds CaptainSpeaker.apk with the Android SDK's command-line tools only (no Gradle, no Android Studio):
# aapt2 (resources + manifest) -> javac -> d8 (dex) -> zipalign -> apksigner (debug key).
#   ./build.sh            build build/CaptainSpeaker.apk
#   ./build.sh install    build, install on the adb device (adb -s SERIAL via ANDROID_SERIAL), grant permissions
# Needs: ANDROID_HOME (default ~/Library/Android/sdk) with build-tools and platforms/android-35, a JDK.
set -euo pipefail
cd "$(dirname "$0")"
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)
JAR="$SDK/platforms/android-35/android.jar"
[ -f "$JAR" ] || { echo "missing $JAR (sdkmanager 'platforms;android-35')" >&2; exit 1; }
rm -rf build; mkdir -p build/classes build/dex
"$BT/aapt2" compile --dir res -o build/res.zip
"$BT/aapt2" link -I "$JAR" --manifest AndroidManifest.xml -o build/unsigned.apk build/res.zip --auto-add-overlay
javac -nowarn -source 8 -target 8 -bootclasspath "$JAR" -d build/classes $(find src -name '*.java') 2>&1 | grep -v "warning: \[options\]" || true
[ -n "$(find build/classes -name '*.class')" ] || { echo "javac failed" >&2; exit 1; }
"$BT/d8" --release --min-api 29 --lib "$JAR" --output build/dex $(find build/classes -name '*.class')
cp build/unsigned.apk build/app.apk
(cd build/dex && zip -q ../app.apk classes.dex)
"$BT/zipalign" -f 4 build/app.apk build/aligned.apk
KS=$HOME/.android/debug.keystore
[ -f "$KS" ] || { mkdir -p "$HOME/.android"; keytool -genkeypair -keystore "$KS" -storepass android -keypass android \
  -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US" >/dev/null; }
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android --out build/CaptainSpeaker.apk build/aligned.apk
echo "built $(pwd)/build/CaptainSpeaker.apk"
if [ "${1:-}" = "install" ]; then
  P=fun.chaincaptain.speaker
  adb install -r build/CaptainSpeaker.apk
  adb shell pm grant $P android.permission.RECORD_AUDIO
  adb shell pm grant $P android.permission.POST_NOTIFICATIONS 2>/dev/null || true
  # TV boxes may have no screen-capture consent dialog: pre-approve audio/screen capture for this app.
  adb shell appops set $P PROJECT_MEDIA allow
  echo "installed; open Captain Speaker from the TV's apps row"
fi

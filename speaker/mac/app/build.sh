#!/bin/bash
# Builds "Chain Captain.app" into ~/Applications. Quit the app first. macOS may ask for Microphone access again.
set -euo pipefail
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
APP="$T/Chain Captain.app"; C="$APP/Contents"
mkdir -p "$C/MacOS" "$C/Resources" "$T/i.iconset"
swiftc -O -swift-version 5 main.swift -o "$C/MacOS/ChainCaptain" & b=$!
swift icon.swift "$T/i.iconset"; iconutil -c icns "$T/i.iconset" -o "$C/Resources/AppIcon.icns"
wait $b
# ffmpeg: FFMPEG=..., else speaker/mac/bin/ffmpeg (./build-ffmpeg.sh), else the one on PATH (brew install ffmpeg)
FF=${FFMPEG:-}
[ -n "$FF" ] || { [ -x ../bin/ffmpeg ] && FF=../bin/ffmpeg; } || true
[ -n "$FF" ] || FF=$(command -v ffmpeg || true)
[ -x "$FF" ] || { echo "no ffmpeg: run ../build-ffmpeg.sh (or brew install ffmpeg)" >&2; exit 1; }
cp "$FF" "$C/MacOS/ffmpeg"
cat > "$C/Info.plist" <<'P'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>local.chain-captain</string>
<key>CFBundleName</key><string>Chain Captain</string>
<key>CFBundleExecutable</key><string>ChainCaptain</string>
<key>CFBundleIconFile</key><string>AppIcon</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>CFBundleVersion</key><string>1</string>
<key>LSMinimumSystemVersion</key><string>13.0</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSMicrophoneUsageDescription</key><string>Chain Captain records the BlackHole virtual device (this Mac's own sound) to send it to the Captain.</string>
</dict></plist>
P
plutil -lint "$C/Info.plist"
codesign -s - "$C/MacOS/ffmpeg" --force; codesign -s - "$APP" --force; codesign --verify --deep --strict "$APP"
mkdir -p ~/Applications; rm -rf ~/Applications/"Chain Captain.app"; mv "$APP" ~/Applications/
echo "Built ~/Applications/Chain Captain.app"

#!/bin/bash
# Builds a small ffmpeg (about 2 MB) with only what the Chain Captain sender needs: AVFoundation audio capture,
# PCM, the RTP muxer and UDP. Homebrew has no prebuilt ffmpeg bottle for older macOS (e.g. macOS 13 on Intel),
# and a full source build pulls in dozens of libraries; this one needs only Xcode's command line tools.
# Output: speaker/mac/bin/ffmpeg (not committed). On newer macOS, `brew install ffmpeg` works instead.
set -euo pipefail
cd "$(dirname "$0")"
VER=${FFMPEG_VERSION:-7.1.1}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
echo "Downloading ffmpeg $VER source..."
curl -fsSL --max-time 300 -o "$W/ffmpeg.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz"
tar -xf "$W/ffmpeg.tar.xz" -C "$W" --strip-components 1
cd "$W"
./configure --disable-everything --disable-doc --disable-ffplay --disable-ffprobe --disable-debug --disable-x86asm \
  --disable-sdl2 --disable-xlib --disable-libxcb --disable-lzma --disable-bzlib --disable-zlib --disable-iconv \
  --disable-securetransport --enable-avfoundation --enable-indev=avfoundation,lavfi --enable-decoder='pcm_*' \
  --enable-encoder=pcm_s16be --enable-muxer=rtp --enable-protocol=rtp,udp,file,pipe \
  --enable-filter=aresample,aformat,anull,sine,anullsrc > configure.log 2>&1 || { tail -20 configure.log; exit 1; }
echo "Compiling (a few minutes)..."
make -j"$(( $(sysctl -n hw.ncpu) / 2 + 1 ))" ffmpeg > make.log 2>&1 || { grep -i error make.log | head -20; exit 1; }
cd - >/dev/null
mkdir -p bin && cp "$W/ffmpeg" bin/ffmpeg
echo "Built $(pwd)/bin/ffmpeg"

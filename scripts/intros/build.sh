#!/usr/bin/env bash
set -euo pipefail

# Rebuild all three fuchslicht background intro animations (silent H.264 High@L5.1 yuv420p).
# Usage: ./build.sh [4k|1440p]  (default: 4k -> 3840x2160 @ 24fps, matching Omarchy's 4K stock intros)
PRESET="${1:-4k}"
case "$PRESET" in
  4k|2160p) W=3840; H=2160; FPS=24; CRF=18 ;;
  1440p)    W=2560; H=1440; FPS=30; CRF=17 ;;
  *) echo "Usage: $0 [4k|1440p]" >&2; exit 1 ;;
esac

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SCRIPTS="$ROOT/scripts/intros"
BG="$ROOT/backgrounds"
OUT="$BG/intros"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

mkdir -p "$OUT"

build_one() {
  local stem="$1"
  local cpp="$2"
  echo "==> Building $stem.mp4 (${W}x${H} @ ${FPS}fps)..."
  ffmpeg -v error -y -i "$BG/$stem.jpg" -vf "scale=${W}:${H}:flags=lanczos" -f rawvideo -pix_fmt rgb24 "$TMP/$stem.rgb"
  g++ -O3 -fopenmp -march=native "$SCRIPTS/$cpp" -o "$TMP/render_$stem"
  "$TMP/render_$stem" "$TMP/$stem.rgb" "$W" "$H" "$FPS" \
    | ffmpeg -v warning -y -f rawvideo -pix_fmt rgb24 -s "${W}x${H}" -r "$FPS" -i - \
      -c:v libx264 -profile:v high -level:v 5.1 -pix_fmt yuv420p \
      -crf "$CRF" -maxrate 16M -bufsize 32M -preset medium -movflags +faststart -an \
      "$OUT/$stem.mp4"
}

build_one "0-fuchslicht-kueste"   "render_kueste.cpp"
build_one "1-fuchslicht-bergkamm" "render_bergkamm.cpp"
build_one "2-fuchslicht-fjord"    "render_fjord.cpp"

ls -lh "$OUT"/*.mp4

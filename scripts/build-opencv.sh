#!/usr/bin/env bash
# Builds the few OpenCV modules the room finder needs (core, imgproc, flann, features2d, calib3d), static, CPU only.
#   build-opencv.sh arm64|x64      arm64: for the Steam Frame (cross-compiled); x64: for the offline test tools
# Output: build/tracker-arm64/deps/opencv (arm64), build/opencv-x64 (x64).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARCH="${1:?usage: build-opencv.sh arm64|x64}"
VERSION=4.10.0
SHA256=b2171af5be6b26f7a06b1229948bbb2bdaa74fcf5cd097e0af6378fce50a6eb9
case "$ARCH" in
  arm64) OUT="$ROOT/build/tracker-arm64/deps/opencv"; TC=(-DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/toolchain-aarch64-linux.cmake") ;;
  x64) OUT="$ROOT/build/opencv-x64"; TC=() ;;
  *) echo "arm64 or x64" >&2; exit 1 ;;
esac
[ "$(cat "$OUT/VERSION" 2>/dev/null)" = "$VERSION" ] && { echo "OpenCV $VERSION ($ARCH): already built"; exit 0; }

tmp="${TMPDIR:-/tmp}/peek-opencv-$ARCH"
rm -rf "$tmp" && mkdir -p "$tmp/src"
curl -fsSL -o "$tmp/opencv.tgz" "https://github.com/opencv/opencv/archive/refs/tags/$VERSION.tar.gz"
echo "$SHA256  $tmp/opencv.tgz" | sha256sum -c --quiet
tar -C "$tmp/src" --strip-components=1 -xzf "$tmp/opencv.tgz"
off=()
for o in WITH_IPP WITH_ITT WITH_OPENCL WITH_EIGEN WITH_LAPACK WITH_PROTOBUF WITH_ADE WITH_VA WITH_VA_INTEL WITH_GTK WITH_V4L \
         WITH_FFMPEG WITH_GSTREAMER WITH_JPEG WITH_PNG WITH_TIFF WITH_WEBP WITH_OPENJPEG WITH_JASPER WITH_OPENEXR WITH_1394 \
         WITH_QUIRC BUILD_TESTS BUILD_PERF_TESTS BUILD_EXAMPLES BUILD_opencv_apps BUILD_JAVA BUILD_opencv_python3 \
         BUILD_opencv_python2 BUILD_DOCS BUILD_SHARED_LIBS BUILD_ITT OPENCV_GENERATE_PKGCONFIG; do off+=("-D$o=OFF"); done
cmake -S "$tmp/src" -B "$tmp/build" -G Ninja -DCMAKE_BUILD_TYPE=Release "${TC[@]}" -DCMAKE_INSTALL_PREFIX="$tmp/out" \
  -DBUILD_LIST=core,imgproc,flann,features2d,calib3d -DBUILD_ZLIB=ON -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  "${off[@]}" > "$tmp/cmake.log" 2>&1 || { tail -30 "$tmp/cmake.log" >&2; exit 1; }
cmake --build "$tmp/build" > "$tmp/build.log" 2>&1 || { grep -E "error" "$tmp/build.log" | head -20 >&2; exit 1; }
cmake --install "$tmp/build" > /dev/null
rm -rf "$OUT" && mkdir -p "$(dirname "$OUT")"
cp -r "$tmp/out" "$OUT"
cp "$tmp/src/LICENSE" "$OUT/LICENSE.txt"
echo "$VERSION" > "$OUT/VERSION"
rm -rf "$tmp"
echo "OpenCV $VERSION ($ARCH): $OUT"

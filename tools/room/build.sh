#!/usr/bin/env bash
# Builds room_test: build.sh x64|arm64 (needs scripts/build-opencv.sh first). Output: build/room_test-<arch>
set -euo pipefail
R="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
if [ "$1" = arm64 ]; then CXX=aarch64-linux-gnu-g++ CV="$R/build/tracker-arm64/deps/opencv"; else CXX=g++ CV="$R/build/opencv-x64"; fi
L="$(find "$CV" -name '*.a' -path '*3rdparty*' | tr '\n' ' ')"
$CXX -O2 -std=c++17 -Wall -I"$R/src" -isystem "$CV/include/opencv4" "$R/tools/room/room_test.cpp" "$R/src/room/room_finder.cpp" \
  -o "$R/build/room_test-$1" -L"$CV/lib" -lopencv_calib3d -lopencv_features2d -lopencv_flann -lopencv_imgproc -lopencv_core \
  $L -static-libstdc++ -static-libgcc -pthread -ldl
echo "built room_test-$1"

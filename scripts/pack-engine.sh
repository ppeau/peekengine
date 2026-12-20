#!/usr/bin/env bash
# Adds the engine's run-time parts to an app's install folder (after the app's `cmake --install`):
#   pack-engine.sh APP STAGE
#   bin/APP-tracker, lib/libAPP_camtap.so (loaded into SteamVR's camera service: hands the tracker the camera
#   frames), lib/tracker/ (ONNX Runtime), share/APP/tracker/{tracker.conf, models/{mediapipe,umetrack}},
#   share/APP/engine-install.sh (sourced by the app's install.sh), share/doc/APP/ (licences)
# Needs patchelf.
set -euo pipefail

ENGINE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP="${1:?usage: pack-engine.sh APP STAGE}"
STAGE="${2:?usage: pack-engine.sh APP STAGE}"
command -v patchelf >/dev/null || { echo "missing patchelf - run: sudo apt install -y patchelf" >&2; exit 1; }

bash "$ENGINE/scripts/build-tracker-arm64.sh" "$APP" >/dev/null
TB="$ENGINE/build/tracker-arm64"
UME="$ENGINE/third_party/umeframe"
TR="$STAGE/share/$APP/tracker"
DOC="$STAGE/share/doc/$APP"
mkdir -p "$STAGE/bin" "$STAGE/lib/tracker" "$TR/models/mediapipe" "$TR/models/umetrack" "$DOC"
install -m 755 "$TB/build-$APP/fht-trackerd" "$STAGE/bin/$APP-tracker"
patchelf --set-rpath '$ORIGIN/../lib/tracker' "$STAGE/bin/$APP-tracker"
install -m 755 "$TB/build-$APP/libfht_camtap.so" "$STAGE/lib/lib${APP}_camtap.so"
# The hand drawn over your hand (UmeFrame's fht_handview: Ultraleap's GenericHand as a glassy shell), shown by the app
# while it needs it (the room calibration). It uses the app's lib/libopenvr_api.so.
install -m 755 "$TB/build-$APP/fht_handview" "$STAGE/bin/$APP-handview"
patchelf --set-rpath '$ORIGIN/../lib' "$STAGE/bin/$APP-handview"
cp -P "$TB/deps/onnxruntime/lib/"libonnxruntime.so* "$STAGE/lib/tracker/"
cp "$UME"/third_party/mediapipe/*.ncnn.param "$UME"/third_party/mediapipe/*.ncnn.bin "$UME"/third_party/mediapipe/*.onnx \
   "$UME/third_party/mediapipe/LICENSE" "$TR/models/mediapipe/"
cp "$ENGINE"/assets/tracker/models/umetrack/* "$TR/models/umetrack/"
sed "s/@APP@/$APP/g" \
    "$ENGINE/assets/tracker/tracker.conf" > "$TR/tracker.conf"
install -m 644 "$ENGINE/scripts/engine-install.sh" "$STAGE/share/$APP/engine-install.sh"
cp "$TB/deps/onnxruntime/LICENSE" "$DOC/LICENSE.onnxruntime"
cp "$TB/deps/onnxruntime/ThirdPartyNotices.txt" "$DOC/ThirdPartyNotices.onnxruntime.txt"
cp "$TB/deps/ncnn/LICENSE.txt" "$DOC/LICENSE.ncnn"
cp "$UME/third_party/ultraleap/LICENSE.md" "$DOC/LICENSE.ultraleap-hand.md"

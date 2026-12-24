# peekengine's install steps, sourced by an app's install.sh after it put the new version in
# ~/.local/share/<app>/current (this file ships there as share/<app>/engine-install.sh). User-level only: nothing of
# SteamOS or SteamVR is modified.
#
# The engine is installed once, in ~/.local/share/peekengine, for all the apps built on it (Handpeek 2, Zonepeek): the
# compositor layer that cuts the holes, the hand tracker (peek-tracker.service: never started at boot, only by an app,
# and it stops by itself) and the small library that hands it the camera pictures. apps/<app>: who uses it. The last app
# removed takes it away.
#
#   peek_install_engine APP     puts the engine in place (a newer one already there is kept), and says that APP uses it
#   peek_uninstall_engine APP   APP doesn't any more; removes the engine if it was the last one
# After either, PEEK_RESTART is 1 if SteamVR must restart once.

PEEK_DIR="${HOME}/.local/share/peekengine"
PEEK_CONF="${HOME}/.config/peekengine"
PEEK_UNITS="${HOME}/.config/systemd/user"
PEEK_LAYERS="${HOME}/.local/share/vulkan/implicit_layer.d"
PEEK_RESTART=0

# Is this app installed, and built on the shared engine? (Handpeek 1.x has its own.)
peek_app_here() {
  [ -d "${HOME}/.local/share/$1" ] || return 1
  [ -f "$PEEK_DIR/apps/$1" ] || [ "$1" = zonepeek ]
}
peek_old_handpeek() { [ -d "${HOME}/.local/share/handpeek/current" ] && [ ! -f "$PEEK_DIR/apps/handpeek" ]; }

# Replaces a file whole: a program that has the old one open keeps it. PEEK_RESTART=1 if it changed.
peek_put() {
  cmp -s "$1" "$2" && return 0
  cp "$1" "$2.new" && mv -f "$2.new" "$2"
  PEEK_RESTART=1
}

peek_install_engine() {
  local app="$1" from="${HOME}/.local/share/$1/current" ours theirs restart f
  ours="$(cat "$from/share/$app/engine-version")"
  theirs="$(cat "$PEEK_DIR/VERSION" 2>/dev/null || echo 0)"
  mkdir -p "$PEEK_DIR/apps" "$PEEK_DIR/bin" "$PEEK_DIR/lib/tracker" "$PEEK_CONF" "$PEEK_UNITS/steamvr.service.d" "$PEEK_LAYERS"
  : > "$PEEK_DIR/apps/$app"

  # What Handpeek 1.x had for itself: its tracker would hold the cameras, its layer would cut the same shaders twice, its
  # library does the same job as ours. Handpeek 2 replaces them; if only Zonepeek is new here they are set aside.
  if [ "$app" = handpeek ]; then
    systemctl --user stop handpeek-tracker.service >/dev/null 2>&1 || true
    rm -f "$PEEK_UNITS/handpeek-tracker.service" "$PEEK_LAYERS/handpeek_holes.json" "$PEEK_DIR/handpeek_holes.json.saved" \
      "$PEEK_UNITS/steamvr.service.d/handpeek-camtap.conf" "$PEEK_UNITS/steamvr.service.d/handpeek-camtap.conf.off"
    # its room calibration's settings for the tracker (the hand's size, how strict the search is)
    [ -f "$PEEK_CONF/tracker.user.conf" ] || cp "${HOME}/.config/handpeek/tracker.user.conf" "$PEEK_CONF/" 2>/dev/null || true
  elif peek_old_handpeek; then
    [ -f "$PEEK_LAYERS/handpeek_holes.json" ] && mv -f "$PEEK_LAYERS/handpeek_holes.json" "$PEEK_DIR/handpeek_holes.json.saved"
    f="$PEEK_UNITS/steamvr.service.d/handpeek-camtap.conf"
    [ -f "$f" ] && mv -f "$f" "$f.off"
  fi

  if [ "$theirs" -gt "$ours" ]; then  # another app brought a newer one, which knows this app too
    systemctl --user daemon-reload >/dev/null 2>&1 || true
    return 0
  fi

  # The Vulkan layer for the holes (loads only into vrcompositor; ~/.config/peekengine/holes-off turns it off)
  peek_put "$from/lib/libpeek_holes_layer.so" "$PEEK_DIR/lib/libpeek_holes_layer.so"
  cat > "$PEEK_DIR/.layer.json" <<EOF
{
  "file_format_version": "1.2.0",
  "layer": {
    "name": "VK_LAYER_PEEK_HOLES",
    "type": "GLOBAL",
    "library_path": "$PEEK_DIR/lib/libpeek_holes_layer.so",
    "api_version": "1.3.0",
    "implementation_version": "1",
    "description": "Zonepeek and Handpeek: passthrough holes in the PC stream (vrcompositor only)",
    "functions": { "vkNegotiateLoaderLayerInterfaceVersion": "peek_holes_NegotiateLoaderLayerInterfaceVersion" },
    "disable_environment": { "PEEK_HOLES_DISABLE": "1" }
  }
}
EOF
  peek_put "$PEEK_DIR/.layer.json" "$PEEK_LAYERS/peek_holes.json"
  rm -f "$PEEK_DIR/.layer.json"

  # The hand tracker (an app that uses it now starts it again by itself)
  systemctl --user stop peek-tracker.service >/dev/null 2>&1 || true
  restart=$PEEK_RESTART  # (nothing of the tracker needs SteamVR to restart)
  for f in peek-tracker peek-trackerd; do peek_put "$from/bin/$f" "$PEEK_DIR/bin/$f"; done
  peek_put "$from/lib/libopenvr_api.so" "$PEEK_DIR/lib/libopenvr_api.so"
  rm -rf "$PEEK_DIR/lib/tracker" "$PEEK_DIR/tracker"
  cp -RP "$from/lib/tracker" "$PEEK_DIR/lib/tracker"
  cp -R "$from/share/$app/tracker" "$PEEK_DIR/tracker"
  cp "$PEEK_DIR/tracker/tracker.conf" "$PEEK_CONF/tracker.conf"
  cat > "$PEEK_UNITS/peek-tracker.service" <<EOF
[Unit]
Description=Hand tracker shared by Handpeek and Zonepeek (started by them, stops by itself)
After=steamvr.service

[Service]
ExecStart=$PEEK_DIR/bin/peek-tracker
Restart=on-failure
RestartSec=3
Nice=5
EOF
  # Turns the passthrough setting back off if an app ended without doing it: started when an app ends (ExecStopPost
  # in its menu entry) and at the headset's start, and then only if one had left it on.
  cp "$from/share/$app/peek-settle.sh" "$PEEK_DIR/bin/peek-settle" && chmod 755 "$PEEK_DIR/bin/peek-settle"
  cat > "$PEEK_UNITS/peek-settle.service" <<EOF
[Unit]
Description=Turn SteamVR's passthrough setting back off (Handpeek or Zonepeek ended without doing it)
ConditionPathExists=%h/.config/peekengine/blending/ours

[Service]
ExecStart=$PEEK_DIR/bin/peek-settle --wait
Nice=10

[Install]
WantedBy=default.target
EOF
  PEEK_RESTART=$restart

  # The tracker gets the camera pictures from SteamVR's camera service through a small library loaded into it (it does
  # nothing while the tracker is stopped). If another program's library with the same job (UmeFrame's) is already
  # loaded there, that one is kept.
  local dropins="$PEEK_UNITS/steamvr.service.d" conf others
  conf="$dropins/peek-camtap.conf"
  if grep -l camtap "$dropins"/*.conf 2>/dev/null | grep -qvE '/(peek|handpeek|zonepeek)-camtap\.conf$'; then
    rm -f "$conf"
  else
    peek_put "$from/lib/libpeek_camtap.so" "$PEEK_DIR/lib/libpeek_camtap.so"
    others="$(systemctl --user show steamvr.service -p Environment --value 2>/dev/null | tr ' ' '\n' \
              | sed -n 's/^LD_PRELOAD=//p' | tr ':' '\n' | grep -v camtap | tr '\n' ' ' || true)"
    printf '[Service]\nEnvironment="LD_PRELOAD=%s"\n' "$(echo "$PEEK_DIR/lib/libpeek_camtap.so $others" | xargs)" > "$PEEK_DIR/.camtap.conf"
    peek_put "$PEEK_DIR/.camtap.conf" "$conf"
    rm -f "$PEEK_DIR/.camtap.conf"
  fi
  systemctl --user daemon-reload >/dev/null 2>&1 || true
  systemctl --user enable peek-settle.service >/dev/null 2>&1 || true
  echo "$ours" > "$PEEK_DIR/VERSION"
}

peek_uninstall_engine() {
  local app="$1" other f run
  run="/run/user/$(id -u)"
  rm -f "$PEEK_DIR/apps/$app"
  for other in handpeek zonepeek; do
    if [ "$other" != "$app" ] && peek_app_here "$other"; then return 0; fi  # still used
  done
  systemctl --user stop peek-tracker.service >/dev/null 2>&1 || true
  systemctl --user disable --now peek-settle.service >/dev/null 2>&1 || true
  rm -f "$PEEK_UNITS/peek-settle.service" "$PEEK_UNITS/peek-tracker.service" "$PEEK_UNITS/steamvr.service.d/peek-camtap.conf" "$PEEK_LAYERS/peek_holes.json"
  if [ "$app" != handpeek ] && peek_old_handpeek; then  # Handpeek 1.x gets its own parts back
    [ -f "$PEEK_DIR/handpeek_holes.json.saved" ] && mv -f "$PEEK_DIR/handpeek_holes.json.saved" "$PEEK_LAYERS/handpeek_holes.json"
    f="$PEEK_UNITS/steamvr.service.d/handpeek-camtap.conf"
    [ -f "$f.off" ] && mv -f "$f.off" "$f"
  fi
  systemctl --user daemon-reload >/dev/null 2>&1 || true
  rm -rf "${PEEK_DIR:?}" "$run/peek-hands" "$run/peek-tracker-clients" "$run/peek-frames" "$run/peek-room" \
    "$run/peek-tracker.log" "$run/peek-holes-beat" "$run/handpeek-holes-beat" "$run/peek-holes-layer.log"
  # its settings; the rooms learned, and their calibrations, stay as long as zones kept from Zonepeek need them
  rm -rf "$PEEK_CONF/blending" "$PEEK_CONF/tracker.conf" "$PEEK_CONF/tracker.user.conf" "$PEEK_CONF/calibrate" "$PEEK_CONF/calibrate.result"
  [ -f "${HOME}/.config/zonepeek/zones.txt" ] || rm -rf "$PEEK_CONF"/room*.map "$PEEK_CONF/rooms"
  rmdir "$PEEK_CONF" 2>/dev/null || true
  PEEK_RESTART=1
}

# SteamVR forgets the app and, if no other app needs it, the passthrough setting goes back off. SteamVR running: the
# app's own program does it. Not running: its files can be edited (it rewrites them while it runs).
peek_unregister() {
  local app="$1" ours=0 other
  if pgrep -x vrserver >/dev/null 2>&1; then
    "${HOME}/.local/share/$app/current/bin/$app-holes" --unregister >/dev/null 2>&1 || true
    return 0
  fi
  if [ -f "$PEEK_CONF/blending/ours" ] || [ -f "${HOME}/.config/$app/alpha-blending-on" ]; then ours=1; fi
  python3 - "$HOME/.config/openvr/config" "$ours" "$app" <<'PY' || true
import json, os, sys
cfg, ours, app = sys.argv[1], sys.argv[2] == "1", sys.argv[3]
def edit(name, fn):
    p = os.path.join(cfg, name)
    try:
        d = json.load(open(p))
    except (OSError, ValueError):
        return
    if fn(d):
        json.dump(d, open(p, "w"), indent=3)
def setting_off(d):
    c = d.get("camera", {})
    if ours and c.get("forceSceneAlphaBlending"):
        c["forceSceneAlphaBlending"] = False
        return True
    return False
def forget_app(d):
    m = d.get("manifest_paths", [])
    keep = [x for x in m if not x.endswith("/%s/%s.vrmanifest" % (app, app))]
    d["manifest_paths"] = keep
    return len(keep) != len(m)
edit("steamvr.vrsettings", setting_off)
edit("appconfig.json", forget_app)
PY
  rm -f "$PEEK_CONF/blending/ours" "$PEEK_CONF/blending/$app" "${HOME}/.config/$app/alpha-blending-on"
}

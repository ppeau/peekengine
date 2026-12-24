#!/bin/sh
# Makes sure SteamVR's camera/forceSceneAlphaBlending is back off after Handpeek or Zonepeek turned it on: an app can end
# without doing it (a crash, an empty battery), and SteamVR loses the change when it is quitting. Left on, it costs power for
# nothing. Does something only when ~/.config/peekengine/blending/ours says that one of them turned it on, and ends as soon
# as SteamVR has saved the setting as off.
#   peek-settle          when an app ends (ExecStopPost in its menu entry): starts peek-settle.service if there is work.
#                        (Not OnFailure=: the app could not be started again while the service waits.)
#   peek-settle --wait   the service itself; it also runs at the headset's start, after an empty battery
dir="$HOME/.config/peekengine/blending"
vrcmd="${PEEK_VRCMD:-/opt/steamvr/bin/linuxarm64/vrcmd}"
wait="${PEEK_WAIT:-5}"
saved="${PEEK_SETTINGS:-$HOME/.config/openvr/config/steamvr.vrsettings}"
if [ "$1" != --wait ]; then
  [ -e "$dir/ours" ] && systemctl --user start --no-block peek-settle.service
  exit 0
fi
while [ -e "$dir/ours" ]; do
  sleep "$wait"
  # one of them runs: it turns the setting off itself when it closes
  if pgrep -x handpeek-holes >/dev/null || pgrep -x zonepeek-holes >/dev/null; then exit 0; fi
  pgrep -x vrserver >/dev/null || continue  # SteamVR isn't there (yet)
  case "$("$vrcmd" --settings-bool camera.forceSceneAlphaBlending 2>/dev/null)" in
    *=false*)
      grep -Eq '"forceSceneAlphaBlending" *: *true' "$saved" 2>/dev/null && continue  # not saved yet
      rm -f "$dir/ours" "$dir/handpeek" "$dir/zonepeek"; echo "the passthrough setting is off" ;;
    *=true*) "$vrcmd" --set-settings-bool camera.forceSceneAlphaBlending false >/dev/null 2>&1 ;;
  esac
done

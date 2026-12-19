# peekengine's install steps, sourced by an app's install.sh after it put the new version in
# ~/.local/share/<app>/current (this file ships there as share/<app>/engine-install.sh). User-level only: nothing of
# SteamOS or SteamVR is modified. Apps built on the engine replace each other (they use the same cameras and the
# same compositor hook): installing one removes the others.
#
#   peek_remove_app OTHER          uninstall another app built on the engine, if it is there (keeps its settings)
#   peek_install_engine APP NAME   the compositor layer, the hand tracker (service and camera library), the shaders
#   peek_uninstall_engine APP      undo peek_install_engine (for an uninstall)

PEEK_APPS="handpeek zonepeek"

peek_remove_app() {
  local other="$1" units="${HOME}/.config/systemd/user"
  [ -d "${HOME}/.local/share/${other}" ] || return 0
  systemctl --user stop "${other}-holes.service" "${other}-tracker.service" >/dev/null 2>&1 || true
  peek_uninstall_engine "$other"
  rm -f "${HOME}/.local/share/applications/${other}.desktop"
  find "${HOME}/.local/bin" -maxdepth 1 -name "${other}*" -type l -delete 2>/dev/null || true
  rm -rf "${HOME}/.local/share/${other:?}"
  echo "[peek] removed ${other} (replaced)"
}

peek_uninstall_engine() {
  local app="$1" units="${HOME}/.config/systemd/user"
  rm -f "${HOME}/.local/share/vulkan/implicit_layer.d/${app}_holes.json" \
        "${units}/${app}-tracker.service" \
        "${units}/steamvr.service.d/${app}-camtap.conf" "${units}/steamvr.service.d/${app}-camtap.conf.off"
  systemctl --user daemon-reload >/dev/null 2>&1 || true
}

peek_install_engine() {
  local app="$1" name="$2" prefix="${HOME}/.local/share/$1" units="${HOME}/.config/systemd/user"
  local upper
  upper="$(echo "$app" | tr '[:lower:]' '[:upper:]')"
  for other in $PEEK_APPS; do [ "$other" = "$app" ] || peek_remove_app "$other"; done

  # Vulkan layer for the passthrough holes (loads only into vrcompositor; ~/.config/<app>/holes-off disables it)
  if [ -f "$prefix/current/lib/lib${app}_holes_layer.so" ]; then
    mkdir -p "${HOME}/.local/share/vulkan/implicit_layer.d"
    cat > "${HOME}/.local/share/vulkan/implicit_layer.d/${app}_holes.json" <<EOF
{
  "file_format_version": "1.2.0",
  "layer": {
    "name": "VK_LAYER_${upper}_HOLES",
    "type": "GLOBAL",
    "library_path": "$prefix/current/lib/lib${app}_holes_layer.so",
    "api_version": "1.3.0",
    "implementation_version": "1",
    "description": "${app}: passthrough holes in the PC stream (vrcompositor only)",
    "functions": { "vkNegotiateLoaderLayerInterfaceVersion": "peek_holes_NegotiateLoaderLayerInterfaceVersion" },
    "disable_environment": { "${upper}_HOLES_DISABLE": "1" }
  }
}
EOF
  fi

  # The hand tracker: started by the app when you launch it and stopped when you quit it (never at boot).
  mkdir -p "$units" "${HOME}/.config/${app}"
  if [ -x "$prefix/current/bin/${app}-tracker" ]; then
    cp "$prefix/current/share/${app}/tracker/tracker.conf" "${HOME}/.config/${app}/tracker.conf"
    cat > "$units/${app}-tracker.service" <<EOF
[Unit]
Description=${name} hand tracker (started and stopped by ${name})
After=steamvr.service

[Service]
ExecStart=$prefix/current/bin/${app}-tracker --config %h/.config/${app}/tracker.conf
Restart=on-failure
RestartSec=3
Nice=5
EOF
    # It gets the camera frames from SteamVR's camera service through a small library loaded into SteamVR (in your
    # home folder, takes effect when SteamVR restarts; it does nothing while the tracker is stopped). If a library
    # with the same job is already loaded there by another file, that one is kept.
    local dropins="$units/steamvr.service.d" ours others
    mkdir -p "$dropins"
    ours="$dropins/${app}-camtap.conf"
    if grep -l camtap "$dropins"/*.conf 2>/dev/null | grep -qv "/${app}-camtap.conf\$"; then
      [ -f "$ours" ] && mv -f "$ours" "$ours.off"
    else
      others="$(systemctl --user show steamvr.service -p Environment --value 2>/dev/null | tr ' ' '\n' \
                | sed -n 's/^LD_PRELOAD=//p' | tr ':' '\n' | grep -v camtap | tr '\n' ' ' || true)"
      printf '[Service]\nEnvironment="LD_PRELOAD=%s"\n' \
        "$(echo "$prefix/current/lib/lib${app}_camtap.so $others" | xargs)" > "$ours"
    fi
    systemctl --user daemon-reload >/dev/null 2>&1 || true
    systemctl --user try-restart "${app}-tracker.service" >/dev/null 2>&1 || true
  fi
}

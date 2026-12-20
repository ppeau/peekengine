# peekengine

The engine [handpeek](https://github.com/ppeau/handpeek) and zonepeek are built on: see your real surroundings
through holes in the PC-streamed picture on the Valve Steam Frame.

- **Hand tracker** (`third_party/umeframe`, a submodule: our fork of UmeFrame, https://github.com/ppeau/UmeFrame, branch `handpeek`; see `third_party/UMEFRAME_VENDORED.md`), with its settings
  (`assets/tracker/tracker.conf`) and models (`assets/tracker/models`). It runs on the headset only while the app
  runs: `src/tracker/tracker_link.h` starts it, sends it the head pose and stops it.
- **Holes**: a Vulkan layer loaded only into vrcompositor (`src/holes/holes_layer.cpp`) swaps the PC-stream shader
  for a variant made on the headset from its own SteamVR (`src/holes/shaders.h`, `tools/holes/gen_holes_spv.py`),
  which lets SteamVR's camera passthrough show through ellipses the app writes to shared memory
  (`src/holes/holes_shm.h`).
- **Panel drawing** for the SteamVR dashboard (`src/ui`), Vulkan textures for overlays (`src/vr`), a capture tool
  for troubleshooting (`tools/holes/capture_rec.cpp`).

Every name the user sees on the headset (programs, services, files) is the app's own: the engine is built with the
app's name (`PEEK_APP`).

## Use in an app

```cmake
set(PEEK_APP myapp)
add_subdirectory(engine)            # this repository, as a git submodule (git submodule update --init --recursive)
target_link_libraries(myapp-holes PRIVATE peek_engine)
```

- Build: `scripts/pack-engine.sh myapp STAGE` after the app's `cmake --install` adds the tracker, its libraries,
  models and settings (needs `cmake ninja-build g++-aarch64-linux-gnu patchelf`, x86_64 Linux / WSL).
- Install: the app's `install.sh` sources `share/myapp/engine-install.sh` and runs `peek_install_engine myapp Name`.
  Apps built on the engine replace each other (same cameras, same compositor hook).

## Credits and licences

See [NOTICE](NOTICE). The engine's own code is under the MIT License ([LICENSE](LICENSE)). The UmeTrack models are
CC BY-NC 4.0 (non-commercial use).

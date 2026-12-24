# peekengine

The engine [handpeek](https://github.com/ppeau/handpeek) and zonepeek are built on: see your real surroundings
through holes in the PC-streamed picture on the Valve Steam Frame.

- **Hand tracker** (`third_party/umeframe`, a submodule: our fork of UmeFrame, https://github.com/ppeau/UmeFrame, branch `handpeek`; see `third_party/UMEFRAME_VENDORED.md`), with its settings
  (`assets/tracker/tracker.conf`) and models (`assets/tracker/models`). One for all the apps on the headset
  (`tools/tracker/peek_tracker.cpp`): the first app that wants it starts it, it stops by itself when none does. It
  shares the hands (`src/tracker/hands_shm.h`, `hands_client.h`) and, for an app that asks, pictures of the room in
  memory (`frames_shm.h`). Nothing is saved, nothing leaves the headset.
- **The room** (`src/room`): recognises a room from what the lower cameras see, so that things placed in it are still
  in place after SteamVR restarts. Learned by one app, known by all; several rooms are remembered. No picture is kept.
- **Holes**: a Vulkan layer loaded only into vrcompositor (`src/holes/holes_layer.cpp`) swaps the PC-stream shader
  for a variant made on the headset from its own SteamVR (`src/holes/shaders.h`, `tools/holes/gen_holes_spv.py`),
  which lets SteamVR's camera passthrough show through ellipses the app writes to shared memory
  (`src/holes/holes_shm.h`).
- **Panel drawing** for the SteamVR dashboard (`src/ui`), Vulkan textures for overlays (`src/vr`), a capture tool
  for troubleshooting (`tools/holes/capture_rec.cpp`).

The engine is installed once for all the apps, in `~/.local/share/peekengine`; the last app removed takes it away.

## Use in an app

```cmake
set(PEEK_APP myapp)
add_subdirectory(engine)            # this repository, as a git submodule (git submodule update --init --recursive)
target_link_libraries(myapp-holes PRIVATE peek_engine)
```

- Build: `scripts/pack-engine.sh myapp STAGE` after the app's `cmake --install` adds the tracker, its libraries,
  models and settings (needs `cmake ninja-build g++-aarch64-linux-gnu patchelf`, x86_64 Linux / WSL).
- Install: the app's `install.sh` sources `share/myapp/engine-install.sh` and runs `peek_install_engine myapp`.
  Handpeek 1.x has its own tracker and layer: they are set aside (Zonepeek) or replaced (Handpeek 2).

## Credits and licences

See [NOTICE](NOTICE). The engine's own code is under the MIT License ([LICENSE](LICENSE)). The UmeTrack models are
CC BY-NC 4.0 (non-commercial use).

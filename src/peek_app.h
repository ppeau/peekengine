// The app the engine is built into (handpeek, zonepeek...): every name the user can see on the headset (programs,
// services, files) is the app's own. Set by the app's CMakeLists (PEEK_APP).
#pragma once
#ifndef PEEK_APP
#error "PEEK_APP is not set: build the engine from an app's CMakeLists (set(PEEK_APP name) before add_subdirectory)"
#endif

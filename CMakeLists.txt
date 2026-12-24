# peekengine: the engine handpeek and zonepeek are built on. Added by an app's CMakeLists:
#   set(PEEK_APP handpeek)            # every name the user sees on the headset is the app's own
#   add_subdirectory(engine)
#   target_link_libraries(<app>-holes PRIVATE peek_engine)
# Builds and installs: lib/libpeek_holes_layer.so (one for all the apps) (the Vulkan layer that cuts the holes in vrcompositor),
# bin/<app>-capture (records what the headset shows), share/<app>/{gen_holes_spv.py, fonts/}, lib/libopenvr_api.so.
# The hand tracker is built and packed by scripts/pack-engine.sh.
cmake_minimum_required(VERSION 3.20)
if(NOT PEEK_APP)
  message(FATAL_ERROR "set PEEK_APP (the app's name) before add_subdirectory(peekengine)")
endif()
if(NOT UNIX)
  message(FATAL_ERROR "peekengine builds for the Steam Frame (Linux aarch64) only")
endif()
set(PEEK_ENGINE "${CMAKE_CURRENT_SOURCE_DIR}")

# ---------------------------------------------------------------------------
# OpenVR SDK: only the header and the prebuilt client library for the target
# platform are downloaded (the full SDK repo is large).
# ---------------------------------------------------------------------------
set(OPENVR_VERSION "v2.18.4" CACHE STRING "OpenVR SDK tag")
set(OPENVR_RAW "https://raw.githubusercontent.com/ValveSoftware/openvr/${OPENVR_VERSION}")
set(OPENVR_DIR "${CMAKE_BINARY_DIR}/_deps/openvr-${OPENVR_VERSION}")

if(WIN32)
  set(OPENVR_PLATFORM win64)
  set(OPENVR_FILES "headers/openvr.h" "lib/win64/openvr_api.lib" "bin/win64/openvr_api.dll")
  set(OPENVR_LINK "${OPENVR_DIR}/lib/win64/openvr_api.lib")
  set(OPENVR_RUNTIME "${OPENVR_DIR}/bin/win64/openvr_api.dll")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
  set(OPENVR_PLATFORM linuxarm64)
  set(OPENVR_FILES "headers/openvr.h" "bin/linuxarm64/libopenvr_api.so")
  set(OPENVR_LINK "${OPENVR_DIR}/bin/linuxarm64/libopenvr_api.so")
  set(OPENVR_RUNTIME "${OPENVR_LINK}")
else()
  set(OPENVR_PLATFORM linux64)
  set(OPENVR_FILES "headers/openvr.h" "bin/linux64/libopenvr_api.so")
  set(OPENVR_LINK "${OPENVR_DIR}/bin/linux64/libopenvr_api.so")
  set(OPENVR_RUNTIME "${OPENVR_LINK}")
endif()

foreach(f IN LISTS OPENVR_FILES)
  if(NOT EXISTS "${OPENVR_DIR}/${f}")
    message(STATUS "Downloading OpenVR ${OPENVR_VERSION}: ${f}")
    file(DOWNLOAD "${OPENVR_RAW}/${f}" "${OPENVR_DIR}/${f}" STATUS st TLS_VERIFY ON)
    list(GET st 0 code)
    if(NOT code EQUAL 0)
      file(REMOVE "${OPENVR_DIR}/${f}")
      message(FATAL_ERROR "Failed to download ${f}: ${st}")
    endif()
  endif()
endforeach()

add_library(openvr_api SHARED IMPORTED)
if(WIN32)
  set_target_properties(openvr_api PROPERTIES IMPORTED_IMPLIB "${OPENVR_LINK}" IMPORTED_LOCATION "${OPENVR_RUNTIME}")
else()
  set_target_properties(openvr_api PROPERTIES IMPORTED_LOCATION "${OPENVR_LINK}" IMPORTED_NO_SONAME ON)
endif()
target_include_directories(openvr_api INTERFACE "${OPENVR_DIR}/headers")

# ---------------------------------------------------------------------------
# peek_engine: hands (the tracker's packet format, third_party/umeframe, MIT), the shader variants,
# the panel drawing, the Vulkan textures for overlays, logging.
# ---------------------------------------------------------------------------
set(UME "${PEEK_ENGINE}/third_party/umeframe")
add_library(peek_engine STATIC
  ${UME}/src/common/json.cpp ${UME}/src/output/packet.cpp
  src/core/log.cpp src/holes/shaders.cpp src/ui/ui_paint.cpp)
target_include_directories(peek_engine PUBLIC src third_party/vulkan/include third_party/stb ${UME}/include ${UME}/src)
target_compile_definitions(peek_engine PUBLIC PEEK_APP="${PEEK_APP}")
target_link_libraries(peek_engine PUBLIC openvr_api pthread ${CMAKE_DL_LIBS})
set_target_properties(peek_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)

# peek_room: finds a room again with the cameras (src/room). Needs OpenCV: scripts/build-opencv.sh arm64
set(PEEK_OPENCV "${PEEK_ENGINE}/build/tracker-arm64/deps/opencv")
if(EXISTS "${PEEK_OPENCV}/VERSION")
  file(GLOB PEEK_OPENCV_3RD "${PEEK_OPENCV}/lib/opencv4/3rdparty/*.a")
  add_library(peek_room STATIC src/room/room_finder.cpp)
  target_include_directories(peek_room PUBLIC src)
  target_include_directories(peek_room SYSTEM PRIVATE "${PEEK_OPENCV}/include/opencv4")
  foreach(m calib3d features2d flann imgproc core)
    target_link_libraries(peek_room PRIVATE "${PEEK_OPENCV}/lib/libopencv_${m}.a")
  endforeach()
  target_link_libraries(peek_room PRIVATE ${PEEK_OPENCV_3RD} pthread ${CMAKE_DL_LIBS})
endif()

add_library(peek_holes_layer SHARED src/holes/holes_layer.cpp)
set_target_properties(peek_holes_layer PROPERTIES OUTPUT_NAME peek_holes_layer)  # shared by the apps
target_include_directories(peek_holes_layer PRIVATE src third_party/vulkan/include)
target_compile_options(peek_holes_layer PRIVATE -fvisibility=hidden)
target_link_libraries(peek_holes_layer PRIVATE pthread)
target_link_options(peek_holes_layer PRIVATE -static-libstdc++ -static-libgcc)
install(TARGETS peek_holes_layer LIBRARY DESTINATION lib)

add_executable(peek_capture tools/holes/capture_rec.cpp)
set_target_properties(peek_capture PROPERTIES OUTPUT_NAME ${PEEK_APP}-capture)
target_include_directories(peek_capture PRIVATE src)
target_compile_definitions(peek_capture PRIVATE PEEK_APP="${PEEK_APP}")
target_link_options(peek_capture PRIVATE -static-libstdc++ -static-libgcc)
install(TARGETS peek_capture RUNTIME DESTINATION bin)

# peek-tracker: the hand tracker shared by the apps (runs peek-trackerd, writes the hands to /run/user/<uid>/peek-hands)
add_executable(peek_tracker tools/tracker/peek_tracker.cpp)
set_target_properties(peek_tracker PROPERTIES OUTPUT_NAME peek-tracker INSTALL_RPATH "$ORIGIN/../lib")  # libopenvr_api.so
target_link_libraries(peek_tracker PRIVATE peek_engine)
target_link_options(peek_tracker PRIVATE -static-libstdc++ -static-libgcc)
install(TARGETS peek_tracker RUNTIME DESTINATION bin)

install(PROGRAMS tools/holes/gen_holes_spv.py DESTINATION share/${PEEK_APP})
install(FILES assets/fonts/Inter-Regular.ttf assets/fonts/Inter-SemiBold.ttf assets/fonts/Inter-OFL.txt
        DESTINATION share/${PEEK_APP}/fonts)
install(FILES "${OPENVR_RUNTIME}" DESTINATION lib)

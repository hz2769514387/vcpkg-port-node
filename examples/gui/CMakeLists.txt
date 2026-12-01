cmake_minimum_required(VERSION 3.24)
project(gui_example LANGUAGES CXX)

# The consumption shape, as a consumer writes it: the node port from this repository's overlay,
# yoga from the registry, libuv because the host calls uv_run itself. `main.cpp` is the headless
# host; `window.cpp` is the same frame clock with a Win32 message loop standing in for it.
find_package(unofficial-node CONFIG REQUIRED)
find_package(yoga CONFIG REQUIRED)
find_package(libuv CONFIG REQUIRED)
find_package(Threads REQUIRED)

# Windows only: the window backend uses Win32 and the Skia path uses DirectWrite's font manager.
# The headless host (`main.cpp`) builds everywhere; only the window is platform-specific.
if(WIN32)
  # Skia is deliberately off. Turn it on together with the manifest's `skia` feature:
  #   -DVCPKG_MANIFEST_FEATURES=skia -DGUI_WITH_SKIA=ON
  option(GUI_WITH_SKIA "Draw the window with Skia instead of GDI" OFF)
  if(GUI_WITH_SKIA)
    find_package(unofficial-skia CONFIG REQUIRED)
  endif()

  add_executable(gui_window WIN32 window.cpp core.cpp render_gdi.cpp)
  target_compile_features(gui_window PRIVATE cxx_std_20)
  target_link_libraries(gui_window PRIVATE
    unofficial::node::node
    yoga::yogacore
    $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
    Threads::Threads
    shell32 user32 gdi32 imm32)

  if(GUI_WITH_SKIA)
    target_sources(gui_window PRIVATE render_skia.cpp)
    target_compile_definitions(gui_window PRIVATE GUI_WITH_SKIA=1)
    target_link_libraries(gui_window PRIVATE unofficial::skia::skia)
  endif()
endif()

# The headless host: the same framework without a window, and the first thing to build on a machine
# that has no display. It exercises the frame clock, the op stream and the tree without Win32.
add_executable(gui_host main.cpp core.cpp)
target_compile_features(gui_host PRIVATE cxx_std_20)
target_link_libraries(gui_host PRIVATE
  unofficial::node::node
  yoga::yogacore
  $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
  Threads::Threads)

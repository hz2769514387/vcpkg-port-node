# A GUI host: the window's frame clock drives the runtime, the layout engine and the drawing.
#
# The claim: a product can own its main thread and its loop, embed Node.js, put a real layout engine
# (yoga) in the same process, and publish its own N-API module into the runtime as a linked binding -
# with JavaScript driving the application. `cases/host-loop` proves the pump; `cases/addon` proves a
# built addon loads; this case proves the three together, which is what a UI toolkit does.
#
# The five tests below share one executable and differ in the script, because the claim underneath
# each of them is the same one: the host's clock is the only clock.
#
#   gui.host         the shape itself - frames, layout numbers, the linked binding
#   gui.frame_clock  a blocking frame does not advance the clock, queued work drains before the
#                    next frame, and the number the host waits on (`uv_backend_timeout`) is sane
#   gui.state        the node tree is state: an update made in one frame is still there in the next
#   gui.resilience   an exception thrown from a frame does not stop the frames
#   gui.descriptor   descriptors 1 and 2 closed: what the diagnostics do, and that the redirect fix
#                    keeps them out of an application file
#
# What it deliberately does not do: no window, no GPU, no text shaping. Those belong to the graphics
# stack's contract, and a case that opened a window would fail on a runner with no display. The
# drawing half is issue #158, gated behind a manifest feature so that the cost lands on a leg that
# asks for it.

# yoga is a registry port, consumed exactly as a product consumes it: find_package + one target.
find_package(yoga CONFIG REQUIRED)

# libuv for the pump. Imported targets are directory-scoped, so this is asked for here rather than
# inherited from another case; `cases/host-loop` does the same and explains why a consumer that
# *calls* a dependency has to link it.
find_package(libuv CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_executable(gui_host main.cpp binding.cpp)
# The port declares C++20 on its interface; yoga's headers need it too, and restating it documents
# that a consumer of these two libraries compiles at C++20.
target_compile_features(gui_host PRIVATE cxx_std_20)
target_link_libraries(gui_host PRIVATE
  unofficial::node::node
  yoga::yogacore
  $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
  Threads::Threads)

# --- the shape ---------------------------------------------------------------------------------
add_test(NAME gui.host COMMAND gui_host "${CMAKE_CURRENT_SOURCE_DIR}/gui.js")
set_tests_properties(gui.host PROPERTIES
  # The host prints this once, after the script has finished. The iteration count is free to vary -
  # when the closing timer becomes due depends on the machine - so it is matched, not pinned.
  PASS_REGULAR_EXPRESSION "gui: env 0 frames 3 iterations [0-9]+"
  TIMEOUT 180
  LABELS "smoke")

# --- the clock ---------------------------------------------------------------------------------
# Three frames: two chained ones, then the frame that schedules the timer and waits for it - the pump
# itself advances nothing while the script is not queued (the host's own loop does the advancing).
add_test(NAME gui.frame_clock COMMAND gui_host "${CMAKE_CURRENT_SOURCE_DIR}/frame_clock.js" 3)
set_tests_properties(gui.frame_clock PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: clock block=40ms frames=3 timer=[0-9]+ms"
  TIMEOUT 180
  LABELS "smoke")

# --- state across frames -----------------------------------------------------------------------
add_test(NAME gui.state COMMAND gui_host "${CMAKE_CURRENT_SOURCE_DIR}/state.js" 4)
set_tests_properties(gui.state PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: state header 200 body 464"
  TIMEOUT 180
  LABELS "smoke")

# --- an exception does not stop the clock -------------------------------------------------------
add_test(NAME gui.resilience COMMAND gui_host "${CMAKE_CURRENT_SOURCE_DIR}/resilience.js" 5)
set_tests_properties(gui.resilience PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: resilience survived 'boom' and still rendered 5 frames"
  TIMEOUT 180
  LABELS "smoke")

# --- a reload starts clean ---------------------------------------------------------------------
# Two environments in sequence: the first mutates the tree, the second must not see it.
add_test(NAME gui.reload COMMAND gui_host "${CMAKE_CURRENT_SOURCE_DIR}/reload.js" 2 2)
set_tests_properties(gui.reload PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: reload env 1 started from the default tree"
  TIMEOUT 180
  LABELS "smoke")

# --- no console ---------------------------------------------------------------------------------
# The driver starts the same executable twice and compares the file that took descriptor 1, because
# what this test looks at is a write the process made after closing its own stdout.
add_test(NAME gui.descriptor
  COMMAND "${CMAKE_COMMAND}"
    -DEXE=$<TARGET_FILE:gui_host>
    -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/descriptor.js
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}
    -P "${CMAKE_CURRENT_SOURCE_DIR}/check_descriptors.cmake")
set_tests_properties(gui.descriptor PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: descriptors trap=[1-9][0-9]* bytes redirected=0 bytes"
  TIMEOUT 180
  LABELS "smoke")

# The failure lines are produced only when an assertion in the script or in the host failed, and the
# host exits non-zero in that case as well: this is the readable half of the failure. One property
# for the four runs of gui_host, so a new script cannot forget it.
set_tests_properties(gui.host gui.frame_clock gui.state gui.resilience gui.reload
  PROPERTIES FAIL_REGULAR_EXPRESSION
    "gui: assertion failed|gui: expected [0-9]+ frames|gui: the script never finished")


# --- the framework layer -------------------------------------------------------------------------
#
# The same host, a different binding: `core.cpp` keeps a retained tree and takes *operations*
# (`ui.apply(bytes)`) instead of property calls, lays it out, returns a display list and answers hit
# tests. `framework.js` is the reconciler an application author writes against - vnodes, a diff, a
# root that owns the frame - and `demo.js` is the application. What the four cases below assert is
# that the shape holds together: mount, incremental update, events, and the protocol's own errors.
add_executable(gui_app main.cpp core.cpp)
target_compile_features(gui_app PRIVATE cxx_std_20)
target_link_libraries(gui_app PRIVATE
  unofficial::node::node
  yoga::yogacore
  $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
  Threads::Threads)

add_test(NAME framework.mount COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/mount.js" 1)
set_tests_properties(framework.mount PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: framework mounted [0-9]+ nodes with [0-9]+ ops in one crossing"
  TIMEOUT 180
  LABELS "smoke")

add_test(NAME framework.update COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/update.js" 1)
set_tests_properties(framework.update PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: framework update [0-9]+ ops against [0-9]+ for the mount"
  TIMEOUT 180
  LABELS "smoke")

add_test(NAME framework.events COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/events.js" 1)
set_tests_properties(framework.events PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: framework events hit, capture-before-bubble, and a miss changed nothing"
  TIMEOUT 180
  LABELS "smoke")

add_test(NAME framework.protocol COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/protocol.js" 1)
set_tests_properties(framework.protocol PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: framework protocol rejected 3 malformed frames"
  TIMEOUT 180
  LABELS "smoke")

# --- internationalisation -----------------------------------------------------------------------
# ICU's output through the framework: a Chinese month name, pinyin collation, a formatted number,
# and the measurement that decides how wide a CJK label is. A small-icu build fails the first three;
# a byte-based measure fails the last.
#
# This does not duplicate cases/intl: that case asks whether the runtime ships full ICU, this one
# asks whether what ICU produces survives the message table, the op stream and the layout.
add_test(NAME framework.i18n COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/i18n.js" 1)
set_tests_properties(framework.i18n PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: i18n label 48px, '1,234' 40px, surnames 32px each"
  TIMEOUT 180
  LABELS "smoke")

# --- text layout ----------------------------------------------------------------------------------
# Wrapping and truncation are the layout engine's job, not the renderer's: the core wraps inside the
# measure callback, so a paragraph reserves the height it needs and a one-line label can tell the
# engine how wide it really is once the ellipsis is counted.
add_test(NAME framework.text COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/text.js" 1)
set_tests_properties(framework.text PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: text wrapped [0-9]+ characters into [0-9]+ lines"
  TIMEOUT 180
  LABELS "smoke")

# --- IME composition -----------------------------------------------------------------------------
# A preedit string is on screen before it is committed, and each step of the composition takes the
# same capture/bubble walk as a key. The mixed-script case also checks that the cell metric counts a
# wide character as two.
add_test(NAME framework.ime COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/ime.js" 1)
set_tests_properties(framework.ime PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: ime composed ni then mixed text"
  TIMEOUT 180
  LABELS "smoke")

# --- focus and keyboard ---------------------------------------------------------------------------
# A clicked row takes focus, Tab walks the tree and wraps, and a key reaches the focused row with a
# capture phase on the way down and a bubble phase back up - the same walk the pointer uses.
add_test(NAME framework.focus COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/focus.js" 1)
set_tests_properties(framework.focus PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: focus clicked row b, Tab wrapped to row a"
  TIMEOUT 180
  LABELS "smoke")

# --- keyed children -------------------------------------------------------------------------------
# A reordered list has to move rows, not rebuild them: matched by key, the diff emits moves, the
# handles survive, and the painted order follows the new one.
add_test(NAME framework.keys COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/keys.js" 1)
set_tests_properties(framework.keys PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: keys moved 3 rows with [0-9]+ op and kept their handles"
  TIMEOUT 180
  LABELS "smoke")

# --- scrolling and clipping -----------------------------------------------------------------------
# A viewport over taller content: rows outside it are not painted, the clip travels with each entry,
# the hit test respects it, and scrolling is a paint offset that changes no layout.
add_test(NAME framework.scroll COMMAND gui_app "${CMAKE_CURRENT_SOURCE_DIR}/scroll.js" 1)
set_tests_properties(framework.scroll PROPERTIES
  PASS_REGULAR_EXPRESSION "gui: scroll painted 7 of 20 rows"
  TIMEOUT 180
  LABELS "smoke")

set_tests_properties(framework.mount framework.update framework.events framework.protocol
  framework.i18n framework.text framework.scroll framework.keys framework.focus framework.ime
  PROPERTIES FAIL_REGULAR_EXPRESSION
    "gui: assertion failed|gui: expected [0-9]+ frames|gui: the script never finished")

node_test_runtime_libs(gui_app)


# --- the window -----------------------------------------------------------------------------------
#
# The demo a person runs. The same framework, the same app, one more consumer of the frame: a Win32
# window whose message loop is the clock. WM_LBUTTONDOWN becomes `root.press`, WM_SIZE re-lays out,
# WM_PAINT draws the display list. The self-test runs the same binary with a hidden window, posts a
# click through the real message queue, and reads the pixel back out of a memory DC - so the drawing
# path is covered on every Windows leg, and the interactive mode is what a person clicks.
#
# Windows only: a window system is not something this case claims to prove on the other two, and a
# runner without a desktop reports a skip (exit 2) rather than a pass.
# Skia is looked up once, before the two blocks that use its imported target: the window's second
# painter below, and the headless renderer every platform builds. `-DNODE_TEST_SKIA=ON` without the
# manifest's `skia` feature fails here, loudly, instead of quietly building GDI only.
if(NODE_TEST_SKIA)
  find_package(unofficial-skia CONFIG REQUIRED)
endif()

if(WIN32)
  # One window, two painters. `render_gdi.cpp` always exists, which is what lets the self-test assert
  # pixels on every Windows leg; `render_skia.cpp` is compiled only when the project was configured
  # with -DNODE_TEST_SKIA=ON and the skia port is installed.
  add_executable(gui_window WIN32 window.cpp core.cpp render_gdi.cpp)
  target_compile_features(gui_window PRIVATE cxx_std_20)
  target_link_libraries(gui_window PRIVATE
    unofficial::node::node
    yoga::yogacore
    $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
    Threads::Threads
    shell32 user32 gdi32 imm32)

  add_test(NAME gui.window COMMAND gui_window "${CMAKE_CURRENT_SOURCE_DIR}/window-app.js" --self-test)
  set_tests_properties(gui.window PROPERTIES
    PASS_REGULAR_EXPRESSION "gui: window self-test \\[gdi\\] painted [0-9]+ frames"
    SKIP_RETURN_CODE 2
    TIMEOUT 180
    LABELS "smoke")

  node_test_runtime_libs(gui_window)

  if(NODE_TEST_SKIA)
    add_executable(gui_window_skia WIN32 window.cpp core.cpp render_skia.cpp)
    target_compile_features(gui_window_skia PRIVATE cxx_std_20)
    target_compile_definitions(gui_window_skia PRIVATE GUI_WITH_SKIA=1)
    target_link_libraries(gui_window_skia PRIVATE
      unofficial::node::node
      unofficial::skia::skia
      yoga::yogacore
      $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
      Threads::Threads
      shell32 user32 gdi32 imm32)

    add_test(NAME gui.window_skia
      COMMAND gui_window_skia "${CMAKE_CURRENT_SOURCE_DIR}/window-app.js" --self-test)
    set_tests_properties(gui.window_skia PROPERTIES
      PASS_REGULAR_EXPRESSION "gui: window self-test \\[skia\\] painted [0-9]+ frames"
      SKIP_RETURN_CODE 2
      TIMEOUT 180
      LABELS "smoke")

    node_test_runtime_libs(gui_window_skia)
  endif()
endif()

# --- the Skia painter without a window -------------------------------------------------------------
#
# Outside `if(WIN32)` on purpose. The smoke test was first written inside it, and the Linux leg then
# passed while building nothing of it - the exact trap this case is supposed to close: a leg that
# installs Skia and never compiles `render_skia.cpp` proves only that the port's dependency graph
# resolves. `Snapshot` is what makes the renderer assertable without a device context, so it belongs
# here, where a platform without one can still run it.
if(NODE_TEST_SKIA)
  # Headless, cross-platform: the same display list and the same Skia renderer, read back through
  # `Snapshot` instead of a device context. This is what a Linux runner can assert - a window is
  # not - and it is the leg that keeps `render_skia.cpp` exercised outside Windows.
  add_executable(gui_skia_smoke skia_smoke.cpp core.cpp render_skia.cpp)
  target_compile_features(gui_skia_smoke PRIVATE cxx_std_20)
  target_compile_definitions(gui_skia_smoke PRIVATE GUI_WITH_SKIA=1)
  target_include_directories(gui_skia_smoke PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(gui_skia_smoke PRIVATE
    unofficial::node::node
    unofficial::skia::skia
    yoga::yogacore
    $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv>
    Threads::Threads)

  add_test(NAME gui.skia COMMAND gui_skia_smoke "${CMAKE_CURRENT_SOURCE_DIR}/window-app.js")
  set_tests_properties(gui.skia PROPERTIES
    PASS_REGULAR_EXPRESSION "gui: skia smoke \\[headless\\] painted [0-9]+ frames"
    TIMEOUT 180
    LABELS "smoke")

  node_test_runtime_libs(gui_skia_smoke)
endif()

# Its DLLs live next to the library, not next to this executable (Windows shared only).
node_test_runtime_libs(gui_host)

# NODE_OPTIONS in a developer shell must not change what these cases measure.
include("${CMAKE_CURRENT_LIST_DIR}/../../support/clear-node-options.cmake")

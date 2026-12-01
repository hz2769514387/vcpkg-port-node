# A GUI host: the window's frame clock drives the runtime, the layout engine and the drawing.
#
# The claim: a product can own its main thread and its loop, embed Node.js, put a real layout engine
# (yoga) in the same process, and publish its own N-API module into the runtime as a linked binding -
# with JavaScript driving the application. `cases/host-loop` proves the pump; `cases/addon` proves a
# built addon loads; this case proves the three together, which is what a UI toolkit does.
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

add_test(NAME gui.host COMMAND gui_host "${CMAKE_CURRENT_SOURCE_DIR}/gui.js")
set_tests_properties(gui.host PROPERTIES
  # The host prints this once, after the script has finished. The iteration count is free to vary -
  # when the closing timer becomes due depends on the machine - so it is matched, not pinned.
  PASS_REGULAR_EXPRESSION "gui: frames 3 iterations [0-9]+"
  # Both lines are produced only when an assertion in the script or in the host failed, and the
  # host exits non-zero in that case as well: this is the readable half of the failure.
  FAIL_REGULAR_EXPRESSION "gui: assertion failed|gui: expected 3 frames|gui: the script never finished"
  TIMEOUT 180
  LABELS "smoke")

# Its DLLs live next to the library, not next to this executable (Windows shared only).
node_test_runtime_libs(gui_host)

# NODE_OPTIONS in a developer shell must not change what these cases measure.
include("${CMAKE_CURRENT_LIST_DIR}/../../support/clear-node-options.cmake")

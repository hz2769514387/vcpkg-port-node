# Consumer-side validation project for the node port.
#
# This project answers two questions, and only those two:
#   1) Can the port be *consumed*? Everything here goes through the public path - overlay
#      ports, a manifest, a stock vcpkg triplet, `find_package(unofficial-node CONFIG)`.
#      Nothing reaches past the installed prefix.
#   2) Is what came out still Node.js? The official Node.js test suite runs against the
#      executable this project links from libnode, which is a stricter claim than it running
#      against anything else.
#
# Layout: `cases/<claim>/` is one directory per claim, with its own sources, scripts and
# CMakeLists. `cases/embed` builds the executable most of the others run (and is the example
# a consumer copies); a case that needs something from another directory is handed its path
# rather than reaching for ../. `support/` holds the two shared helpers (DLL placement, rpath).
#
# The claims fall into four groups:
#
#   consumption       config, install, abi, symbols, crt, coexist, layered,
#                     externalization, snapshot, tools, zlib - what the installed package
#                     is, and whether it links the way its own config says.
#   a real application application, cli, exit, crypto, net, compression, intl, sqlite,
#                     fs, workers, runtime - what a product does with the runtime once it
#                     is linked: a module graph, command-line flags, shutdown, the
#                     externalized dependencies behind the builtin modules, and V8.
#   the host's side   embed, thread-loop, host-loop, host-call, gui, lifecycle, multi-isolate,
#                     loop-wakeup, low-level, embedder-snapshot, addon, addon-cpp - repeated
#                     runtimes, concurrent isolates, a loop driven and signalled by the host, a
#                     host call into JavaScript, the lower-level environment API, the embedder
#                     snapshot API, and consumer-built native addons (C and the C++ wrapper).
#   Node.js's suite   cases/suite - minutes to an hour, labelled `node-suite`.
#
# `LABELS "smoke"` spans every fast case across all of those directories, so `ctest -L smoke`
# kept its meaning when the cases were split up. The symbol audit is labelled `symbols` and
# the official suite `node-suite`; the fast test presets exclude both.
#
# Each directory stands on its own - deleting any one of them leaves the others working.
# The dependency direction is exactly one way: this project consumes `../ports`.

cmake_minimum_required(VERSION 3.24)

project(node_port_test LANGUAGES CXX)

# ---------------------------------------------------------------------------
# A Debug link against a static libnode does not fit in a runner's memory with GNU ld.
#
# Measured 2026-10-22 on ubuntu-latest (7 GB), twice, at the same edge:
#
#   [11/16] Linking CXX executable embedding/coexist_consumer
#   collect2: fatal error: ld terminated with signal 9 [Killed]
#
# Signal 9 is the OOM killer, and the job then reports "the runner has received a shutdown
# signal", which reads like infrastructure and is why the first two looks at this were wrong.
# A Debug libnode.a carries gigabytes of debug information and bfd's symbol table for it is
# several times the size of the archive. lld builds the same binary in a fraction of the memory,
# and `--no-keep-memory` is bfd's own answer when lld is not installed.
#
# Debug only: a Release consumer links against a much smaller library and does not need this.
# ---------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_program(_node_port_lld NAMES ld.lld)
  if(_node_port_lld)
    message(STATUS
      "Debug links will use lld (${_node_port_lld}): bfd runs out of memory linking against a "
      "Debug libnode.a on a 7 GB runner")
    string(APPEND CMAKE_EXE_LINKER_FLAGS_DEBUG " -fuse-ld=lld")
  else()
    message(STATUS
      "lld not found; Debug links get -Wl,--no-keep-memory so bfd can link against a Debug libnode.a")
    string(APPEND CMAKE_EXE_LINKER_FLAGS_DEBUG " -Wl,--no-keep-memory")
  endif()
  unset(_node_port_lld)
endif()

# ---------------------------------------------------------------------------
# Knobs (CI overrides these with -D)
#
# Careful with docstrings: an unescaped double quote inside a set(... CACHE STRING "...")
# argument silently truncates the value into a list fragment - the CMake code stays
# perfectly valid, only the value changes, and the failure shows up far away as Node.js's
# test.py rejecting some nonsense argument. None of these legitimately contain the words
# CACHE or STRING, so check for them and fail here where it is still obvious.
# ---------------------------------------------------------------------------
option(NODE_TEST_SUITE
       "Register Node.js's own test suite as ctest cases (needs the node port's test-suite feature)"
       ON)

# Off by default and deliberately so: the skia port is twenty packages of its own, and putting that
# in every leg would change what a red leg means. The `skia` feature in this project's manifest
# provides it, and a leg that wants the Skia-drawn window sets both -DVCPKG_MANIFEST_FEATURES=skia
# and -DNODE_TEST_SKIA=ON. With the option on and skia absent, configure fails, which is the point:
# a leg that asked for the graphics backend must not silently test the fallback.
option(NODE_TEST_SKIA
       "Also build the GUI window with the Skia backend (needs the test manifest's skia feature)"
       OFF)

set(NODE_TEST_SUITES
    "parallel,sequential,message,abort,async-hooks,known_issues,module-hooks,es-module,report"
    CACHE STRING "Suites to run, comma separated, as tools/test.py names its directories")

set(NODE_TEST_SUITES_EXTRA
    ""
    CACHE STRING "Additional suites, appended to NODE_TEST_SUITES (addons, node-api, benchmarks ...)")

set(NODE_TEST_SKIP
    ""
    CACHE STRING "Extra skips for one run. Long-lived ones belong in cases/suite/node-suite-skips.txt, which requires a written reason for every entry.")

set(NODE_TEST_SHARDS
    "1"
    CACHE STRING "Split each suite into N shards (test.py --run=i,N). Each shard is one ctest case with its own temporary directory.")

set(NODE_TEST_JOBS
    ""
    CACHE STRING "test.py -j. Empty lets the driver use the core count.")

set(NODE_TEST_SUITE_TIMEOUT
    "5400"
    CACHE STRING "ctest timeout per suite or shard, in seconds")

foreach(_node_var
    NODE_TEST_SUITES
    NODE_TEST_SUITES_EXTRA
    NODE_TEST_SKIP
    NODE_TEST_SHARDS
    NODE_TEST_JOBS
    NODE_TEST_SUITE_TIMEOUT)
  if("${${_node_var}}" MATCHES "CACHE|STRING")
    message(FATAL_ERROR
      "${_node_var} has the corrupted value '${${_node_var}}' - a docstring argument most "
      "likely lost its quoting. Fix the set() in test/CMakeLists.txt and clear the stale "
      "cache entry: cmake --preset <name> -D${_node_var}=<correct value>")
  endif()
endforeach()
unset(_node_var)

# Provided by the node port, together with the imported target unofficial::node::node.
find_package(unofficial-node CONFIG REQUIRED)

# Node.js's own driver is a Python program.
find_package(Python3 COMPONENTS Interpreter)

enable_testing()

# zlib, once, for every consumer in this project.
#
# vcpkg's zlib exports ZLIB::ZLIBSTATIC, and ZLIB::ZLIB only exists when the vcpkg toolchain's
# wrapper answers the lookup - so a test project that asks for the built-in name has to normalize
# it, exactly as the port's own consumer config does. Done here rather than in each
# subdirectory: imported targets are directory-scoped, so a subdirectory that did it for itself
# would not be visible to the next one.
find_package(ZLIB CONFIG REQUIRED)
if(NOT TARGET ZLIB::ZLIB AND TARGET ZLIB::ZLIBSTATIC)
  add_library(ZLIB::ZLIB INTERFACE IMPORTED)
  set_target_properties(ZLIB::ZLIB PROPERTIES INTERFACE_LINK_LIBRARIES ZLIB::ZLIBSTATIC)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/support/node-test.cmake")

# Every case is a directory: one claim, its sources, and its CMakeLists. `embed` comes first because
# it builds the executable most of the others run; the ones that need its scripts are handed
# NODE_TEST_EMBED_DIR rather than reaching for ../, so a dependency on another directory is visible.
set(NODE_TEST_EMBED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/cases/embed")

# `embed` first: it builds the executable the rest of the cases run.
add_subdirectory(cases/embed)
add_subdirectory(cases/abi)
add_subdirectory(cases/addon)
add_subdirectory(cases/addon-cpp)
add_subdirectory(cases/application)
add_subdirectory(cases/cli)
add_subdirectory(cases/coexist)
add_subdirectory(cases/config)
add_subdirectory(cases/compression)
add_subdirectory(cases/context)
add_subdirectory(cases/crt)
add_subdirectory(cases/crypto)
add_subdirectory(cases/embedder-snapshot)
add_subdirectory(cases/exit)
add_subdirectory(cases/externalization)
add_subdirectory(cases/fs)
add_subdirectory(cases/gui)
add_subdirectory(cases/host-call)
add_subdirectory(cases/host-loop)
add_subdirectory(cases/install)
add_subdirectory(cases/intl)
add_subdirectory(cases/layered)
add_subdirectory(cases/lifecycle)
add_subdirectory(cases/loop-wakeup)
add_subdirectory(cases/low-level)
add_subdirectory(cases/multi-isolate)
add_subdirectory(cases/net)
add_subdirectory(cases/runtime)
add_subdirectory(cases/snapshot)
add_subdirectory(cases/sqlite)
add_subdirectory(cases/suite)
add_subdirectory(cases/symbols)
add_subdirectory(cases/thread-loop)
add_subdirectory(cases/tools)
add_subdirectory(cases/workers)
add_subdirectory(cases/zlib)

# A case that registers nothing is indistinguishable from a case that passed: several of them
# return() quietly when a tool or a tree is missing, and a leg that loses Python or dumpbin
# comes back green with fewer tests (issue #172). These names exist on every configuration;
# the conditional ones are checked where their condition holds.
#
# `TESTS` is a per-directory property, so a read here is empty: every case registers its tests
# in its own subdirectory (issues #172, #173). Walk the subtree to collect them all.
get_property(_node_test_registered DIRECTORY PROPERTY TESTS)
get_property(_node_test_scan DIRECTORY PROPERTY SUBDIRECTORIES)
while(_node_test_scan)
  list(POP_FRONT _node_test_scan _node_test_dir)
  get_property(_node_test_dir_tests DIRECTORY "${_node_test_dir}" PROPERTY TESTS)
  list(APPEND _node_test_registered ${_node_test_dir_tests})
  get_property(_node_test_dir_subdirs DIRECTORY "${_node_test_dir}" PROPERTY SUBDIRECTORIES)
  list(APPEND _node_test_scan ${_node_test_dir_subdirs})
endwhile()
unset(_node_test_dir_tests)
unset(_node_test_dir_subdirs)
unset(_node_test_dir)
unset(_node_test_scan)
set(_node_test_required
  abi.napi_version
  coexist.same_process
  embed.exit.ok
  externalization.embedder
  thread-loop.ticks
  zlib.cross_paths.prepare)
if(node_LIBRARY_LINKAGE STREQUAL "static")
  list(APPEND _node_test_required symbols-no-duplicate-strong)
endif()
foreach(_required IN LISTS _node_test_required)
  if(NOT _required IN_LIST _node_test_registered)
    message(FATAL_ERROR
      "test project: the case '${_required}' registered no test. A case that registers nothing "
      "is indistinguishable from one that passed - find the early return() that dropped it.")
  endif()
endforeach()
unset(_required)
unset(_node_test_required)

message(STATUS "node consumer test project")
message(STATUS "  node version      : ${unofficial-node_VERSION} (from share/unofficial-node)")
message(STATUS "  CMake config dir  : ${unofficial-node_DIR}")
message(STATUS "  node executable   : ${node_EXECUTABLE}")
message(STATUS "  test suite dir    : ${node_TEST_SUITE_DIR}")
message(STATUS "  suites            : ${NODE_TEST_SUITES}")
message(STATUS "  python            : ${Python3_EXECUTABLE}")

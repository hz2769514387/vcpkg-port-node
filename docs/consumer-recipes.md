# Consumer recipes

Five build shapes a consumer actually builds, each with the triplet, the preset and the two or
three lines of CMake that make it work. Four of them resolve to a triplet that ships with vcpkg; the
clang-cl one needs a triplet you supply, because vcpkg has none for clang-cl. This repository's
own `test/cmake/triplets/` are CI cells, not recipes, and copying one is how a downstream consumer
met a CRT mismatch at configure time (issue #61).

Everything here except §6 and the `uv_backend_fd` arrangement in §8 is exercised by `test/` on
every push, on both architectures of all three platforms; §6 is exercised by the four clang-cl
cells in `matrix.yml` (ADR 0013). §7 is exercised by `test/cases/addon` on the same legs, including
the static and shared Windows cells. The Linux reactor arrangement in §8 is documented, not
tested - nothing here can run it on the other two platforms.

## 0. The three rules a preset cannot state

1. **The triplet decides the install. The consumer's configuration has to match it.** Release and
   RelWithDebInfo work against any install; Debug needs one that also holds debug libraries.
2. **On Windows the CRT is part of the ABI.** `VCPKG_CRT_LINKAGE` chose it when the port was
   built; `CMAKE_MSVC_RUNTIME_LIBRARY` names it in your project. The exported config compares the
   two at configure time and refuses a mismatch, naming the value it expects.
3. **A preset is named after the triplet it selects.** That is the whole naming convention here,
   and `tools/check_repo.py` enforces it for this repository. A deviation appends one suffix,
   `-msvc` (a `cl.exe` consumer) or `-debug`.

## 1. One executable, static CRT, static library

The shape an embedding product usually wants: a single `.exe` with no runtime dependencies. Nothing
to write but the preset - `x64-windows-static` is a stock triplet that already means "static
library, static CRT".

```json
{
  "name": "x64-windows-static",
  "binaryDir": "${sourceDir}/build/x64-windows-static",
  "cacheVariables": {
    "CMAKE_TOOLCHAIN_FILE": "$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake",
    "VCPKG_TARGET_TRIPLET": "x64-windows-static",
    "CMAKE_MSVC_RUNTIME_LIBRARY": "MultiThreaded$<$<CONFIG:Debug>:Debug>"
  }
}
```

```cmake
cmake_minimum_required(VERSION 3.24)
project(my_app LANGUAGES CXX)

find_package(unofficial-node CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE unofficial::node::node)
```

Three things come from the port rather than from this file: **C++20** (declared on the imported
target), the **stack reserve** and the **manifest** the host executable needs on Windows (both are
INTERFACE link options on `unofficial::node::node`). Nothing else has to be set.

On Linux the same shape is `x64-linux` or `arm64-linux`, with no CRT variable and the system
`gcc`/`g++`. On macOS it is `arm64-osx` or `x64-osx` with Apple's `clang`.

## 2. A shared libnode

`x64-windows`, `x64-linux-dynamic`, `arm64-osx-dynamic` and their architecture pairs. Two
differences from the static library, and both are deliberate:

```cmake
find_package(unofficial-node CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE unofficial::node::node)   # and nothing else
```

- **Do not link the externalized dependencies.** A shared `libnode` already contains them; linking
  them again puts a second copy of every symbol in the process, which is the failure this
  repository exists to prevent.
- **Make the library findable at run time.** On Windows copy `libnode.dll` next to the executable.
  On Unix give the target a `BUILD_RPATH` of `$ORIGIN` / `@loader_path`; `test/CMakeLists.txt`
  does both in one small function you can copy.

A consumer that calls a dependency *directly* - an embedder driving the loop with `uv_run`, say -
adds that library to its own link line. A shared library's dependencies are loadable, not linkable
through it, on macOS and Windows alike.

## 3. A Debug consumer

A Debug consumer needs a **dual** install: a stock triplet with `VCPKG_BUILD_TYPE` unset, which is
what makes the port build Release and Debug. A release-only install (vcpkg's community `*-release`
triplets, which CI uses to fit a job limit) has nothing under `debug/lib`, and on Windows a Debug
consumer cannot link a Release library at all - the exported config says so at configure time.

**If the reason for Debug is debugging your own code, use `RelWithDebInfo` instead.** It is the
release ABI - `/MT` or `/MD`, `NDEBUG`, `_ITERATOR_DEBUG_LEVEL=0` - with full debug information,
it works against any install, and it does not pay for a second build of Node.js.

## 4. Cross build: `x64-osx` from an arm64 Mac

```sh
rustup target add x86_64-apple-darwin     # cargo --target needs the target's standard library
```

then a preset with `"CMAKE_OSX_ARCHITECTURES": "x86_64"` and `VCPKG_TARGET_TRIPLET: x64-osx`. The
port builds its own host tools for the target as well - it passes `--no-cross-compiling` - so the
build and its tests execute x86_64 binaries on the arm64 machine, which needs Rosetta 2. There is
no Windows or Linux cross leg: neither has a supported story in this repository's matrix.

## 5. What you do not need

- **A triplet file.** Every recipe above except the clang-cl one in §6 is a stock triplet. This
  repository carries ten of its own and they are CI cells with `set(VCPKG_BUILD_TYPE release)`:
  six release-only variants of the shared and `/MD` cells, and the four clang-cl cells (ADR 0013).
- **`-DCMAKE_POLICY_DEFAULT_CMP0091=NEW`, or any CRT workaround for a dependency.** A dependency's
  own `cmake_minimum_required` cannot flip the CRT out from under you: vcpkg puts `/MT` or `/MD`
  into `CMAKE_C_FLAGS_RELEASE` and `CMAKE_C_FLAGS_DEBUG` itself (`scripts/toolchains/windows.cmake`),
  which is independent of policy `CMP0091`. Measured on c-ares 1.34.9, whose `CMakeLists.txt` asks
  for 3.5.0...3.10.0: its generated build file carries `/MT` on a static triplet.
- **A list of libraries to link.** The exported config describes the link line; that is what it is
  for, and on a static build it is the only readable description of it.

## 6. Windows, compiled by clang-cl

Node.js builds itself with clang-cl on Windows, and a consumer whose own code uses the `ClangCL`
toolset should build the dependency graph with the same compiler. vcpkg ships no clang-cl
triplet, so this is the one shape that needs a triplet file you supply. The community collection
is maintained by a vcpkg contributor (`walbourn/vcpkg`, branch `clangcltriplets`,
`triplets/community/x64-clangcl-*.cmake`); its shape is the requirement, not the file:

```cmake
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)          # or dynamic, matching your application
set(VCPKG_LIBRARY_LINKAGE static)      # or dynamic
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "<a toolchain that selects clang-cl>")
set(VCPKG_LOAD_VCVARS_ENV ON)
```

That toolchain has to do two things, and the second one is easy to miss:

1. select the compiler - `set(CMAKE_C_COMPILER/CMAKE_CXX_COMPILER .../clang-cl.exe)` plus the
   target flag (`-m64`, `--target=arm64-pc-windows-msvc`, ...);
2. include vcpkg's own platform file, `${VCPKG_ROOT}/scripts/toolchains/windows.cmake`, which
   writes `/MT` or `/MD` into `CMAKE_C_FLAGS_*` and sets `CMAKE_SYSTEM_NAME` and the processor.
   Without it every CMake-based dependency falls back to clang-cl's default (`/MD`), and a static
   triplet then cannot link: `simdutf.lib` and `libuv.lib` came back `MD_DynamicRelease` against
   node's `/MT` host tools (`LNK2038`, `LNK2019`) - measured. Inside the chainloaded file,
   `CMAKE_PARENT_LIST_FILE` is the vcpkg checkout's `scripts/buildsystems/vcpkg.cmake`, which is
   how the path is found in a try-compile too (`CMAKE_TOOLCHAIN_FILE` is empty there).

`VCPKG_LOAD_VCVARS_ENV ON` is the other line that matters. vcpkg loads vcvars for its own MSVC
triplets and skips it for anything else, so without it the make-based ports in the graph start
with no `INCLUDE` and no `LIB` and the first try-compile dies on `kernel32.lib` (measured; the
README's known limits records it). With it, the environment, the linker and the SDK's `rc.exe`
come from vcvars exactly as they do for a stock triplet.

The chainloaded toolchain is in this repository too, at
[`test/cmake/toolchains/clang-cl.cmake`](../test/cmake/toolchains/clang-cl.cmake), and it is the
part to copy: it selects the compiler, adds the target-machine flag, and includes vcpkg's own
`scripts/toolchains/windows.cmake`. It is written for a native build on a machine of the triplet's
architecture, which is what the four CI cells are. An explicit `NODE_PORT_LLVM_BIN` (used by the
port to choose its own compiler) is not needed here; vcvars puts the Visual Studio LLVM tree on
`PATH` and `LLVMInstallDir` covers a standalone one.

Then install with `--overlay-triplets=<the directory holding your triplet>` and this repository's
`overlay-ports`, and set `toolset: {value: ClangCL, strategy: set}` in your preset so your own
code is compiled by clang-cl too. ADR 0012 records what the graph needs on top of that - an
overlay of `vcpkg-make` - and it is already in `ports/`; ADR 0013 makes the four all-clang-cl
cells part of the CI matrix.

The stock triplets stay supported. ICU and OpenSSL force clang-cl inside their own portfiles, so
a consumer who never asks for a clang-cl triplet still gets a libnode whose Windows libraries
match the compiler Node.js uses.

## 7. Loading native addons

A product that embeds Node.js usually ends up loading at least one `.node` module - a serial
port driver, an image codec, a database client built with node-addon-api. Those modules call
`napi_*` functions that they do not define themselves. On Unix the dynamic loader finds them
in the process; on Windows the module has to be linked against whoever exports them.

**A static install:** the `napi_*` implementation is in the archives your executable linked,
so your executable has to export those symbols. CMake does that with one property:

```cmake
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE unofficial::node::node)
set_target_properties(my_app PROPERTIES ENABLE_EXPORTS ON)

add_library(my_addon MODULE addon.cpp)
set_target_properties(my_addon PROPERTIES PREFIX "" SUFFIX ".node")
target_include_directories(my_addon PRIVATE
  "$<TARGET_PROPERTY:unofficial::node::node,INTERFACE_INCLUDE_DIRECTORIES>")
target_compile_definitions(my_addon PRIVATE BUILDING_NODE_EXTENSION)
target_link_libraries(my_addon PRIVATE my_app)
```

Without `ENABLE_EXPORTS` the application itself works perfectly and the addon fails to load
with "The specified procedure could not be found". `BUILDING_NODE_EXTENSION` is what makes
`node_api.h` declare `napi_*` as `dllimport` instead of `dllexport`. `test/cases/addon` builds
exactly this shape and loads it; `test/cases/embed` is the executable it links against.

**A shared install:** `napi_*` is exported by `libnode.dll`, so link the addon against the
imported target the config exports instead of against your executable:

```cmake
target_link_libraries(my_addon PRIVATE unofficial::node::libnode)
```

Use the config's own `NODE_PORT_SHARED` variable to choose between the two. Do **not** use
`if(TARGET unofficial::node::libnode)`: once `find_package(unofficial-node)` has loaded a
config that mentions that name, CMake reports it as an existing target on a static install too
(measured on CMake 3.31), and the link then names a target that is not really there.

On macOS a `MODULE` target resolves its undefined symbols from the process; the addon case
passes `-Wl,-undefined,dynamic_lookup` explicitly rather than relying on the generator's
default. On Linux an ordinary `MODULE` already allows undefined symbols, and `-rdynamic` on
the executable (which `ENABLE_EXPORTS` adds) puts them in the dynamic symbol table.

The headers are the ones in `<prefix>/include/node`: `node_api.h`, `js_native_api.h`,
`node_version.h` and `node_buffer.h`. `NODE_MODULE_VERSION` from those headers has to match
`process.versions.modules`; `test/cases/addon` asserts it, because a mismatch is otherwise only
reported when a prebuilt addon is rejected.

### The C++ wrapper: node-addon-api

The C API above is what a `.node` module needs. A C++ addon written with `napi.h` gets its
headers from this repository's overlay port instead of the registry's:

```cmake
find_package(unofficial-node-addon-api CONFIG REQUIRED)
target_link_libraries(your_addon PRIVATE
  unofficial::node-addon-api::node-addon-api
  unofficial::node::node)
```

The overlay depends on the `node` port, installs only `napi.h` and its two companions, and
leaves `<node_api.h>` to `include/node` - the same header the runtime was built from. The
registry port instead depends on `node-api-headers`, which puts a second `node_api.h` in the
include path and a `lib/node.lib` (the `node.exe` import library) in the prefix; neither is
what an embedding engine links. The overlay also supports arm64 Windows, which the registry
port's `supports` expression excludes.

Scope: this is for addons compiled into an embedding engine. A project that builds a `.node`
module for an installed `node.exe` should use the registry port and must not put this overlay
on its port path. `test/cases/addon-cpp` builds the shape above.

## 8. Driving the loop, and calling into JavaScript

The embedding documentation gives the lifecycle - initialize once, create an environment, load,
spin, stop - but not the arrangement a host with its own main loop needs. Four arrangements are
in use, and `test/` exercises three of them on every push:

| The host... | What it gives up | Test |
|---|---|---|
| calls `node::SpinEventLoop(env)` on its main thread | that thread: the call blocks until the loop is empty or `node::Stop` runs | `cases/embed` |
| runs the whole lifecycle on a thread it created | nothing, but every exchange with JavaScript has to be queued | `cases/thread-loop` |
| pumps `uv_run(loop, UV_RUN_NOWAIT)` itself | it must also call `platform->DrainTasks(isolate)` | `cases/host-loop` |
| registers `uv_backend_fd(loop)` in its own reactor (Linux) | portability - Windows has no equivalent descriptor under IOCP | not tested here |

The third is what a UI toolkit or a game loop needs, and it has two details that are easy to
miss: `UV_RUN_NOWAIT` never blocks, so JavaScript cannot delay the host's own iterations; and
`DrainTasks` is a separate call because V8's platform queues - microtasks, worker callbacks -
are not something `uv_run` drains. `cases/host-loop` asserts that the script's timer fires
inside one of the host's iterations rather than before or after them.

A host that keeps its own loop also calls into JavaScript from it: "run this handler", "reload
this module". That call does not pass through Node.js's execution path the way a script does,
and nodejs/node#48760 reported that a `fetch` or `net` connection started from such a
`v8::Function::Call` after `LoadEnvironment` never reached the loop. On the pinned 26.13.x tree
it does: `cases/host-call` starts one connection from the script's own listen callback and one
from a host call made afterwards, pumps the same loop, and requires both to complete. That is
the contract to rely on, and the case turns a regression into a red test instead of a product
that hangs.

Two boundaries worth knowing before the first deployment:

- **`CommonEnvironmentSetup` takes no `IsolateSettings` and no `EnvironmentFlags`.** Both are
  reachable only through the lower-level `NewIsolate` / `CreateIsolateData` /
  `CreateEnvironment` path, which `cases/low-level` exercises. Three things cost time to
  discover: the environment has to be given `InitializeOncePerProcess`'s parsed
  `args()`/`exec_args()`, not an argv you built yourself; `LoadEnvironment(env, source)` returns
  the **module body's return value**, so a script without `return` evaluates to `undefined` -
  which is a valid `MaybeLocal`, not an error; and `kNoBrowserGlobals` does not do what its
  comment suggests. Measured, it makes `fetch`, `setTimeout` and `queueMicrotask` unavailable
  while `console` and `setImmediate` stay. `cases/low-level` asserts that table for both the
  flag and `kDefaultFlags`, so a host that relies on `setTimeout` - or means to hide `console` -
  finds out there rather than in production. Upstream's own low-level example
  (`test/embedding/embedtest.cc`) pairs the path with an `EmbedderSnapshotData`; the case here
  uses `node::NewContext` instead.
- **Two `ProcessInitializationFlags` are worth setting outside a command-line program.**
  `kDisableNodeOptionsEnv` makes the process ignore `NODE_OPTIONS`, so an ambient development
  setting cannot change an embedded runtime; `kNoDefaultSignalHandling` stops Node.js from
  installing its own SIGINT/SIGTERM handlers, which a GUI application or a service that owns its
  shutdown path cannot have.

- **The embedder snapshot API is available, and experimental.** `CreateForSnapshotting` /
  `CreateSnapshot` / `EmbedderSnapshotData::FromBlob` / `CreateFromSnapshot` are all in the
  installed header, and `cases/embedder-snapshot` builds a snapshot and starts an environment
  from it. Two constraints come from the API rather than from this port: every setup in one
  process has to use the same snapshot, so building and consuming belong in separate processes;
  and the consumer must pass no second `args` entry, because `StartExecution` treats one as a
  main module and tries to run it (`Cannot find module .../__node_anonymous_main`). The class
  documentation marks the API subject to change between Node.js versions, including ABI.
  **On Windows with a shared libnode this API is not available**: `EmbedderSnapshotData` is
  declared without `NODE_EXTERN`, so `node.exe` does not export it and `libnode.dll` (whose export
  list `tools/gen_node_def.cc` derives from that table) does not either - `FromBlob`/`ToBlob`
  fail at link time. The static Windows install and every POSIX shared install have it, because
  POSIX shared objects export everything by default. `cases/embedder-snapshot` is registered on
  those cells only.

Cross-thread work has one official channel: `napi_threadsafe_function` (N-API v4 or newer),
which queues a call and runs the JavaScript callback on the loop's thread. `uv_async_send` is
the lower-level version and only wakes the loop - `cases/loop-wakeup` uses it and carries the
payload itself. `node::Stop(env)` is the exception to "never touch the runtime from another
thread": it may be called from any thread and behaves like `worker.terminate()`.

## 9. Where this stops

The README's *Known limits* is the authoritative list. Three of its rows are worth reading before a
first build: the macOS deployment target comes from the dependency graph rather than from Node.js,
Visual Studio 2022 or newer is required, and consuming this repository substitutes its build for
twenty-one registry ports across the whole graph. Consuming it is also building it: the first
configure costs tens of minutes.

## 10. A GUI host: one process, one clock

For a project to copy rather than read, `examples/gui/` is this section as code: the same nine files
the cases execute, with a standalone CMakeLists and a README that says how to build them. The two
copies are compared byte-for-byte by `tools/check_gui_example.py` in lint, so the example cannot
become a version the tests no longer cover.

A UI toolkit is the shape this port exists for, and it is different from every recipe above in one
way: the host owns the main thread and the frame clock, and Node.js is the application runtime
inside it, not the program. `test/cases/gui` is the working version of this section - one
executable, a layout engine in the same process, and JavaScript driving the application.

```cmake
find_package(unofficial-node CONFIG REQUIRED)
find_package(yoga CONFIG REQUIRED)        # a layout engine, or skia, or both
find_package(libuv CONFIG REQUIRED)       # the host calls uv_run itself

add_executable(app main.cpp binding.cpp)  # WIN32 on Windows; see the note below
target_link_libraries(app PRIVATE
  unofficial::node::node
  yoga::yogacore
  $<IF:$<TARGET_EXISTS:libuv::uv_a>,libuv::uv_a,libuv::uv> Threads::Threads)
```

**The frame clock.** Never `node::SpinEventLoop` - it hands the thread to the runtime until the loop
empties, and a window cannot wait for that. Once per frame:

```cpp
uv_run(loop, UV_RUN_NOWAIT);        // timers, sockets, immediates: this frame's slice
platform->DrainTasks(isolate);      // V8 microtasks and worker callbacks are not uv's
```

`UV_RUN_NOWAIT` never blocks, so the host supplies the waiting. On Windows there is no descriptor
under IOCP to poll: wait with `MsgWaitForMultipleObjectsEx`, and use
`min(uv_backend_timeout(loop), time_to_next_frame)` as the timeout. On macOS tick the same two calls
from a `CFRunLoop` timer, because AppKit owns the main thread; on Linux poll `uv_backend_fd(loop)`
together with your X11 or Wayland descriptor. Only the Windows arrangement is exercised by a case
here; the other two are the documented shape, not a measured claim.

**Two flags that are not optional for an application.** `kDisableNodeOptionsEnv` (an ambient
`NODE_OPTIONS` in a developer shell must not change a shipped product) and `kNoDefaultSignalHandling`
(a window or a service owns its shutdown; Node.js must not install SIGINT/SIGTERM handlers behind it).

**The framework's native surface.** Compile your N-API module into the executable and register it -
application authors then write `require('ui-native')` with no node-gyp, no SDK, no rebuild:

```cpp
node::AddLinkedBinding(env, "ui-native", UiNativeInit, NODE_API_DEFAULT_MODULE_API_VERSION);
```

```js
// in the prelude the host evaluates before the application entry point
const Module = require('node:module');
const load = Module._load;
Module._load = function (request) {
  if (request === 'ui-native') return process._linkedBinding('ui-native');
  return load.apply(this, arguments);
};
```

`process._linkedBinding` is the supported accessor; the three lines above are all that makes
`require` resolve it. Keep the module on N-API rather than raw V8: N-API has an ABI stability
promise, so a Node.js upgrade does not rewrite your framework's boundary. Cross it **once per
frame** - one call that takes the frame's operations and returns the result - not once per property.

**The descriptor rule.** A GUI executable is `/SUBSYSTEM:WINDOWS` - `WIN32` in
`add_executable`, which then needs `wWinMain` or `/ENTRY:mainCRTStartup` - and may own no console.
If descriptors 1 and 2 are closed when the runtime starts, the next `open` in the process takes
descriptor 1, so every `printf` and every `console.log` is written into that application file -
silently: `process.stdout.isTTY` is `undefined`, `writable` is `true`, and nothing throws. Measured
on a static Windows install: 2204 bytes of diagnostics written into a file the process had opened for
its own use. `cases/gui` turns that measurement into a test (`gui.descriptor`): it starts the same
executable twice, once with the descriptors closed and once with them redirected, and asserts that
the file that took descriptor 1 catches the writes in the first run and stays empty in the second.
Give the runtime a definite sink before `InitializeOncePerProcess`:

```cpp
std::freopen("NUL", "w", stdout);   // or your own log file
std::freopen("NUL", "w", stderr);
```

**What the frame clock guarantees, and what it does not.** `cases/gui` asserts three of these on
every leg. One frame is one host iteration, even when the frame's own code blocks for 40 ms - the
host cannot advance while JavaScript runs, so a long frame is a delayed frame, not a reordered one.
Work queued inside a frame (microtasks, promises, immediates) is drained before the next frame runs,
which is what lets a state update and the paint it belongs to stay in that order. And
`uv_backend_timeout` is 0 whenever the host has work queued, so it is a *cap*, not a sleep: a host
that waits on a window message with `min(uv_backend_timeout(loop), frame_budget)` polls again
immediately in that case, and that is the correct behaviour rather than a busy loop to fix.

**State belongs to the environment, not to the process.** A framework's node tree outlives a frame
but must not outlive the environment it was built for: a reload creates a second environment, and it
has to start from the default tree rather than inherit the previous session's. N-API has the
mechanism - `napi_set_instance_data` with a finalizer - and `gui.reload` runs two environments in one
process to prove the second one is clean. A process global passes a single-environment test and then
shows the previous session's layout after the first reload.

**A framework layer, and what it costs.** The layer a product puts on top of the host is in
`cases/gui` too, and it is the part worth copying: `core.cpp` keeps the retained tree and takes a
binary **op stream** (`ui.apply(bytes)`), `framework.js` is a reconciler with `h()`, an index-based
keyless diff, a root that owns the frame, and a press walk with capture then bubble. The numbers the
cases assert: a 15-node tree mounts in **62 ops in one crossing**; changing one value costs **1 op**;
a re-render with identical state costs **0 ops** and does not repaint; removing a child frees its
subtree. Two protocol details that are easy to get wrong, both now tested: **colours must travel as
u32** - a float32 property rounds `0xFF40A060` to `0xFF40A000` - and **Yoga's layout values are
parent-relative**, so the display list and the hit test both accumulate the parent's origin, or every
nested node answers the wrong rectangle.

**Text is measured in cells, not bytes.** The demo application is localized (`zh-CN` and `en-US`,
switched by a click), the counter goes through `Intl.NumberFormat`, and the list order is what
`Intl.Collator` says it should be. The one thing that breaks the moment a non-ASCII string arrives is
measurement: the first version of `core.cpp` sized text by its UTF-8 length, which made a
three-character Chinese label 9 cells instead of 6 and pushed everything after it to the right. The
metric now decodes UTF-8 and counts **terminal cells** - two for the East Asian wide and fullwidth
blocks, none for combining marks - which is what a framework needs before it has a font to ask.
`framework.i18n` asserts both halves: that ICU answers the localized month name, the pinyin
collation order and the grouped number (a small-icu build does not), and that those strings reach
the display list unchanged and are measured 48 / 40 / 32 px where the metric says they should be.

**Keyed children keep identity across a reorder.** Without keys the reconciler matches children by
position: a sort patches three text nodes in place, which is *cheaper* in ops and wrong, because the
handle that used to be row `a` now shows `c` and every bit of state attached to it moved with the
slot instead of the row. Give a child a `key` and the diff matches by key, emits a move (the core's
INSERT already detaches before it attaches), and keeps the handles. `framework.keys` asserts one op
for a three-row reorder, one op for a removal, and that an unkeyed reorder loses identity while
spending more.

**Focus and keys use the same walk as the pointer.** Focus is another native state (`setFocus`, a
focus colour, no diff), clicking a focusable row takes it, Tab walks the tree in order with
wrap-around and Shift+Tab backwards. A key is dispatched from the focused node up, capture first and
bubble second, so a container can own shortcuts for its children. `framework.focus` drives all of
it headlessly; the window maps `WM_KEYDOWN` for Tab, Enter, Space, Escape and the arrows into the
same entry point.

**IME composition is a sequence, and the preedit belongs to the UI.** An input method does not
deliver a finished character: it starts a composition, sends the current string and caret on every
keystroke, and finally commits or cancels. Every step goes through `walk` - the same capture/bubble
route keys take - so the editable node can hold the preedit while its ancestors observe it. Only
`commit` changes the field's value; `end` clears the preedit without it. The visible caret and the
mixed-script string have to be measured by the same cell rule as everything else (`你` is two cells,
`hao` three), which `framework.ime` asserts alongside the event order.

A focus colour alone is not a focus indication everyone can see, so both renderers also draw a
one-pixel ring around the focused box, in a contrasting colour chosen from the fill.

**Hover and press are states, not events.** A pointer over a node, or a node held down, changes the
colour that node paints - inside the core, with **zero ops and no JavaScript re-render**. What crosses
the boundary is one question per mouse move: "did the hovered node change", so the host knows whether
to repaint. Three props carry it (`color`, `hoverColor`, `pressColor`), the pressed state wins over the
hover state, and a click is a press and a release on the **same** node - a state machine the case
drives without a window (`framework.events`) and the window drives from `WM_LBUTTONDOWN` /
`WM_LBUTTONUP`.

**Text wrapping and truncation belong to the measure callback.** A renderer cannot decide where a
paragraph breaks: the layout engine has to reserve the height before anything is painted. Text nodes
therefore carry a Yoga measure function, and the core wraps inside it - break opportunities between
any two East Asian characters (Chinese has no spaces), between words for Latin text, a closing
punctuation that may not start a line, and an ellipsis when a single-line label does not fit. The
display list hands the renderer the lines the engine decided on, plus the width those lines measure,
because a stretched text node's box is the container's width and its glyphs are not.

**Scrolling is a paint offset, not a layout input.** A scroll container has a definite viewport, a
`clip` flag and a `scrollY` offset; its children keep the positions the layout engine gave them, and
the offset moves the paint. Three layers have to agree, and `framework.scroll` asserts all three: the
display list does not emit rows outside the viewport and stamps the clip rectangle on the ones it
does, the hit test walks the same offset and refuses points outside the clip, and nothing in the
layout changes when the offset moves (the node count and every height stay put). The offset is
clamped in the core, which is the only place that knows both the content height and the viewport -
the wheel handler just asks for a delta.

Two flexbox facts that bite here, both now used by the demo: a scrolling panel needs a **definite**
viewport height, because a column otherwise sizes itself to the content it is supposed to clip; and a
flex child's default minimum is its content, so `minHeight: 0` is what lets a child be shorter than
what it holds. Without either, the panel grows to 1042 px inside a 600 px window - measured.

**Two painters, one display list.** The window draws through a `Renderer`: GDI always, Skia when the
project is configured with `-DNODE_TEST_SKIA=ON` and the manifest's `skia` feature is installed.
`Renderer` has `Draw` and `Snapshot` on every platform and `Present` only on Windows - a device
context is a Windows idea - which is what lets `gui.skia` assert the four pointer states from raw
pixels on a Linux runner: the same display list, the same renderer, no window. The
Skia backend is the one that answers the font question properly: `SkFontMgr_New_DirectWrite()` gives
the platform's typeface database, the preferred family comes from the locale (`Microsoft YaHei` for
`zh-CN`, `Segoe UI` otherwise), and any character that family has no glyph for is looked up by code
point with `matchFamilyStyleCharacter` and drawn as its own run. GDI's font *linking* does something
similar behind your back, which is exactly why it is not the backend to rely on for a mixed-script UI.

**An exception in a frame must not stop the clock.** Install `uncaughtException` on the host side
(the prelude is the natural place), report it to the user, and keep pumping; `gui.resilience` throws
from a frame's callback and asserts the following frames still run. Node.js reports the exception to
that handler instead of taking the process down, which for a GUI is the difference between an error
dialog and a vanished window.

**Three things not to do.** Do not link a copy of a dependency libnode already externalizes - link
the same vcpkg target, and you get one copy; a second build of it is what the port exists to
prevent. Do not call into the isolate from another thread: `napi_threadsafe_function` queues a call
onto the loop's thread, and `uv_async_send` only wakes it. Do not build Debug against a release-only
install - use `RelWithDebInfo`, or a dual triplet; the config refuses the mismatch at configure time.

**A window, on Windows.** `cases/gui` also builds `gui_window`: a Win32 window whose message loop is
the frame clock, with `WM_LBUTTONDOWN` turned into `root.press`, `WM_SIZE` into a re-layout and
`WM_PAINT` into a draw of the display list (GDI, double-buffered). It is the demo a person clicks,
and `--self-test` runs the same binary with a hidden window so the drawing path is covered in CI.
That is a window *backend*, not a window *system*: no GPU context, no IME, no text shaping - the
sentence below still holds for the other two platforms.

**What this does not cover.** A cross-platform window system, GPU contexts, text shaping and IME
belong to the graphics and window layers, not to this port. Loading addons from a GUI host is section 7's `ENABLE_EXPORTS`
requirement, unchanged.

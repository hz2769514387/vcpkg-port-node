# A GUI host you can copy

This is the consuming side of the port's GUI story, written as a project you can lift into your own
repository. `test/cases/gui/` is the executable specification - it asserts every claim - and this
directory is the same code without the assertions, in the shape a product would actually build.
`tools/check_gui_example.py` keeps the nine shared files byte-identical between the two, so the
example cannot quietly become a version the tests no longer cover.

## What is here

| File | Role |
|---|---|
| `core.cpp` | The C++ half: a retained tree of handles driven by a binary op stream, Yoga layout with a measure callback for text, hit testing with scrolling and clipping, pointer state and focus |
| `framework.js` | The JS half: `h()`, a reconciler (keyed where children have keys), a root that owns the frame, capture/bubble events, Tab order and IME composition |
| `demo.js` | An application: localized labels, a counter, a keyed list, an editable field and a scrollable panel |
| `main.cpp` | The headless host: Node.js bootstrapped with the flags a GUI needs, one pump per frame |
| `window.cpp` | The same host with a Win32 message loop; mouse, wheel, keyboard and IME messages go into the tree |
| `renderer.h`, `render_gdi.cpp`, `render_skia.cpp` | One display list, two painters. GDI always; Skia with `GUI_WITH_SKIA=ON` |
| `window-app.js` | The two globals the host calls: `__gui_frame` (one display list per frame) and `__gui_pointer` / `__gui_key` / `__gui_ime` |

## Build it

Use the same triplet that built the port. On Windows, a static CRT install means a static CRT here:

```sh
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -T ClangCL \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_TARGET_TRIPLET=x64-windows-static-clang \
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded \
  -DCMAKE_PREFIX_PATH="<the prefix where unofficial-node and yoga are installed>"
cmake --build build --config Release
```

The path is **not** something this example can guess: the overlay port and yoga may live in your
own vcpkg tree or in a consumer manifest. Point `CMAKE_PREFIX_PATH` at the install tree that
contains `share/unofficial-node` and `share/yoga`.

For the Skia painter, add `-DGUI_WITH_SKIA=ON` and put the `skia` port in the same tree:

```sh
cmake -S . -B build -DGUI_WITH_SKIA=ON -DVCPKG_MANIFEST_FEATURES=skia ...
```

Skia is off by default for the reason `docs/consumer-recipes.md` §10 gives: it is a large graph, and
a leg that asks for it should say so.

## Run it

```sh
# headless: boots the runtime and lays the tree out, no window needed
./build/Release/gui_host.exe headless.js 1

# the window (Windows only)
./build/Release/gui_window.exe window-app.js
```

In the window: click the blue box (hover lightens it, holding darkens it, releasing increments the
count), Tab moves focus between the list rows and Enter or Space selects one, the wheel scrolls the
right-hand panel, clicking that panel switches the whole tree between `zh-CN` and `en-US`, and the
editable field above it accepts a real IME composition with its preedit visible before commit.

The implication you should take away is not that this is a widget set. It is the **boundary**: one
call into JavaScript per frame, one binary buffer back, handles instead of pointers, and the
runtime's own loop rather than a second one. Everything else is replaceable.

## What is deliberately not here

No GPU context, no text shaping beyond a cell metric, no cross-platform window backend. Those
belong to a graphics stack's contract. The port's guarantee ends at "a consumer can own its main
thread and still use Node.js".

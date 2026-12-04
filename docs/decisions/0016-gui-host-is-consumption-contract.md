# 0016 - The GUI host is part of the consumption contract

Status: Accepted
Date: 2026-12-01

## Context

The question that reaches this repository most often is not "does it link" but "can my product
use it": a desktop application with a window, a layout engine and a graphics stack, with the
application logic in JavaScript. `test/` answers pieces of that. `cases/host-loop` proves a host
can own the loop and pump `uv_run(UV_RUN_NOWAIT)`; `cases/addon` proves a consumer-built addon
loads; `cases/embed` proves the executable behaves like `node.exe`. None of them proves the three
together, which is the arrangement a UI toolkit actually ships, and none of them puts a third-party
layout engine in the same process as the runtime. The prose in `docs/consumer-recipes.md` §8
described the pump with no red test behind it - the gap ADR 0014 closed for addons.

Measured on a static `x64-windows-static-clang` install with yoga 3.2.1 built for the same triplet,
before this decision (a probe outside the repository, 2026-12-01):

- one executable, 114 MB, boots Node.js v26.13.1, registers a N-API module with
  `node::AddLinkedBinding`, runs a yoga layout pass and three host-driven frames, exit code 0. The
  layout numbers match arithmetic on the tree (800x600, padding 10, gap 8: header 120x40 at (10,10),
  body 544 wide at (138,10), sidebar 100x60 at (690,10)).
- A N-API module compiled into the executable is reachable as `require('ui-native')` from
  application JavaScript, with no build step on the application's side. `NODE_MODULE_REGISTER` does
  not exist in Node.js 26's headers; `AddLinkedBinding` does, and a three-line `Module._load` shim
  is what turns it into a `require` name.
- A `/SUBSYSTEM:WINDOWS` process whose descriptors 1 and 2 are closed before the environment starts
  is a trap: the next `open` takes descriptor 1, so all diagnostics are written into that
  application file. Measured: 2204 bytes written into a file the probe had opened, with
  `process.stdout.isTTY === undefined`, `writable === true` and no exception. Redirecting descriptors
  1 and 2 to `NUL` before `InitializeOncePerProcess` keeps that file at 0 bytes.

The graphics half could not be measured here at all: the registry `skia` port fetches `piex` and
`dng_sdk` from `android.googlesource.com` and `partition_alloc`, `jinja2` and `markupsafe` from
`chromium.googlesource.com` through `vcpkg_from_git`, and on this machine `git` is configured with a
proxy that is not running while direct access is reset. Writing skia code that has never been
compiled would put an unverified example in the one directory consumers copy from.

## Decision

A host that owns the main thread, the frame clock and a layout engine, with Node.js as the
application runtime, is a supported consumption shape, and it is verified by CI.

- `test/cases/gui` is that shape: one executable linking `unofficial::node::node` and
  `yoga::yogacore`, pumping `uv_run(UV_RUN_NOWAIT)` plus `DrainTasks` once per frame, publishing
  its N-API module with `node::AddLinkedBinding`. It runs on every leg, in the `smoke` label, as six
  cases that share the executable rather than one test that starts:
  - `gui.host` - the shape: frames, the layout numbers, the linked binding;
  - `gui.frame_clock` - a 40 ms frame does not advance the clock, queued work drains before the next
    frame, and `uv_backend_timeout` reports a pending timer when nothing else is queued;
  - `gui.state` - the node tree is state: an update made in one frame is still there in the next,
    `reset` restores the default, and an unknown id is a JS `RangeError` rather than a crash;
  - `gui.resilience` - an exception thrown from a frame does not stop the following frames;
  - `gui.reload` - two environments in sequence, and the second starts from a clean tree, which is
    what forces the framework's state into N-API instance data instead of a process global;
  - `gui.descriptor` - the descriptor trap and the redirect fix, asserted by a driver that compares
    the file which took descriptor 1 in both runs.

- The same directory carries the layer a product builds *on* the host, so the contract is proven end
  to end rather than up to the host's edge: `core.cpp` keeps a retained tree and takes a binary op
  stream (`ui.apply(bytes)`), `framework.js` is the reconciler (`h()`, index-based keyless diff, a
  root that owns the frame, a capture-then-bubble press walk), and four cases pin the behaviour:
  `framework.mount` (15 nodes, 62 ops, one crossing), `framework.update` (one value change = 1 op;
  an identical re-render = 0 ops and no repaint; a removal frees the subtree), `framework.events`
  (hit test, capture before bubble, a press with no handler changes nothing) and
  `framework.protocol` (malformed frames and unknown handles are errors, not partial applies), and
  `framework.i18n` (ICU's localized month name, pinyin collation and grouped number reach the display
  list, and a Chinese label is measured in terminal cells - 48 px for three wide characters - rather
  than in UTF-8 bytes, which is what the first metric did), and `framework.text` (wrapping and
  truncation happen inside Yoga's measure callback, because the height has to be reserved before
  anything is painted), and `framework.scroll` (a clipped viewport: rows outside it are not emitted,
  the clip travels with every entry, the hit test respects it, and the offset moves the paint without
  touching the layout), `framework.keys` (keyed children keep their handles through a one-op reorder)
  `framework.focus` (click takes focus, Tab wraps, and a key capture-bubbles from the focused
  node) and `framework.ime` (a composition is a sequence, the preedit is UI state, and only commit
  changes the value).
- The window has two painters behind one `Renderer` interface. GDI is always built and is what the
  self-test asserts a pixel on; Skia is built only with `-DNODE_TEST_SKIA=ON` and the manifest's
  `skia` feature, and is where the font question is answered properly (a system font manager per
  platform, a preferred family per locale, per-code-point fallback). The two backends consume the
  same display list, which is the property that keeps them from drifting: `gui.window` and
  `gui.window_skia` assert the same four colours in the same order, and `gui.skia` asserts them
  again through `Renderer::Snapshot` on platforms where no window exists - `skia.yml` runs it on
  Linux, which is the only place `render_skia.cpp`'s font fallback is exercised outside Windows.
- `yoga` joins `test/vcpkg.json` as an ordinary dependency. It is a small CMake port - 22 s measured
  on Windows - and the case needs a real third-party layout engine rather than a stand-in.
- `docs/consumer-recipes.md` §10 states the shape, including the descriptor rule the case cannot
  assert (a test process has a console) and the three prohibitions: no second copy of an
  externalized dependency, no isolate access from another thread, no Debug against a release-only
  install.
- The graphics half is deliberately not in this case. It becomes its own issue (#158): a manifest
  **feature** that pulls the `skia` port, a draw case compiled only when the feature is on, and a
  non-blocking CI leg per platform. A feature rather than a dependency is what keeps the blocking
  matrix's cost where it is today.

## Consequences

- Every leg installs one more dependency and links one more archive. `cases/gui` adds about four
  seconds of ctest, measured locally on a static install, for six cases.
- The case cannot assert what a runner cannot observe: no window is created and no GPU context is
  made. The descriptor behaviour *is* asserted (`gui.descriptor`), through a driver rather than a
  ctest case, because the process under test closes the very descriptor ctest would read.
- The shape is now versioned end to end: a later change that breaks `uv_run(UV_RUN_NOWAIT)`
  interleaving, `AddLinkedBinding`, the layout call, the per-environment state, the
  drain-before-next-frame ordering, or the op stream's encoding fails a case rather than a product.
- Lists whose children all carry a `key` are matched by key and emit moves; everything else is
  positional. The choice is made per child list, so a static tree pays no bookkeeping and a real
  list keeps its handles through a reorder.
- Hover, press and focus are native state, so none of them goes through the reconciler; they paint
  from the core and ask only for a repaint. Keyboard follows the pointer's capture-then-bubble walk,
  and the window maps only the keys a framework needs (Tab, Enter, Space, Escape, arrows).
- Adding the graphics leg is an additive change (a manifest feature plus an experimental leg), so
  the cost of skia's 26-package graph never lands on the blocking path by accident.

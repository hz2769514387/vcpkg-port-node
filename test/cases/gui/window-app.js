'use strict';
// The application a window shows: the same framework and the same demo, driven by the host - one
// call per frame to hand it a display list, one call per click to hand it a pointer.
//
// The render is guarded by a version counter rather than called every frame, because a window that
// repaints when nothing moved is a battery bug with a friendly face.
const { Root } = require('./framework.js');
const { initialState, setLocale, view } = require('./demo.js');

const root = new Root(800, 600);
const state = initialState();
// The window starts in Chinese on purpose: a UI that has never rendered a non-ASCII string has
// never been looked at, and clicking the right-hand panel swaps the whole tree between locales.
setLocale(state, 'zh-CN');
let version = 0;
let shown = -1;

// -> the display list, or null when nothing changed since the last frame.
globalThis.__gui_frame = (width, height) => {
  root.width = width;
  root.height = height;
  if (version !== shown) {
    root.render(view(state));
    shown = version;
  }
  const frame = root.flush();
  return frame === null ? null : frame.display;
};

// -> whether a handler ran. The host uses it to decide whether to invalidate the window.
globalThis.__gui_pointer = (x, y) => {
  const result = root.press(x, y);
  if (result.handled) {
    version += 1;
  }
  return result.handled;
};

globalThis.__gui_state = state;

'use strict';
// The application a window shows: the same framework and the same demo, driven by the host - one
// call per frame to hand it a display list, three kinds of pointer call to hand it the mouse.
//
// Hover and press do not re-render anything: they change which colour the core paints a node with,
// and this file only notices that the *display* has to be rebuilt. That is the difference between a
// UI that reacts at frame rate and one that reacts at IPC rate.
const { Root } = require('./framework.js');
const { initialState, setLocale, view } = require('./demo.js');

const root = new Root(800, 600);
const state = initialState();
// The window starts in Chinese on purpose: a UI that has never rendered a non-ASCII string has
// never been looked at, and clicking the right-hand panel swaps the whole tree between locales.
setLocale(state, 'zh-CN');

let version = 0;
let shown = -1;
let painted = '';
// A wheel moves a paint offset without touching the tree, so the next frame has to rebuild the
// display list even though the diff is empty - same reason the pointer signature exists.
let scrolling = false;

function pointerSignature() {
  const stats = root.stats();
  return `${stats.hover}:${stats.pressed}`;
}

// -> the display list, or null when nothing changed since the last frame.
globalThis.__gui_frame = (width, height) => {
  root.width = width;
  root.height = height;
  if (version !== shown) {
    root.render(view(state));
    shown = version;
  }
  const frame = root.flush();
  if (frame !== null) {
    painted = pointerSignature();
    return frame.display;
  }
  if (scrolling) {
    scrolling = false;
    painted = pointerSignature();
    return root.repaint();
  }
  // A repaint without a diff: the pointer state changed, so the colours did.
  const now = pointerSignature();
  if (now !== painted) {
    painted = now;
    return root.repaint();
  }
  return null;
};

// type: 'move' | 'down' | 'up'. -> whether a handler ran (only a click can).
globalThis.__gui_pointer = (type, x, y, delta = 0) => {
  if (type === 'move') {
    root.move(x, y);
    return false;
  }
  if (type === 'down') {
    root.down(x, y);
    return false;
  }
  if (type === 'up') {
    const result = root.up(x, y);
    if (result.handled) {
      version += 1;
    }
    return result.handled;
  }
  if (type === 'wheel') {
    // `delta` is the raw wheel delta; a notch is 120 units, and the demo scrolls one line per notch.
    const handled = root.wheel(x, y, delta / 120 * 16);
    scrolling = scrolling || handled;
    return handled;
  }
  return false;
};

// Keys change focus or fire a handler, both of which are core state rather than a tree diff.
globalThis.__gui_key = (name, shift) => {
  const handled = name === 'Tab' ? root.tab(shift) : root.key(name);
  scrolling = scrolling || handled;
  return handled;
};

// An IME composition arrives as a sequence of native events; the framework turns each into the
// same capture/bubble walk a key takes.
globalThis.__gui_ime = (type, text, cursor) => {
  const handled = root.ime(type, text, cursor);
  scrolling = scrolling || handled;
  return handled;
};

// The renderer picks a preferred font family from this, before it starts falling back per glyph.
globalThis.__gui_locale = () => state.locale;

globalThis.__gui_state = state;

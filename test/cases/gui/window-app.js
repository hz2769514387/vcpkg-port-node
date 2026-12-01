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
  // A repaint without a diff: the pointer state changed, so the colours did.
  const now = pointerSignature();
  if (now !== painted) {
    painted = now;
    return root.repaint();
  }
  return null;
};

// type: 'move' | 'down' | 'up'. -> whether a handler ran (only a click can).
globalThis.__gui_pointer = (type, x, y) => {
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
  return false;
};

// The renderer picks a preferred font family from this, before it starts falling back per glyph.
globalThis.__gui_locale = () => state.locale;

globalThis.__gui_state = state;

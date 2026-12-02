'use strict';
// A reload: two environments in sequence in one process, which is what a framework does when the
// application's JavaScript is replaced without restarting the window.
//
// The interesting part is not that the second environment runs - `cases/lifecycle` proves that - but
// that it starts from a *clean* tree. A framework whose state lives in a process global passes the
// single-environment test and then shows the previous session's layout after a reload.
const ui = require('ui-native');

const env = globalThis.__gui_env;

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function headerWidth() {
  for (const box of ui.layout(800, 600)) {
    if (box.id === 'header') {
      return box.width;
    }
  }
  return -1;
}

let frame = 0;

function render() {
  if (frame === 0) {
    // Both environments start here, and both must see the default tree.
    assert(headerWidth() === 120,
      `env ${env} starts with header ${headerWidth()}, expected the default 120`);
    if (env === 0) {
      // Leave something behind for the second environment to inherit if the state were global.
      ui.setWidth('header', 200);
    }
  } else if (frame === 1) {
    if (env === 0) {
      assert(headerWidth() === 200, `env 0 lost its own update: header ${headerWidth()}`);
      console.log('gui: reload env 0 mutated header to 200');
    } else {
      assert(headerWidth() === 120,
        `env ${env} inherited the previous environment's tree: header ${headerWidth()}`);
      console.log('gui: reload env 1 started from the default tree');
    }
    globalThis.__gui_frames = frame + 1;
    globalThis.__gui_done = true;
    return;
  }
  frame += 1;
  setImmediate(step);
}

function step() {
  try {
    render();
  } catch (error) {
    fail(error && error.message ? error.message : String(error));
  }
}

if (ui.api !== 2) {
  fail(`the linked binding reports api ${ui.api}, expected 2`);
} else {
  step();
}

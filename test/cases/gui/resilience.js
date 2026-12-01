'use strict';
// A frame that throws must not stop the window.
//
// This is the failure mode every real application hits on day one: a component's handler throws.
// Node.js reports an uncaught exception to the host; a GUI host installs a handler, shows the error
// somewhere, and keeps pumping frames. The assertion here is that the clock keeps running after an
// exception thrown from a frame's own callback - if it did not, the window would freeze on the first
// bug instead of the first crash report.
const ui = require('ui-native');

const FRAMES = 5;
const seen = [];
process.on('uncaughtException', (error) => {
  seen.push(error && error.message ? error.message : String(error));
});

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

let frame = 0;

function render() {
  ui.layout(800, 600);
  if (frame === 1) {
    // Thrown from a different callback, not from this frame body: the host's pump is what has to
    // survive it.
    setImmediate(() => {
      throw new Error('boom');
    });
  }
  frame += 1;
  if (frame < FRAMES) {
    setImmediate(step);
    return;
  }
  assert(seen.length === 1, `the handler saw ${seen.length} exceptions, expected 1`);
  assert(seen[0] === 'boom', `the handler saw '${seen[0]}', expected 'boom'`);
  assert(frame === FRAMES, `the clock stopped at frame ${frame}, expected ${FRAMES}`);
  console.log(`gui: resilience survived '${seen[0]}' and still rendered ${frame} frames`);
  globalThis.__gui_frames = frame;
  globalThis.__gui_done = true;
}

function step() {
  try {
    render();
  } catch (error) {
    globalThis.__gui_error = error && error.message ? error.message : String(error);
    globalThis.__gui_done = true;
  }
}

step();

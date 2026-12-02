'use strict';
// The application half of the GUI case: a component tree, a layout pass per frame, and nothing else.
//
// It uses the framework surface exactly as a product's code would - `require('ui-native')` - and
// asserts the three properties the case exists for:
//
//   1. the layout engine ran in this process and returned the numbers the tree implies;
//   2. every frame the script renders happens in exactly one host iteration (one clock);
//   3. the surface came from a linked binding, not from a .node file built on the side.
const ui = require('ui-native');

const WIDTH = 800;
const HEIGHT = 600;
const FRAMES = 3;
// 800x600, padding 10, gap 8, header 120 wide, sidebar 100 wide:
//   content 780 = 120 + 8 + body + 8 + 100  ->  body 544
//   content 580 = height 600 - padding 20   ->  body 580 (height: 100%)
const EXPECTED = {
  header: { x: 10, y: 10, width: 120, height: 40 },
  body: { x: 138, y: 10, width: 544, height: 580 },
  sidebar: { x: 690, y: 10, width: 100, height: 60 },
};

function fail(message) {
  globalThis.__gui_error = String(message);
  globalThis.__gui_done = true;
}

function close(actual, expected, what) {
  if (typeof actual !== 'number' || !Number.isFinite(actual)) {
    throw new Error(`${what} is not a finite number: ${actual}`);
  }
  if (Math.abs(actual - expected) > 0.5) {
    throw new Error(`${what} is ${actual}, expected ${expected}`);
  }
}

function checkLayout(boxes) {
  if (!Array.isArray(boxes) || boxes.length !== 3) {
    throw new Error(`layout returned ${Array.isArray(boxes) ? boxes.length : typeof boxes} boxes, expected 3`);
  }
  const seen = boxes.map((box) => box.id);
  const expected = Object.keys(EXPECTED);
  if (seen.join(',') !== expected.join(',')) {
    throw new Error(`layout returned ${seen.join(',')}, expected ${expected.join(',')}`);
  }
  for (const box of boxes) {
    const want = EXPECTED[box.id];
    close(box.x, want.x, `${box.id}.x`);
    close(box.y, want.y, `${box.id}.y`);
    close(box.width, want.width, `${box.id}.width`);
    close(box.height, want.height, `${box.id}.height`);
  }
}

// A frame is: ask for the layout, then (in a product) draw it. Here the "draw" is one line of text,
// so a CI log shows what the tree looked like.
function draw(boxes) {
  return boxes.map((box) => `${box.id} ${box.x},${box.y} ${box.width}x${box.height}`).join(' | ');
}

let frame = 0;
let previousIteration = null;

function render() {
  const boxes = ui.layout(WIDTH, HEIGHT);
  checkLayout(boxes);

  // `__gui_iteration` is the host's frame counter, stamped before each pump. The very first frame
  // runs while the script loads, before any pump, so there is no stamp to compare yet.
  const iteration = globalThis.__gui_iteration;
  if (typeof iteration === 'number') {
    if (previousIteration !== null && iteration !== previousIteration + 1) {
      throw new Error(`frame ${frame} ran in host iteration ${iteration}, the previous one in ${previousIteration}`);
    }
    previousIteration = iteration;
  }

  frame += 1;
  if (frame === 1) {
    console.log(`gui: binding ui-native api=${ui.api}`);
    console.log(`gui: layout ${draw(boxes)}`);
  }
  if (frame < FRAMES) {
    setImmediate(step);
  } else {
    // A timer after the last frame, so finishing takes more than immediates: the host's pump has to
    // keep running for the case to end, exactly as a window that is waiting for its next message.
    globalThis.__gui_frames = frame;
    setTimeout(() => {
      globalThis.__gui_done = true;
    }, 2);
  }
}

function step() {
  try {
    render();
  } catch (error) {
    fail(error && error.message ? error.message : error);
  }
}

if (ui.api !== 2) {
  fail(`the linked binding reports api ${ui.api}, expected 2`);
} else {
  step();
}

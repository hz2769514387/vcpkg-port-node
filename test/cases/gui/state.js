'use strict';
// The tree is state, not a value recomputed from JavaScript every frame.
//
// A framework that rebuilt its node tree per call would pass the shape test and fail every real
// application: a prop update made in frame N has to still be there in frame N+1, and a layout pass
// that nobody asked for must not undo it. `setWidth` is what a component's props become; `reset` is
// what a reload does.
const ui = require('ui-native');

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function boxes() {
  const byId = {};
  for (const box of ui.layout(800, 600)) {
    byId[box.id] = box;
  }
  return byId;
}

function expect(actual, expected, what) {
  assert(Math.abs(actual - expected) <= 0.5, `${what} is ${actual}, expected ${expected}`);
}

let frame = 0;
let mutated = null;

function render() {
  if (frame === 0) {
    ui.reset();
    const first = boxes();
    expect(first.header.width, 120, 'frame 0 header.width');
    expect(first.body.width, 544, 'frame 0 body.width');
    expect(first.sidebar.x, 690, 'frame 0 sidebar.x');
    // The update lands in the next layout pass, not in this one - "the frame owns the layout".
    ui.setWidth('header', 200);
  } else if (frame === 1) {
    mutated = boxes();
    expect(mutated.header.width, 200, 'frame 1 header.width after setWidth');
    expect(mutated.body.width, 464, 'frame 1 body.width after setWidth');
    expect(mutated.sidebar.x, 690, 'frame 1 sidebar.x - the row still ends where it did');
  } else if (frame === 2) {
    // Nothing touched the tree this frame: the value from frame 1 has to survive.
    const again = boxes();
    expect(again.header.width, 200, 'frame 2 header.width after an untouched frame');
    ui.reset();
    const afterReset = boxes();
    expect(afterReset.header.width, 120, 'frame 2 header.width after reset');
  } else if (frame === 3) {
    let wrongId = null;
    try {
      ui.setWidth('nope', 10);
    } catch (error) {
      wrongId = error;
    }
    assert(wrongId !== null, 'setWidth on an unknown id did not throw');
    assert(wrongId.name === 'RangeError', `setWidth on an unknown id threw ${wrongId.name}`);

    let wrongArity = null;
    try {
      ui.setWidth('header');
    } catch (error) {
      wrongArity = error;
    }
    assert(wrongArity !== null, 'setWidth with one argument did not throw');
    assert(wrongArity.name === 'TypeError', `setWidth with one argument threw ${wrongArity.name}`);

    console.log(`gui: state header ${mutated.header.width} body ${mutated.body.width}`);
    console.log('gui: state survived a frame, reset restored, errors are JS errors');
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

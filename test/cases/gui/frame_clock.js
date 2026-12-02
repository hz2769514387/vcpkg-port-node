'use strict';
// What the frame clock promises, measured rather than described.
//
//   * one frame is one host iteration, even when the frame blocks for 40 ms;
//   * work queued in a frame (microtasks, promises, immediates) is drained before the next frame
//     runs - a framework's state updates land before the paint they belong to;
//   * `uv_backend_timeout`, the number the host caps its own wait with, reports a pending timer when
//     nothing else is queued. The last part is why the script stops scheduling immediates before it
//     waits: a queued immediate is work the host must run, so libuv answers 0 ("poll again"), and a
//     0 would say nothing about the timer.
const ui = require('ui-native');

const BLOCK_MS = 40;
const TIMER_MS = 120;
const trace = [];
let frame = 0;
let previousIteration = null;
let blockedAt = 0;
let timerScheduledAt = 0;
let timerFiredAt = 0;
let timeoutWhileWaiting = null;

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function render() {
  const iteration = globalThis.__gui_iteration;
  if (typeof iteration === 'number') {
    if (previousIteration !== null) {
      assert(iteration === previousIteration + 1,
        `frame ${frame} ran in host iteration ${iteration}, the previous one in ${previousIteration}`);
    }
    previousIteration = iteration;
  }
  ui.layout(800, 600);

  if (frame === 0) {
    // Queued here, they must all run in the pump that follows this frame, before frame 1. The phase
    // is captured now, not read when the callback runs - by then the frame counter has moved on.
    const phase = frame;
    queueMicrotask(() => trace.push(`microtask@${phase}`));
    Promise.resolve().then(() => trace.push(`promise@${phase}`));
    setImmediate(() => trace.push(`immediate@${phase}`));
  }

  if (frame === 1) {
    // A frame that computes: the host may not advance its clock while this runs.
    const before = globalThis.__gui_iteration;
    blockedAt = Date.now();
    while (Date.now() - blockedAt < BLOCK_MS) {
      // spin
    }
    assert(globalThis.__gui_iteration === before,
      `the host advanced from iteration ${before} to ${globalThis.__gui_iteration} inside a frame`);
  }

  if (frame === 2) {
    const sinceBlock = Date.now() - blockedAt;
    assert(sinceBlock >= BLOCK_MS,
      `frame 2 started ${sinceBlock} ms after a frame that blocked for ${BLOCK_MS} ms`);
    // Nothing else is queued from here on, so the pump's own answer is about this timer only.
    timerScheduledAt = Date.now();
    setTimeout(() => {
      timerFiredAt = Date.now();
      timeoutWhileWaiting = globalThis.__gui_timeout;
      finish();
    }, TIMER_MS);
    frame += 1;
    return;
  }

  frame += 1;
  setImmediate(step);
}

function finish() {
  const queued = trace.filter((entry) => entry.endsWith('@0'));
  assert(queued.length === 3, `expected 3 markers from frame 0, saw ${trace.join(',') || 'none'}`);
  assert(trace[0].startsWith('microtask'), `first marker was ${trace[0]}, expected the microtask`);
  assert(trace[1].startsWith('promise'), `second marker was ${trace[1]}, expected the promise`);

  const waited = timerFiredAt - timerScheduledAt;
  // Ten milliseconds of early tolerance, because libuv's notion of "now" is the loop's cached clock
  // and a 120 ms timer legitimately reports 119 on Linux. The bound still says what it has to: the
  // timer waited for its time instead of firing immediately.
  assert(waited >= TIMER_MS - 10, `a ${TIMER_MS} ms timer fired after only ${waited} ms`);
  assert(waited <= TIMER_MS + 400, `a ${TIMER_MS} ms timer fired after ${waited} ms - the pump stalled`);

  // The stamp the host wrote after the previous pump: the number it would have waited on.
  assert(typeof timeoutWhileWaiting === 'number',
    `the host stamped no backend timeout (saw ${timeoutWhileWaiting})`);
  assert(timeoutWhileWaiting > 0,
    `uv_backend_timeout answered ${timeoutWhileWaiting} with a ${TIMER_MS} ms timer and nothing else queued`);
  assert(timeoutWhileWaiting <= TIMER_MS,
    `uv_backend_timeout answered ${timeoutWhileWaiting}, more than the ${TIMER_MS} ms the timer had left`);

  console.log(`gui: clock block=${BLOCK_MS}ms frames=${frame} timer=${waited}ms`);
  console.log(`gui: clock drained ${queued.join(',')} before frame 1`);
  console.log(`gui: clock backend timeout ${timeoutWhileWaiting}ms while the timer was pending`);
  globalThis.__gui_frames = frame;
  globalThis.__gui_done = true;
}

function step() {
  try {
    render();
  } catch (error) {
    fail(error && error.message ? error.message : String(error));
  }
}

step();

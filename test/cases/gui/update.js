'use strict';
// Update: the tree is retained, so a re-render that changes one value costs a handful of ops, and a
// re-render that changes nothing costs none.
const { Root } = require('./framework.js');
const { initialState, view } = require('./demo.js');

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function boxOf(frame, vnode, what) {
  const box = frame.display.find((entry) => entry.id === vnode.id);
  assert(box !== undefined, `${what} has no layout box`);
  return box;
}

function run() {
  const root = new Root(800, 600);
  const state = initialState();
  const mounted = view(state);
  root.render(mounted);
  const mountFrame = root.flush();
  const mountOps = mountFrame.ops;
  const mountNodes = root.stats().nodes;
  const countTextId = mounted.children[0].children[2].id;

  // One value changed: the count. The frame must cost less than the mount and must not rebuild the
  // tree - the count text keeps its handle across renders, which is what "retained" means.
  state.count = 10;
  const updated = view(state);
  root.render(updated);
  const updateFrame = root.flush();
  assert(updateFrame !== null, 'the update frame is empty');
  assert(updateFrame.ops > 0, 'the update frame carried no ops');
  assert(updateFrame.ops < mountOps,
    `the update cost ${updateFrame.ops} ops against ${mountOps} for the mount - it rebuilt the tree`);
  assert(root.stats().nodes === mountNodes,
    `the update changed the node count from ${mountNodes} to ${root.stats().nodes}`);
  assert(updated.children[0].children[2].id === countTextId,
    'the count text lost its handle across a re-render');

  // The text is measured by the core (an 8 px advance per character until the graphics half lands),
  // so a two-character count is twice as wide as a one-character one.
  const textBox = boxOf(updateFrame, updated.children[0].children[2], 'count text');
  assert(textBox.width === 16, `the two-character count measured ${textBox.width}, expected 16`);

  // A re-render with identical state must send nothing at all.
  root.render(view(state));
  const idleFrame = root.flush();
  assert(idleFrame !== null, 'a re-render with no change produced no frame object');
  assert(idleFrame.ops === 0, `a re-render with no change sent ${idleFrame.ops} ops`);

  // Removing a child removes its subtree: the item and the text inside it.
  const removedId = updated.children[1].children[0].children[2].id;
  state.items = ['alpha', 'beta'];
  const shrunk = view(state);
  root.render(shrunk);
  const shrinkFrame = root.flush();
  assert(root.stats().nodes === mountNodes - 2,
    `removing an item left ${root.stats().nodes} nodes, expected ${mountNodes - 2}`);
  assert(shrinkFrame.display.every((entry) => entry.id !== removedId),
    'the removed item still has a layout box');

  // Three renders, one flush: the application may set state as often as it likes within a frame.
  const flushesBefore = root.stats().flushes;
  root.render(view(state));
  state.count = 11;
  root.render(view(state));
  state.count = 12;
  root.render(view(state));
  const coalesced = root.flush();
  assert(root.stats().flushes === flushesBefore + 1,
    `${root.stats().flushes - flushesBefore} flushes for three renders in one frame`);
  assert(coalesced.ops > 0, 'the coalesced frame carried no ops');

  console.log(`gui: framework update ${updateFrame.ops} ops against ${mountOps} for the mount`);
  console.log(`gui: framework idle re-render 0 ops, removal kept ${root.stats().nodes} nodes`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

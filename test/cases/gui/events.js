'use strict';
// Events: a press is a native hit test plus a walk up the tree, because the tree is in C++ and the
// handlers are in JavaScript. Capture goes down, bubble comes back up, and a point with no handler
// anywhere must do nothing at all.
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
  let tree = view(state);
  const list = tree.children[1].children[0];
  const captured = [];
  list.props.onPressCapture = ({ target }) => captured.push(target);

  root.render(tree);
  let frame = root.flush();

  // 1. A press on the counter: the hit test lands on the node that owns the handler.
  const counter = tree.children[0].children[1];
  const counterBox = boxOf(frame, counter, 'counter');
  let result = root.press(counterBox.x + 5, counterBox.y + 5);
  assert(result.target === counter.id,
    `the press hit node ${result.target}, expected the counter ${counter.id}`);
  assert(result.order.join(',') === `bubble:${counter.id}`,
    `the press walked ${result.order.join(',') || 'nothing'}`);
  assert(state.count === 1, `the handler left the count at ${state.count}`);

  // The application reacts by re-rendering. The pointer is still over the button, so the hover
  // colour wins over the one state chose - which is the point of a state colour - and moving the
  // pointer away is what reveals what the state change painted.
  // The capture handler is re-attached to the new tree: handlers live on the vnodes the root holds.
  tree = view(state);
  tree.children[1].children[0].props.onPressCapture = ({ target }) => captured.push(target);
  root.render(tree);
  frame = root.flush();
  const hovered = boxOf(frame, tree.children[0].children[1], 'counter under the pointer');
  assert(hovered.color === 0xff4a7bff,
    `the counter painted 0x${hovered.color.toString(16)} with the pointer on it, expected the hover colour`);

  root.move(-1, -1);
  tree = view(state);
  tree.children[1].children[0].props.onPressCapture = ({ target }) => captured.push(target);
  root.render(tree);
  frame = root.flush();
  const repainted = boxOf(frame, tree.children[0].children[1], 'counter with the pointer away');
  assert(repainted.color === 0xff40a060,
    `the counter painted 0x${repainted.color.toString(16)}, expected the colour state chose`);

  // 2. A press on the text inside the second item: the target is the text, the list's capture
  //    handler runs on the way down, and the item's handler runs on the way up.
  const items = tree.children[1].children[0];
  const item = items.children[1];
  const itemBox = boxOf(frame, item, 'item 1');
  result = root.press(itemBox.x + 2, itemBox.y + 2);
  assert(result.target === item.children[0].id,
    `the press hit node ${result.target}, expected the text inside item 1`);
  assert(result.order[0] === `capture:${items.id}`,
    `the capture phase ran ${result.order[0]} first, expected the list ${items.id}`);
  assert(result.order[1] === `bubble:${item.id}`,
    `the bubble phase ran ${result.order[1]}, expected item ${item.id}`);
  assert(captured.length === 1 && captured[0] === item.children[0].id,
    'the capture handler did not see the text as its target');
  assert(state.selected === 1, `the item handler left selected at ${state.selected}`);

  // 3. The gap between the list and the sidebar belongs to the body, which has no handler; nothing
  //    above it does either, so the press must be reported as unhandled and change nothing.
  const body = tree.children[1];
  const beforeCount = state.count;
  result = root.press(625, 200);
  assert(result.target === body.id, `the gap press hit ${result.target}, expected the body`);
  assert(result.handled === false, `the gap press was handled: ${result.order.join(',')}`);
  assert(state.count === beforeCount && state.selected === 1, 'an unhandled press changed the state');

  // 4. A press where nothing is painted at all - outside the tree - reports no target.
  result = root.press(2000, 2000);
  assert(result.target === 0 && result.handled === false,
    `a press outside the tree reported target ${result.target}`);

  console.log('gui: framework events hit, capture-before-bubble, and a miss changed nothing');
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

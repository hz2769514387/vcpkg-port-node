'use strict';
// Mount: the tree crosses the boundary as operations, the layout comes back as a display list.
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

function nodeCount(vnode) {
  return 1 + vnode.children.reduce((total, child) => total + nodeCount(child), 0);
}

function boxOf(frame, vnode, what) {
  const box = frame.display.find((entry) => entry.id === vnode.id);
  assert(box !== undefined, `${what} has no layout box`);
  return box;
}

function expectBox(box, want, what) {
  for (const key of ['x', 'y', 'width', 'height']) {
    assert(Math.abs(box[key] - want[key]) <= 0.5,
      `${what}.${key} is ${box[key]}, expected ${want[key]}`);
  }
}

function run() {
  const root = new Root(800, 600);
  const state = initialState();
  const tree = view(state);
  root.render(tree);
  const frame = root.flush();

  assert(frame !== null, 'the first flush produced no frame');
  assert(frame.ops > 0, `the mount frame carried ${frame.ops} ops`);

  const stats = root.stats();
  assert(stats.nodes === 1 + nodeCount(tree),
    `the core holds ${stats.nodes} nodes, expected ${1 + nodeCount(tree)} (root + vnodes)`);
  assert(stats.layouts === 1, `${stats.layouts} layout passes for one frame`);
  assert(stats.flushes === 1, `${stats.flushes} flushes for one frame`);

  const header = tree.children[0];
  const body = tree.children[1];
  const counter = header.children[1];
  const list = body.children[0];
  const sidebar = body.children[1];

  // 800x600 with padding 10 and gap 10: the header is 60 tall, the body takes the rest, and the
  // sidebar's 160 comes off the list.
  expectBox(boxOf(frame, header, 'header'), { x: 10, y: 10, width: 780, height: 60 }, 'header');
  expectBox(boxOf(frame, body, 'body'), { x: 10, y: 80, width: 780, height: 510 }, 'body');
  expectBox(boxOf(frame, counter, 'counter'), { x: 10 + 56 + 10, y: 10, width: 120, height: 40 },
    'counter');
  expectBox(boxOf(frame, list, 'list'), { x: 10, y: 80, width: 610, height: 510 }, 'list');
  expectBox(boxOf(frame, sidebar, 'sidebar'), { x: 630, y: 80, width: 160, height: 510 }, 'sidebar');
  expectBox(boxOf(frame, list.children[0], 'item 0'), { x: 10, y: 80, width: 610, height: 30 },
    'item 0');

  // Draw order is tree order, which is what "the list paints before the sidebar" means.
  const order = frame.display.map((entry) => entry.id);
  assert(order.indexOf(header.id) < order.indexOf(body.id),
    'the header is not painted before the body');
  assert(order.indexOf(list.id) < order.indexOf(sidebar.id),
    'the list is not painted before the sidebar');
  assert(order[0] === tree.id, 'the display list does not start at the outermost painted node');

  // A frame with nothing dirty must not repaint: a GUI that renders every tick burns a battery.
  assert(root.flush() === null, 'a flush with no pending change produced a frame');

  console.log(`gui: framework mounted ${stats.nodes} nodes with ${frame.ops} ops in one crossing`);
  console.log(`gui: framework display ${frame.display.length} boxes, layout ${stats.layouts}`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

'use strict';
// Keyed children: a reordered list moves rows, it does not rebuild them.
//
// Without keys the reconciler matches children by position, so a sort or an insertion at the top
// destroys and recreates everything after it - the handle, the state attached to it, and any text
// selection go with it. With keys, the diff matches by key and emits a move (the core's INSERT
// already detaches before it attaches), so the row that is still the same row is still the same
// node.
const { Root, h, TEXT } = require('./framework.js');

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function rows(keys) {
  return keys.map((key) => h('view', { key, height: 30 }, h(TEXT, { text: key })));
}

function tree(keys) {
  return h('view', { direction: 0, width: 300, height: 300 }, rows(keys));
}

// Keyless list: the same content, matched by position.
function unkeyed(keys) {
  return h('view', { direction: 0, width: 300, height: 300 },
    keys.map((key) => h('view', { height: 30 }, h(TEXT, { text: key }))));
}

function order(frame) {
  return frame.display
    .filter((entry) => typeof entry.text === 'string' && entry.text.length === 1)
    .map((entry) => entry.text)
    .join('');
}

function run() {
  // --- a reorder moves, it does not recreate ----------------------------------------------------
  const root = new Root(300, 300);
  let model = tree(['a', 'b', 'c']);
  root.render(model);
  root.flush();
  const ids = model.children.map((child) => child.id);
  const nodesBefore = root.stats().nodes;

  model = tree(['c', 'a', 'b']);
  root.render(model);
  const moved = root.flush();
  assert(moved !== null, 'the reorder produced no frame');
  assert(moved.ops === 1, `the reorder cost ${moved.ops} ops, expected one move`);
  assert(root.stats().nodes === nodesBefore,
    `the reorder changed the node count from ${nodesBefore} to ${root.stats().nodes}`);
  assert(order(moved) === 'cab', `the painted order is '${order(moved)}', expected 'cab'`);
  // The handle behind each row survived: that is the property a keyed list exists for.
  const afterIds = model.children.map((child) => child.id);
  assert(afterIds[0] === ids[2] && afterIds[1] === ids[0] && afterIds[2] === ids[1],
    `the handles did not follow their keys: ${afterIds.join(',')} against ${ids.join(',')}`);

  // --- removing one row frees exactly its subtree -----------------------------------------------
  model = tree(['c', 'a']);
  root.render(model);
  const removed = root.flush();
  assert(removed.ops === 1, `removing a row cost ${removed.ops} ops, expected one delete`);
  assert(root.stats().nodes === nodesBefore - 2,
    `removing a row left ${root.stats().nodes} nodes, expected ${nodesBefore - 2}`);
  assert(order(removed) === 'ca', `the painted order is '${order(removed)}'`);

  // --- inserting in the middle keeps the rows around it -------------------------------------------
  model = tree(['c', 'd', 'a']);
  root.render(model);
  const inserted = root.flush();
  const insertedIds = model.children.map((child) => child.id);
  assert(insertedIds[0] === afterIds[0] && insertedIds[2] === afterIds[1],
    'inserting a row in the middle replaced its neighbours');
  assert(order(inserted) === 'cda', `the painted order is '${order(inserted)}', expected 'cda'`);
  assert(root.stats().nodes === nodesBefore, `the insert left ${root.stats().nodes} nodes`);

  // --- the same reorder without keys is what this replaces ----------------------------------------
  //
  // Note what changes: not the op count. An unkeyed reorder patches three text nodes in place, which
  // is *cheaper* in ops - and wrong, because the handle that used to be row 'a' is now showing 'c'
  // and every bit of state attached to it moved with the position instead of the row.
  const plain = new Root(300, 300);
  const before = unkeyed(['a', 'b', 'c']);
  plain.render(before);
  plain.flush();
  const plainIds = before.children.map((child) => child.id);
  const after = unkeyed(['c', 'a', 'b']);
  plain.render(after);
  const unkeyedFrame = plain.flush();
  const plainAfter = after.children.map((child) => child.id);
  assert(plainAfter[0] === plainIds[0],
    'the unkeyed list was expected to keep handles by position, and it did not');
  // Both Roots are alive in this one core, so ask only for the second tree's own text nodes.
  const plainOrder = after.children.map((child) => {
    const entry = unkeyedFrame.display.find((box) => box.id === child.children[0].id);
    return entry === undefined ? '?' : entry.text;
  }).join('');
  assert(plainOrder === 'cab', `the unkeyed repaint shows '${plainOrder}'`);

  console.log(`gui: keys moved 3 rows with ${moved.ops} op and kept their handles`);
  console.log(`gui: keys removed a row in ${removed.ops} op and kept ${root.stats().nodes} nodes`);
  console.log(`gui: keys cost ${unkeyedFrame.ops} ops without them, and lost identity doing it`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

'use strict';
// Scrolling and clipping: a viewport over content that is taller than it.
//
// Three things have to agree or the illusion breaks, and each of them is a different layer:
//
//   * the display list - rows outside the viewport are not emitted at all, and the ones that are
//     carry the rectangle they may paint inside;
//   * the hit test - a click below the viewport, or beside it, must not reach a row that happens to
//     be laid out there;
//   * the layout - nothing moves. Scrolling is a paint-time offset, so a row keeps the height the
//     engine gave it and the node count never changes.
const { Root, h, TEXT } = require('./framework.js');

const ROWS = 20;
const ROW_HEIGHT = 30;
const VIEWPORT_WIDTH = 200;
const VIEWPORT_HEIGHT = 200;

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function rowBoxes(frame) {
  return frame.display.filter((entry) => typeof entry.text === 'string' && entry.text.startsWith('row '));
}

function run() {
  const root = new Root(400, 300);
  const rows = Array.from({ length: ROWS }, (item, index) => h('view', { height: ROW_HEIGHT },
    h(TEXT, { text: `row ${index}` })));
  const tree = h('view', { direction: 0, width: 400, height: 300 },
    h('view',
      {
        direction: 0,
        width: VIEWPORT_WIDTH,
        height: VIEWPORT_HEIGHT,
        gap: 0,
        clip: true,
        scrollable: true,
      },
      rows));

  root.render(tree);
  let frame = root.flush();
  assert(frame !== null, 'the tree produced no frame');

  const viewport = tree.children[0];
  const viewportBox = frame.display.find((entry) => entry.id === viewport.id);
  assert(viewportBox !== undefined, 'the viewport has no box');

  // --- what is painted ------------------------------------------------------------------------
  const visible = rowBoxes(frame);
  // Rows at 0, 30, ... 180: the seventh starts at 180 and is cut at 200, so it is still painted.
  assert(visible.length === 7, `${visible.length} rows were painted, expected 7 inside 200 px`);
  assert(visible[0].text === 'row 0', `the first painted row is '${visible[0].text}'`);
  assert(visible[visible.length - 1].text === 'row 6',
    `the last painted row is '${visible[visible.length - 1].text}', expected row 6`);
  for (const entry of visible) {
    assert(entry.clip !== undefined, `${entry.text} was painted without a clip`);
    assert(entry.clip.x === 0 && entry.clip.y === 0 && entry.clip.width === VIEWPORT_WIDTH &&
      entry.clip.height === VIEWPORT_HEIGHT,
    `${entry.text} carries the clip ${JSON.stringify(entry.clip)}, expected the viewport`);
  }
  // A row past the viewport is not in the list at all: a renderer should not have to find out.
  assert(!frame.display.some((entry) => entry.text === 'row 7'), 'row 7 was painted outside the viewport');

  // --- what can be hit -------------------------------------------------------------------------
  const row6 = rows[6];
  const at190 = root.at(100, 190);
  assert(at190 === row6.id || at190 === row6.children[0].id,
    `the point (100, 190) hit ${at190}, expected row 6 (${row6.id})`);
  const below = root.at(100, 250);
  assert(below === viewport.id || below === tree.id,
    `a point below the viewport hit ${below}, which is inside the list but outside its box`);
  const beside = root.at(250, 100);
  assert(beside === tree.id, `a point beside the viewport hit ${beside}, expected the root`);

  // --- scrolling moves the paint, not the layout -----------------------------------------------
  const before = root.stats().nodes;
  assert(root.wheel(100, 100, 90) === true, 'the wheel found no scroll container');
  root.render(view(tree));
  frame = root.flush();
  assert(root.stats().nodes === before + 0 || root.stats().nodes === before,
    `scrolling changed the node count from ${before} to ${root.stats().nodes}`);

  const scrolled = rowBoxes(frame);
  assert(scrolled[0].text === 'row 3',
    `after scrolling 90 px the first painted row is '${scrolled[0].text}', expected row 3`);
  // The rows are still 30 tall and their text still 16: scrolling moved the paint, not the layout.
  // Row 5 is the first one fully inside the viewport after a 90 px scroll, so it is painted.
  const visibleRow = frame.display.find((entry) => entry.id === rows[5].id);
  assert(visibleRow !== undefined && visibleRow.height === ROW_HEIGHT,
    `a row is ${visibleRow && visibleRow.height} px tall after scrolling, expected ${ROW_HEIGHT}`);
  assert(scrolled.every((entry) => entry.height === 16),
    'scrolling changed a line height - it is a paint offset, not a layout input');

  // A point at 95 now lands on row 6, whose box moved from 180 to 90.
  const afterScroll = root.at(100, 95);
  assert(afterScroll === row6.id || afterScroll === row6.children[0].id,
    `after scrolling, (100, 95) hit ${afterScroll}, expected row 6 (${row6.id})`);

  // --- the offset is clamped by the content the core measured -----------------------------------
  const id = viewport.id;
  root.wheel(100, 100, 100000);
  assert(root.scroll.get(id) === ROWS * ROW_HEIGHT - VIEWPORT_HEIGHT,
    `scrolling past the end stopped at ${root.scroll.get(id)}, expected ${ROWS * ROW_HEIGHT - VIEWPORT_HEIGHT}`);
  root.wheel(100, 100, -100000);
  assert(root.scroll.get(id) === 0, `scrolling past the start stopped at ${root.scroll.get(id)}`);

  console.log(`gui: scroll painted ${visible.length} of ${ROWS} rows, clipped to the viewport`);
  console.log(`gui: scroll moved 90 px without changing layout, clamped to ${ROWS * ROW_HEIGHT - VIEWPORT_HEIGHT}`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

// Re-rendering the same tree object is what keeps the handles: the reconciler sees no change.
function view(tree) {
  return tree;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

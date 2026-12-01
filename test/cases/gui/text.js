'use strict';
// Text layout: breaking and truncation, which only a measure callback can do.
//
// A renderer cannot decide where a paragraph wraps - the layout engine has to know the height before
// it paints anything. So the core wraps inside Yoga's measure callback, and this case asserts the
// three things that follow from it:
//
//   * Chinese has no spaces, so a break opportunity between any two wide characters is what makes a
//     paragraph wrap at all;
//   * a single-line label that does not fit is truncated with an ellipsis, and the ellipsis itself is
//     counted in the width;
//   * the height a wrapped paragraph reserves is the number of lines times the line height, which is
//     what keeps the boxes under it from overlapping the text.
//
// Non-ASCII is written with escapes: every tracked file in this repository is ASCII.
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

// 19 characters, no spaces: two ideographic commas are the only punctuation.
const CHINESE = '\u4e2d\u6587\u6ca1\u6709\u7a7a\u683c\uff0c\u6362\u884c\u5fc5\u987b\u7531\u5ea6\u91cf\u63d0\u4f9b\u65ad\u70b9\u3002';
// 12 CJK characters, one per line at a 7-character width.
const TRUNCATE = '\u4e2d\u6587\u6ca1\u6709\u7a7a\u683c\uff0c\u6362\u884c';
const ENGLISH = 'text wraps at spaces and never inside a word';

function boxOf(frame, vnode, what) {
  const box = frame.display.find((entry) => entry.id === vnode.id);
  assert(box !== undefined, `${what} has no layout box`);
  return box;
}

function run() {
  const root = new Root(800, 600);
  const tree = h('view', { direction: 0, width: 800, height: 600, padding: 0, gap: 0 },
    // 160 wide with padding 8: 144 px of room, 9 characters per line at 16 px each.
    h('view', { direction: 0, width: 160, padding: 8 }, h(TEXT, { text: CHINESE })),
    // 120 px with a one-line limit: 7 characters fit, so the last one becomes an ellipsis.
    h('view', { direction: 0, width: 120 }, h(TEXT, { text: TRUNCATE, maxLines: 1 })),
    // Latin text: breaks between words, never inside one.
    h('view', { direction: 0, width: 200 }, h(TEXT, { text: ENGLISH })));

  root.render(tree);
  const frame = root.flush();
  assert(frame !== null, 'the tree produced no frame');

  const chinese = tree.children[0].children[0];
  const truncated = tree.children[1].children[0];
  const english = tree.children[2].children[0];

  // --- a paragraph of Chinese wraps at a fixed width ------------------------------------------
  const chineseBox = boxOf(frame, chinese, 'the Chinese paragraph');
  assert(chineseBox.lines.length > 1,
    `the Chinese paragraph stayed on one line at 144 px (${chineseBox.width} px wide)`);
  assert(chineseBox.height === chineseBox.lines.length * 16,
    `the paragraph reserved ${chineseBox.height} px for ${chineseBox.lines.length} lines`);
  for (const line of chineseBox.lines) {
    const expected = [...line].length * 16;
    assert(expected <= 144, `a line of ${[...line].length} wide characters is ${expected} px, over 144`);
  }
  assert(chineseBox.lines.join('') === CHINESE,
    'wrapping dropped or reordered characters');
  // The box around it is as tall as the text: a sibling would start below the last line.
  const container = boxOf(frame, tree.children[0], 'the paragraph box');
  assert(container.height >= chineseBox.height,
    `the container is ${container.height} px tall for ${chineseBox.height} px of text`);

  // --- a single line that does not fit is truncated with an ellipsis ---------------------------
  const truncatedBox = boxOf(frame, truncated, 'the truncated label');
  assert(truncatedBox.lines.length === 1,
    `the one-line label broke into ${truncatedBox.lines.length} lines`);
  const line = truncatedBox.lines[0];
  assert(line.endsWith('\u2026'), `the truncated line is '${line}', with no ellipsis`);
  assert(truncatedBox.width <= 120, `the truncated label measured ${truncatedBox.width} px, over 120`);
  // Seven wide characters fill 112 px, the ellipsis costs one cell, and the two together are exactly
  // the 120 px the box gives - the truncation is a re-wrap against the remaining width, not a slice.
  assert([...line].length === 8, `the truncated line has ${[...line].length} characters, expected 8`);
  assert(TRUNCATE.startsWith([...line].slice(0, -1).join('')),
    'the truncated line is not a prefix of the original');

  // --- Latin text breaks at spaces -------------------------------------------------------------
  const englishBox = boxOf(frame, english, 'the English paragraph');
  assert(englishBox.lines.length > 1, 'the English paragraph did not wrap');
  for (const text of englishBox.lines) {
    const width = [...text].length * 8;
    assert(width <= 200, `a line of ${[...text].length} characters is ${width} px, over 200`);
  }
  const recombined = englishBox.lines.join(' ').replace(/\s+/g, ' ').trim();
  assert(recombined === ENGLISH, `wrapping changed the words: '${recombined}'`);

  console.log(`gui: text wrapped ${[...CHINESE].length} characters into ${chineseBox.lines.length} lines`);
  console.log(`gui: text truncated to '${line}' and wrapped the English paragraph into ${englishBox.lines.length} lines`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

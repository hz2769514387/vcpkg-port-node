'use strict';
// Internationalization: the strings a UI renders, and the ICU behind them.
//
// `cases/intl` already asserts that the runtime ships full ICU. This case asks a different question:
// does ICU's output survive the *framework* - the message table, the op stream, the measurement and
// the display list - or does the pipeline quietly turn a Chinese label into the wrong width, the
// wrong number, or mojibake?
//
// Three things are asserted, and each of them fails in a different way when ICU is not the real
// thing:
//
//   1. formatting: a small-icu build answers en-US fallbacks for `zh-CN`;
//   2. collation: sorting the surnames by code point gives a different order than pinyin does, so
//      the assertion cannot pass by accident;
//   3. measurement: text is measured in terminal cells, so a CJK character costs two and a
//      combining mark costs none - counting UTF-8 bytes made a three-character label 50% too wide.
//
// Non-ASCII is written with escapes: every tracked file in this repository is ASCII.
const { Root } = require('./framework.js');
const { initialState, setLocale, view } = require('./demo.js');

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
  // --- ICU, through the same libnode the framework is linked into ------------------------------
  const december = new Date(Date.UTC(2026, 11, 1));
  const month = new Intl.DateTimeFormat('zh-CN', { month: 'long', timeZone: 'UTC' }).format(december);
  assert(month === '\u5341\u4e8c\u6708', `zh-CN December is '${month}', expected the localised name`);

  const number = new Intl.NumberFormat('zh-CN').format(1234567);
  assert(number === '1,234,567', `zh-CN groups 1234567 as '${number}'`);

  // 张三 / 李四 / 王五 - by pinyin: Li, Wang, Zhang. By code point the order is different, so this
  // only passes with collation data.
  const surnames = ['\u5f20\u4e09', '\u674e\u56db', '\u738b\u4e94'];
  const byPinyin = [...surnames].sort(new Intl.Collator('zh-CN').compare);
  assert(byPinyin[0] === '\u674e\u56db' && byPinyin[2] === '\u5f20\u4e09',
    `pinyin order came out ${byPinyin.join(',')}`);

  const words = [...new Intl.Segmenter('zh-CN', { granularity: 'word' })
    .segment('\u8ba1\u6570\u5668\u4e0e\u5217\u8868')].filter((part) => part.isWordLike);
  assert(words.length >= 2, `a Chinese phrase segmented into ${words.length} word(s)`);

  // A locale-specific casing rule that only the Turkish data gets right.
  assert('i'.toLocaleUpperCase('tr') === '\u0130', 'Turkish dotted capital I is wrong');

  // --- the same strings, through the framework --------------------------------------------------
  const state = initialState();
  setLocale(state, 'zh-CN');
  assert(state.items[0] === '\u5f20\u4e09', 'the locale did not replace the list');

  const root = new Root(800, 600);
  const tree = view(state);
  root.render(tree);
  const frame = root.flush();
  assert(frame !== null && frame.ops > 0, 'the Chinese tree produced no ops');

  // The label is three CJK characters: six cells, not nine bytes.
  const label = tree.children[0].children[0];
  assert(label.props.text === '\u8ba1\u6570\u5668', 'the header label is not the Chinese one');
  const labelBox = boxOf(frame, label, 'header label');
  assert(labelBox.textWidth === 48,
    `the three-character label measured ${labelBox.textWidth}, expected 48 (three wide characters)`);

  // The counter's number goes through Intl too, and is measured as ASCII.
  state.count = 1234;
  root.render(view(state));
  const updated = root.flush();
  const countText = updated.display.find((entry) => entry.text === '1,234');
  assert(countText !== undefined, 'the formatted count is not in the display list');
  assert(countText.textWidth === 40, `'1,234' measured ${countText.textWidth}, expected 40`);

  // Every item is two CJK characters, and the text survives the op stream unchanged.
  const items = updated.display.filter((entry) => typeof entry.text === 'string' &&
    surnames.includes(entry.text));
  assert(items.length === 3, `the display list carries ${items.length} of the three surnames`);
  for (const item of items) {
    assert(item.textWidth === 32, `'${item.text}' measured ${item.textWidth}, expected 32`);
  }

  // A combining mark costs nothing: 'e' + U+0301 is one cell, not two.
  const combining = 'e\u0301';
  root.render(view(state));
  const withMark = [...state.items];
  state.items = [combining];
  root.render(view(state));
  const marked = root.flush();
  const markBox = marked.display.find((entry) => entry.text === combining);
  assert(markBox !== undefined, 'the combining-mark string is not in the display list');
  assert(markBox.textWidth === 8, `'e' + U+0301 measured ${markBox.textWidth}, expected one cell`);
  state.items = withMark;

  // Switching back restores the English tree, with the English message and the English order.
  setLocale(state, 'en-US');
  root.render(view(state));
  const english = root.flush();
  const englishLabel = english.display.find((entry) => entry.text === 'Counter');
  assert(englishLabel !== undefined, 'switching to en-US did not restore the English label');
  assert(englishLabel.textWidth === 56, `'Counter' measured ${englishLabel.textWidth}, expected 56`);

  console.log(`gui: i18n zh-CN month ${month}, number ${number}, pinyin ${byPinyin.join('')}`);
  console.log(`gui: i18n label 48px, '1,234' 40px, surnames 32px each, combining mark 8px`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

'use strict';
// IME composition: text that is not committed yet still has to be on screen.
//
// Composition is a sequence - start, updates with the current string and caret, then commit or end -
// and every step takes the same capture/bubble walk a key does. The preedit string belongs to the UI
// while it is being composed; only `commit` changes the field's value. This is the part that is
// invisible to a test that only presses final characters.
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

const seen = [];
const state = { value: '', composition: '', composing: false, cursor: 0 };

function view() {
  return h('view',
    { direction: 0, width: 300, height: 100,
      onCompositionUpdateCapture(event) {
        seen.push(`capture:${event.text}`);
      } },
    h('view',
      {
        height: 30,
        focusable: true,
        editable: true,
        focusColor: '#4a7bff',
        onCompositionStart() {
          state.composing = true;
          seen.push('start');
          return true;
        },
        onCompositionUpdate(event) {
          state.composition = event.text;
          state.cursor = event.cursor;
          seen.push(`update:${event.text}:${event.cursor}`);
          return true;
        },
        onCompositionEnd() {
          state.composing = false;
          state.composition = '';
          seen.push('end');
          return true;
        },
        onCommit(event) {
          state.value += event.text;
          state.composing = false;
          state.composition = '';
          seen.push(`commit:${event.text}`);
          return true;
        },
      },
      h(TEXT, { text: `${state.value}${state.composition}${state.composing ? '|' : ''}` })));
}

function paintedText(root) {
  // The application reacts to each composition step by rendering again; a state change alone does
  // not touch the tree.
  root.render(view());
  const frame = root.flush();
  const text = frame.display.find((entry) => typeof entry.text === 'string');
  return text === undefined ? '' : text;
}

function run() {
  const root = new Root(300, 100);
  root.render(view());
  root.flush();

  assert(root.focusAt(100, 15) === true, 'the editable node did not take focus');
  assert(root.ime('start', '', 0) === true, 'composition start was not handled');
  assert(state.composing === true, 'start did not mark the field as composing');
  assert(paintedText(root).text === '|', `the caret alone paints as '${paintedText(root).text}'`);

  assert(root.ime('update', 'ni', 2) === true, 'composition update was not handled');
  let text = paintedText(root);
  assert(text.text === 'ni|', `the preedit paints as '${text.text}', expected 'ni|'`);
  assert(state.cursor === 2, `the caret is at ${state.cursor}, expected 2`);
  // Two Latin characters are two cells; the caret symbol is one more.
  assert(text.textWidth === 24, `the preedit measured ${text.textWidth}, expected 24`);

  // A mixed composition: the wide character is two cells, so this is 2 + 3 + 1 = 6 cells.
  assert(root.ime('update', '\u4f60hao', 3) === true, 'the second update was not handled');
  text = paintedText(root);
  assert(text.text === '\u4f60hao|', `the mixed preedit paints as '${text.text}'`);
  assert(text.textWidth === 48, `the mixed preedit measured ${text.textWidth}, expected 48`);

  // Commit moves the composed text into the value and clears the preedit.
  assert(root.ime('commit', '\u4f60\u597d', 0) === true, 'commit was not handled');
  text = paintedText(root);
  assert(text.text === '\u4f60\u597d', `the committed value paints as '${text.text}'`);
  assert(state.composition === '' && state.composing === false, 'commit left preedit state behind');

  // A cancelled composition: end clears without changing the value.
  root.ime('start', '', 0);
  root.ime('update', 'x', 1);
  root.ime('end', '', 0);
  text = paintedText(root);
  assert(text.text === '\u4f60\u597d', `a cancelled composition changed the value to '${text.text}'`);

  assert(seen[0] === 'start', `the first event was ${seen[0]}`);
  assert(seen[1] === 'capture:ni', `the capture phase saw ${seen[1]}, expected the preedit first`);
  assert(seen[2] === 'update:ni:2', `the bubble phase saw ${seen[2]}`);
  assert(seen.includes('commit:\u4f60\u597d'), 'commit did not reach the editable node');

  console.log('gui: ime composed ni then mixed text, measured 24 then 48 px, committed without leaking');
  console.log('gui: ime capture before bubble, and a cancelled composition kept the value');
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

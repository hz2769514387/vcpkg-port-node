'use strict';
// Focus and keyboard: who owns a key, and where Tab goes.
//
// Focus is state in the core, like hover and press: painting the focused colour costs no ops and no
// diff. The framework decides *which* node deserves focus and walks the tree for keys, using the
// same capture-then-bubble rule the pointer uses, so a container can own shortcuts for all of its
// children.
const { Root, h } = require('./framework.js');

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function run() {
  const seen = [];
  const rows = ['a', 'b', 'c'].map((key) => h('view', {
    key,
    height: 30,
    focusable: true,
    focusColor: '#40a060',
    onKeyDown(event) {
      seen.push(`bubble:${key}:${event.key}`);
      return true;
    },
  }));
  const tree = h('view',
    { direction: 0, width: 300, height: 300, onKeyDownCapture(event) {
      seen.push(`capture:${event.key}`);
    } },
    rows);

  const root = new Root(300, 300);
  root.render(tree);
  let frame = root.flush();
  assert(frame !== null && frame.ops > 0, 'the focus tree produced no frame');

  // --- clicking a row focuses it ------------------------------------------------------------------
  assert(root.focused() === 0, `the tree starts focused on ${root.focused()}`);
  assert(root.focusAt(100, 45) === true, 'focusAt found no focusable node');
  assert(root.focused() === rows[1].id,
    `focus landed on ${root.focused()}, expected row b (${rows[1].id})`);

  // Focus repaints without a diff: the old frame cannot know about it, the next one can.
  const repainted = root.repaint().find((entry) => entry.id === rows[1].id);
  assert(repainted !== undefined && repainted.focused === true,
    'the focused row is not marked in the repainted frame');
  assert(repainted.color === 0xff40a060,
    `the focused row painted 0x${repainted.color.toString(16)}, expected the focus colour`);

  // --- Tab follows tree order and wraps -----------------------------------------------------------
  assert(root.tab() === true, 'Tab found no next row');
  assert(root.focused() === rows[2].id, 'Tab did not move to the last row');
  assert(root.tab() === true, 'Tab did not wrap');
  assert(root.focused() === rows[0].id, `Tab wrapped to ${root.focused()}, expected the first row`);
  assert(root.tab(true) === true, 'Shift+Tab found no previous row');
  assert(root.focused() === rows[2].id, 'Shift+Tab did not wrap backwards');

  // --- keys go to the focused node, capture first, bubble second -----------------------------------
  assert(root.key('Enter') === true, 'Enter was not handled');
  assert(seen.length === 2, `the key walked ${seen.join(',') || 'nowhere'}, expected two handlers`);
  assert(seen[0] === 'capture:Enter', `the capture phase ran ${seen[0]}`);
  assert(seen[1] === 'bubble:c:Enter', `the bubble phase ran ${seen[1]}`);

  const keyOrder = seen.join(',');
  // A press on a node that is not focusable must not steal focus.
  seen.length = 0;
  root.press(250, 290);
  assert(root.focused() === rows[2].id, 'clicking the container background moved focus');

  console.log(`gui: focus clicked row b, Tab wrapped to row a, Shift+Tab back to row c`);
  console.log(`gui: focus key capture-bubbled ${keyOrder}`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (error) {
  fail(error && error.message ? error.message : String(error));
}

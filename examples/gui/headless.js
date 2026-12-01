'use strict';
// The smallest application for the headless host: mount the demo tree, report what a frame cost,
// and tell the host it is done. The window uses `window-app.js` instead.
const { Root } = require('./framework.js');
const { initialState, view } = require('./demo.js');

const root = new Root(800, 600);
const state = initialState();
root.render(view(state));
const frame = root.flush();

console.log(`gui: ${root.stats().nodes} nodes, ${frame.display.length} boxes, ${frame.ops} ops`);
globalThis.__gui_frames = 1;
globalThis.__gui_done = true;

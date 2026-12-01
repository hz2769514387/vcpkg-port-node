'use strict';
// The script the descriptor driver runs. It writes one line on purpose: that write is what the two
// runs compare. With descriptors 1 and 2 closed it ends up in whatever file took descriptor 1; with
// the host's redirect it ends up nowhere.
const ui = require('ui-native');

ui.layout(800, 600);
console.log('gui: descriptor write from the script');
globalThis.__gui_frames = 1;
globalThis.__gui_done = true;

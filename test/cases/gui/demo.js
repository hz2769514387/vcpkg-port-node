'use strict';
// The demo application: what a product's own users write. Plain functions and data - the framework
// is `framework.js`, the host is C++.
//
// The tree is fixed in shape and varies in state, which is the cheapest thing that still exercises
// reconciliation: a text change, a colour change, a list that grows and shrinks.
const { h, TEXT } = require('./framework.js');

function initialState() {
  return {
    count: 0,
    selected: -1,
    items: ['alpha', 'beta', 'gamma'],
    highlightCounter: false,
  };
}

// The handlers mutate the state object in place; the caller decides when a frame happens.
const handlers = {
  increment(state) {
    return () => {
      state.count += 1;
      state.highlightCounter = !state.highlightCounter;
    };
  },
  select(state, index) {
    return () => {
      state.selected = index;
    };
  },
  clear(state) {
    return () => {
      state.selected = -1;
      state.count = 0;
    };
  },
};

function view(state) {
  return h('view',
    { direction: 0, padding: 10, gap: 10, width: 800, height: 600, color: '#101010' },
    h('view',
      { direction: 1, height: 60, gap: 10, color: '#202020' },
      h(TEXT, { text: 'Counter' }),
      h('view',
        {
          width: 120,
          height: 40,
          color: state.highlightCounter ? '#40a060' : '#3060ff',
          onPress: handlers.increment(state),
        }),
      h(TEXT, { text: String(state.count) })),
    h('view',
      { direction: 1, flexGrow: 1, gap: 10, color: '#181818' },
      h('view',
        { direction: 0, flexGrow: 1, gap: 6, color: '#141414' },
        state.items.map((label, index) => h('view', {
          height: 30,
          color: state.selected === index ? '#40a060' : '#303030',
          onPress: handlers.select(state, index),
        }, h(TEXT, { text: label })))),
      h('view',
        { width: 160, color: '#282828', onPress: handlers.clear(state) })));
}

module.exports = { initialState, view };

'use strict';
// The demo application: what a product's own users write. Plain functions and data - the framework
// is `framework.js`, the host is C++.
//
// The tree is fixed in shape and varies in state, which is the cheapest thing that still exercises
// reconciliation: a text change, a colour change, a list that grows and shrinks.
//
// It is also the application where locale shows up, because a UI that only ever renders ASCII is a
// UI that has not been tested. Labels come from a message table, the counter goes through
// `Intl.NumberFormat`, and cycling the locale re-renders the same tree - which is what makes
// `framework.i18n` able to assert that the linked ICU is doing the work (a small-icu build answers
// an en-US fallback for the Chinese month name and sorts the surnames by code point).
//
// Non-ASCII in this file is written with escapes: every tracked file in this repository is ASCII.
const { h, TEXT } = require('./framework.js');

const MESSAGES = {
  'en-US': {
    counter: 'Counter',
    items: ['alpha', 'beta', 'gamma'],
  },
  'zh-CN': {
    // 计数器 / 张三 / 李四 / 王五
    counter: '\u8ba1\u6570\u5668',
    items: ['\u5f20\u4e09', '\u674e\u56db', '\u738b\u4e94'],
  },
};

function initialState() {
  return {
    count: 0,
    selected: -1,
    items: [...MESSAGES['en-US'].items],
    locale: 'en-US',
    highlightCounter: false,
  };
}

function setLocale(state, locale) {
  if (MESSAGES[locale] === undefined) {
    return false;
  }
  state.locale = locale;
  state.items = [...MESSAGES[locale].items];
  state.selected = -1;
  state.count = 0;
  return true;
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
  cycleLocale(state) {
    return () => {
      setLocale(state, state.locale === 'zh-CN' ? 'en-US' : 'zh-CN');
    };
  },
};

function view(state) {
  const messages = MESSAGES[state.locale];
  const count = new Intl.NumberFormat(state.locale).format(state.count);
  return h('view',
    { direction: 0, padding: 10, gap: 10, width: 800, height: 600, color: '#101010' },
    h('view',
      { direction: 1, height: 60, gap: 10, color: '#202020' },
      h(TEXT, { text: messages.counter }),
      h('view',
        {
          width: 120,
          height: 40,
          color: state.highlightCounter ? '#40a060' : '#3060ff',
          onPress: handlers.increment(state),
        }),
      h(TEXT, { text: count })),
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
        { width: 160, color: '#282828', onPress: handlers.cycleLocale(state) })));
}

module.exports = { MESSAGES, initialState, setLocale, view };

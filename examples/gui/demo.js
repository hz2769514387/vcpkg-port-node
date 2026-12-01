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
    note: 'Text wraps at spaces and truncates with an ellipsis when the box is short.',
  },
  'zh-CN': {
    // 计数器 / 张三 / 李四 / 王五
    counter: '\u8ba1\u6570\u5668',
    items: ['\u5f20\u4e09', '\u674e\u56db', '\u738b\u4e94'],
    // Chinese has no spaces: every break has to come from the metric, which is the point.
    note: '\u4e2d\u6587\u6ca1\u6709\u7a7a\u683c\uff0c\u6362\u884c\u5fc5\u987b\u7531\u5ea6\u91cf\u63d0\u4f9b\u65ad\u70b9\u3002',
  },
};

function initialState() {
  return {
    count: 0,
    selected: -1,
    items: [...MESSAGES['en-US'].items],
    locale: 'en-US',
    highlightCounter: false,
    input: '',
    composition: '',
    composing: false,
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
          hoverColor: '#4a7bff',
          pressColor: '#2a4fd0',
          onPress: handlers.increment(state),
        }),
      h(TEXT, { text: count })),
    h('view',
      { direction: 1, flexGrow: 1, gap: 10, minHeight: 0, color: '#181818' },
      h('view',
        { direction: 0, flexGrow: 1, gap: 6, color: '#141414' },
        state.items.map((label, index) => h('view', {
          height: 30,
          color: state.selected === index ? '#40a060' : '#303030',
          hoverColor: '#3a3a3a',
          focusColor: '#4a7bff',
          focusable: true,
          onPress: handlers.select(state, index),
          onKeyDown(event) {
            if (event.key === 'Enter' || event.key === 'Space') {
              state.selected = index;
              return true;
            }
            return false;
          },
        }, h(TEXT, { text: label })))),
      h('view',
        {
          direction: 0,
          width: 160,
          padding: 8,
          gap: 6,
          minHeight: 0,
          color: '#282828',
          onPress: handlers.cycleLocale(state),
        },
        // An editable field is where a composition belongs: the string being composed lives in the
        // UI until it is committed, which is the difference between IME and ordinary key events.
        h('view',
          {
            height: 28,
            focusable: true,
            editable: true,
            color: '#202020',
            focusColor: '#4a7bff',
            onCompositionStart() {
              state.composing = true;
              return true;
            },
            onCompositionUpdate(event) {
              state.composition = event.text;
              state.cursor = event.cursor;
              return true;
            },
            onCompositionEnd() {
              state.composing = false;
              state.composition = '';
              return true;
            },
            onCommit(event) {
              state.input += event.text;
              state.composing = false;
              state.composition = '';
              return true;
            },
          },
          h(TEXT, { text: `${state.input}${state.composition}${state.composing ? '|' : ''}` })),
        // A scroll container: the lines are taller than the panel, the panel clips them, and the
        // wheel moves the offset. Nothing in the layout changes when it scrolls.
        h('view',
          // A definite viewport: without it the column sizes itself to the content it is supposed
          // to clip, which is the flexbox minimum-content rule biting from the other side.
          { direction: 0, height: 440, gap: 6, minHeight: 0, clip: true, scrollable: true },
          Array.from({ length: 12 }, (item, index) => h(TEXT, {
            text: `${index + 1}. ${messages.note}`,
          }))))));
}

module.exports = { MESSAGES, initialState, setLocale, view };

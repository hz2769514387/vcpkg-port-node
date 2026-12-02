'use strict';
// The framework layer, the part a product's own users write against.
//
// Three pieces, and nothing else: a vnode constructor, a reconciler that turns the difference between
// two renderings into operations, and a root that owns the frame. Everything that is expensive is on
// the other side of the boundary (layout, hit testing, the retained tree); everything that is
// ergonomic is here (components, state, events).
//
// The reconciler is deliberately index-based and keyless, which is the smallest thing that is still
// honest: children are matched by position and tag, a different tag replaces the node, and a list that
// reorders pays for it. That limitation is stated in the test that covers it rather than hidden.
const core = require('ui-native');

const TEXT = '#text';

// A keyed child is matched by key across renders; everything else is matched by position.
function isKeyed(children) {
  return children.length > 0 && children.every((child) => child.key !== undefined);
}

function h(tag, props, ...children) {
  const key = props && props.key;
  return {
    tag,
    key,
    props: props || {},
    children: children.flat(Infinity).filter((child) => child != null && child !== false)
      .map((child) => (typeof child === 'object' ? child : h(TEXT, { text: String(child) }))),
  };
}

// --- the op stream ------------------------------------------------------------------------------
//
// Fixed-width, little endian, exactly what cases/gui/core.cpp parses. A growable Uint8Array with a
// DataView on top; `bytes()` trims the unused tail before it crosses the boundary.
class Ops {
  constructor() {
    this.buffer = new ArrayBuffer(1024);
    this.view = new DataView(this.buffer);
    this.bytes8 = new Uint8Array(this.buffer);
    this.at = 0;
    this.count = 0;
  }

  reserve(count) {
    if (this.at + count <= this.buffer.byteLength) {
      return;
    }
    let capacity = this.buffer.byteLength * 2;
    while (capacity < this.at + count) {
      capacity *= 2;
    }
    const grown = new ArrayBuffer(capacity);
    new Uint8Array(grown).set(this.bytes8.subarray(0, this.at));
    this.buffer = grown;
    this.view = new DataView(grown);
    this.bytes8 = new Uint8Array(grown);
  }

  create(id, tag) {
    this.reserve(6);
    this.view.setUint8(this.at, 1);
    this.view.setUint32(this.at + 1, id, true);
    this.view.setUint8(this.at + 5, tag);
    this.at += 6;
    this.count += 1;
  }

  delete(id) {
    this.reserve(5);
    this.view.setUint8(this.at, 2);
    this.view.setUint32(this.at + 1, id, true);
    this.at += 5;
    this.count += 1;
  }

  append(parent, child) {
    this.reserve(9);
    this.view.setUint8(this.at, 3);
    this.view.setUint32(this.at + 1, parent, true);
    this.view.setUint32(this.at + 5, child, true);
    this.at += 9;
    this.count += 1;
  }

  insert(parent, index, child) {
    this.reserve(11);
    this.view.setUint8(this.at, 4);
    this.view.setUint32(this.at + 1, parent, true);
    this.view.setUint16(this.at + 5, index, true);
    this.view.setUint32(this.at + 7, child, true);
    this.at += 11;
    this.count += 1;
  }

  prop(id, prop, value) {
    this.reserve(10);
    this.view.setUint8(this.at, 6);
    this.view.setUint32(this.at + 1, id, true);
    this.view.setUint8(this.at + 5, prop);
    this.view.setFloat32(this.at + 6, value, true);
    this.at += 10;
    this.count += 1;
  }

  // Colours travel as u32, not as a float property: 0xFF40A060 does not survive a float32
  // round-trip, and a framework that repaints a slightly different colour is a bug report waiting
  // to happen. `slot` picks which of the three a node paints with - base, pointer over it, or held
  // down - so hover and press never need a JavaScript re-render.
  color(id, slot, value) {
    this.reserve(10);
    this.view.setUint8(this.at, 8);
    this.view.setUint32(this.at + 1, id, true);
    this.view.setUint8(this.at + 5, slot);
    this.view.setUint32(this.at + 6, value >>> 0, true);
    this.at += 10;
    this.count += 1;
  }

  text(id, value) {
    const bytes = Buffer.from(value, 'utf8');
    this.reserve(7 + bytes.length);
    this.view.setUint8(this.at, 7);
    this.view.setUint32(this.at + 1, id, true);
    this.view.setUint16(this.at + 5, bytes.length, true);
    this.bytes8.set(bytes, this.at + 7);
    this.at += 7 + bytes.length;
    this.count += 1;
  }

  bytes() {
    return this.bytes8.subarray(0, this.at);
  }
}

// Prop ids, mirrored from core.cpp. A name lookup per property per frame is the cost the wire format
// exists to avoid.
const PROPS = {
  width: 1,
  height: 2,
  flexGrow: 3,
  padding: 4,
  gap: 5,
  direction: 7,
  maxLines: 8,
  scrollY: 9,
  clip: 10,
  minHeight: 11,
};

// The three colours a node can paint with, in the order the core's ColourSlot expects.
const COLOURS = { color: 0, hoverColor: 1, pressColor: 2, focusColor: 3 };

function color(value) {
  if (typeof value === 'number') {
    return value >>> 0;
  }
  const match = /^#([0-9a-f]{6})$/i.exec(String(value));
  if (match === null) {
    throw new Error(`not a colour: ${value}`);
  }
  return (0xff000000 | parseInt(match[1], 16)) >>> 0;
}

// Handles come from the core, which is one per environment, so the counter is module-level: two
// Roots in one process would otherwise both start at 2 and the second one's CREATE would collide
// with the first one's tree.
let nextHandle = 2;

class Root {
  constructor(width, height) {
    this.width = width;
    this.height = height;
    this.previous = null;
    this.pending = null;
    this.dirty = false;
    this.flushes = 0;
    this.byId = new Map();
    // The scroll offset of each scroll container, in JavaScript. The core owns the value and clamps
    // it; keeping the last applied number here is what lets a wheel event be a delta.
    this.scroll = new Map();
    // Tab order is tree order, gathered from the last rendering.
    this.focusables = [];
  }

  // The application's half of a frame: describe the UI for this state. Nothing is sent to native
  // until `flush`, so ten state changes in one frame cost one reconciliation.
  render(vnode) {
    this.pending = vnode;
    this.dirty = true;
  }

  // The frame's other half: apply what changed, then lay out and draw. Returns the display list, or
  // null when nothing changed - a frame with no dirty state must not repaint.
  flush() {
    if (!this.dirty) {
      return null;
    }
    const ops = new Ops();
    this.patch(1, this.previous, this.pending, ops, -1);
    this.previous = this.pending;
    this.pending = null;
    this.dirty = false;
    this.flushes += 1;
    if (ops.count > 0) {
      core.apply(ops.bytes());
    }
    this.collectFocusables();
    return { ops: ops.count, display: core.render(this.width, this.height) };
  }

  patch(parent, previous, next, ops, index) {
    if (previous == null) {
      this.create(parent, next, ops, index);
      return;
    }
    if (previous.tag !== next.tag) {
      ops.delete(previous.id);
      this.forget(previous);
      this.create(parent, next, ops, index);
      return;
    }
    next.id = previous.id;
    this.byId.set(next.id, next);
    this.updateProps(next, previous.props, ops);
    if (next.tag === TEXT) {
      if ((previous.props.text || '') !== (next.props.text || '')) {
        ops.text(next.id, next.props.text || '');
      }
      return;
    }
    if (isKeyed(previous.children) && isKeyed(next.children) && next.children.length > 0) {
      this.patchKeyed(next.id, previous.children, next.children, ops);
      return;
    }
    const common = Math.min(previous.children.length, next.children.length);
    for (let i = 0; i < common; i += 1) {
      this.patch(next.id, previous.children[i], next.children[i], ops, i);
    }
    for (let i = common; i < next.children.length; i += 1) {
      this.create(next.id, next.children[i], ops, -1);
    }
    for (let i = previous.children.length - 1; i >= common; i -= 1) {
      ops.delete(previous.children[i].id);
      this.forget(previous.children[i]);
    }
  }

  // Children with keys are matched by key, not by position - which is what makes a reordered list
  // cost moves instead of recreations, and what keeps the handle behind a row (and its state, and
  // its text cursor) when the list changes order. A node that moves is re-inserted at its new index;
  // the core's INSERT already detaches before it attaches, so there is no separate MOVE op.
  patchKeyed(parent, previous, next, ops) {
    const byKey = new Map();
    for (const child of previous) {
      byKey.set(child.key, child);
    }
    // `order` mirrors the native child order as the ops are applied, which is how a move is noticed
    // without asking the core where things are.
    const order = previous.map((child) => child.id);
    const kept = new Set();

    for (let index = 0; index < next.length; index += 1) {
      const child = next[index];
      const match = byKey.get(child.key);
      if (match === undefined) {
        this.create(parent, child, ops, index);
        order.splice(index, 0, child.id);
        continue;
      }
      kept.add(child.key);
      this.patch(parent, match, child, ops, index);
      const at = order.indexOf(child.id);
      if (at !== index) {
        ops.insert(parent, index, child.id);
        order.splice(at, 1);
        order.splice(index, 0, child.id);
      }
    }

    for (const child of previous) {
      if (!kept.has(child.key)) {
        ops.delete(child.id);
        this.forget(child);
      }
    }
  }

  create(parent, vnode, ops, index) {
    const id = nextHandle;
    nextHandle += 1;
    vnode.id = id;
    ops.create(id, vnode.tag === TEXT ? 1 : 0);
    this.byId.set(id, vnode);
    if (vnode.tag === TEXT) {
      ops.text(id, vnode.props.text || '');
    }
    this.updateProps(vnode, {}, ops);
    if (index < 0) {
      ops.append(parent, id);
    } else {
      ops.insert(parent, index, id);
    }
    for (const child of vnode.children) {
      this.create(id, child, ops, -1);
    }
  }

  updateProps(vnode, previous, ops) {
    for (const [name, prop] of Object.entries(PROPS)) {
      const value = vnode.props[name];
      if (value === undefined) {
        continue;
      }
      const encoded = Number(value);
      const before = previous[name] === undefined ? undefined : Number(previous[name]);
      if (before !== encoded) {
        ops.prop(vnode.id, prop, encoded);
      }
    }
    for (const [name, slot] of Object.entries(COLOURS)) {
      const value = vnode.props[name];
      if (value === undefined) {
        continue;
      }
      const encoded = color(value);
      const before = previous[name] === undefined ? undefined : color(previous[name]);
      if (before !== encoded) {
        ops.color(vnode.id, slot, encoded);
      }
    }
  }

  forget(vnode) {
    if (vnode.id !== undefined) {
      this.byId.delete(vnode.id);
    }
    for (const child of vnode.children) {
      this.forget(child);
    }
  }

  // --- the pointer ------------------------------------------------------------------------------
  //
  // Hover and press are *states*, kept in the core: a pointer over a node changes the colour that
  // node paints, and nothing crosses the boundary for it. What crosses is the question "did the
  // hovered node change", so the host knows whether to repaint - that is `move`.
  //
  // A click is a state machine, not a mouse-down: it is a press and a release on the same node.
  // Declaring it here rather than in the host is what lets a test drive it without a window.
  move(x, y) {
    this.hovered = core.stats().hover;
    return core.pointerMove(x, y);
  }

  down(x, y) {
    this.pressed = core.pointerDown(x, y);
    this.hovered = this.pressed;
    this.focusAt(x, y);
    return this.pressed;
  }

  up(x, y) {
    const released = core.pointerUp();
    const target = core.hitTest(x, y);
    if (released === 0 || target !== released) {
      return { handled: false, target, order: [] };
    }
    return this.dispatch(target, x, y);
  }

  // The convenience the tests use: press and release in one call.
  press(x, y) {
    this.down(x, y);
    return this.up(x, y);
  }

  collectFocusables() {
    const ids = [];
    const walk = (vnode) => {
      if (vnode === null || vnode === undefined) {
        return;
      }
      if (vnode.props && vnode.props.focusable && vnode.id !== undefined) {
        ids.push(vnode.id);
      }
      for (const child of vnode.children || []) {
        walk(child);
      }
    };
    walk(this.previous);
    this.focusables = ids;
  }

  // Focus is a state in the core; this only decides which node deserves it.
  focusAt(x, y) {
    for (let id = core.hitTest(x, y); id !== 0; id = core.parent(id)) {
      const vnode = this.byId.get(id);
      if (vnode && vnode.props && vnode.props.focusable) {
        return core.setFocus(id);
      }
    }
    return false;
  }

  focused() {
    return core.stats().focus;
  }

  // Tab walks the tree order, with wrap-around. Shift+Tab walks it backwards.
  tab(shift = false) {
    const ids = this.focusables;
    if (ids.length === 0) {
      return false;
    }
    const current = ids.indexOf(this.focused());
    const next = (current + (shift ? -1 : 1) + ids.length) % ids.length;
    return core.setFocus(ids[next]);
  }

  // A key is dispatched from the focused node up, capture first and bubble second - the same walk
  // a pointer takes, so a container can own the shortcuts for everything in it.
  key(name) {
    return this.walk('KeyDown', { key: name });
  }

  // Composition is a sequence, not one event: start, zero or more updates with the current string
  // and caret, then either a commit or an end. Every step takes the same capture/bubble walk keys
  // do, so a focused editable node and its ancestors can both observe it.
  ime(type, text, cursor) {
    const names = {
      start: 'CompositionStart',
      update: 'CompositionUpdate',
      end: 'CompositionEnd',
      commit: 'Commit',
    };
    const name = names[type];
    if (name === undefined) {
      return false;
    }
    return this.walk(name, { text: text || '', cursor: cursor || 0 });
  }

  // One walk, two phases: capture from the root down, then bubble from the focused node up, where a
  // handler returning true stops it. Both keys and composition use this.
  walk(name, payload) {
    const target = this.focused();
    if (target === 0) {
      return false;
    }
    const chain = [];
    for (let id = target; id !== 0; id = core.parent(id)) {
      chain.push(id);
    }
    const capture = `on${name}Capture`;
    const bubble = `on${name}`;
    let handled = false;
    for (const id of chain.slice().reverse()) {
      const vnode = this.byId.get(id);
      const handler = vnode && vnode.props && vnode.props[capture];
      if (handler) {
        handler({ ...payload, target });
        handled = true;
      }
    }
    for (const id of chain) {
      const vnode = this.byId.get(id);
      const handler = vnode && vnode.props && vnode.props[bubble];
      if (handler) {
        handled = true;
        if (handler({ ...payload, target }) === true) {
          break;
        }
      }
    }
    return handled;
  }

  // The hit test on its own, for a case that wants to ask "what is under this point" without
  // delivering anything.
  at(x, y) {
    return core.hitTest(x, y);
  }

  // A wheel is a gesture, not a frame: it finds the nearest scrolling ancestor and moves its offset,
  // which is a number the core clamps against the layout it already has. No op stream, no diff -
  // the next paint uses the new offset.
  wheel(x, y, delta) {
    const target = core.hitTest(x, y);
    for (let id = target; id !== 0; id = core.parent(id)) {
      const vnode = this.byId.get(id);
      if (vnode && vnode.props && vnode.props.scrollable) {
        const applied = core.setScroll(id, (this.scroll.get(id) || 0) + delta);
        this.scroll.set(id, applied);
        return true;
      }
    }
    return false;
  }

  // The walk itself: native hit test, then up the tree, where the handlers live.
  dispatch(target, x, y) {
    if (target === 0) {
      return { handled: false, target: 0, order: [] };
    }
    const chain = [];
    for (let id = target; id !== 0; id = core.parent(id)) {
      chain.push(id);
    }
    const order = [];
    for (const id of chain.slice().reverse()) {
      const vnode = this.byId.get(id);
      const handler = vnode && vnode.props.onPressCapture;
      if (handler) {
        order.push(`capture:${id}`);
        handler({ target, x, y });
      }
    }
    for (const id of chain) {
      const vnode = this.byId.get(id);
      const handler = vnode && vnode.props.onPress;
      if (handler) {
        order.push(`bubble:${id}`);
        if (handler({ target, x, y }) === true) {
          break;
        }
      }
    }
    return { handled: order.length > 0, target, order };
  }

  // A frame with no diff but a different paint: the hovered or pressed node changed colour inside
  // the core, so the display list has to be rebuilt even though no op was applied.
  repaint() {
    return core.render(this.width, this.height);
  }

  stats() {
    return { ...core.stats(), flushes: this.flushes };
  }
}

module.exports = { h, Root, TEXT, color };

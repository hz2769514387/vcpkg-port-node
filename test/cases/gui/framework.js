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

function h(tag, props, ...children) {
  return {
    tag,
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
const COLOURS = { color: 0, hoverColor: 1, pressColor: 2 };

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

class Root {
  constructor(width, height) {
    this.width = width;
    this.height = height;
    this.previous = null;
    this.pending = null;
    this.dirty = false;
    this.flushes = 0;
    this.nextId = 2;
    this.byId = new Map();
    // The scroll offset of each scroll container, in JavaScript. The core owns the value and clamps
    // it; keeping the last applied number here is what lets a wheel event be a delta.
    this.scroll = new Map();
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

  create(parent, vnode, ops, index) {
    const id = this.nextId;
    this.nextId += 1;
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

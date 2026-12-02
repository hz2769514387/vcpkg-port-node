'use strict';
// The protocol is the ABI between the framework layer and the core, so it is tested where it is
// written: by hand, with bytes. A malformed frame must be rejected loudly instead of half applied,
// and an unknown handle must be an error rather than a crash.
const core = require('ui-native');

function assert(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function fail(message) {
  globalThis.__gui_error = message;
  globalThis.__gui_done = true;
}

function expectApplyError(build, expectedCode, what) {
  let error = null;
  try {
    core.apply(build());
  } catch (caught) {
    error = caught;
  }
  assert(error !== null, `${what} was accepted`);
  if (expectedCode !== undefined) {
    assert(error.code === expectedCode, `${what} failed with code ${error.code}, expected ${expectedCode}`);
  }
}

function buffer(size) {
  const bytes = new Uint8Array(size);
  return { bytes, view: new DataView(bytes.buffer), at: 0 };
}

function u8(writer, value) {
  writer.view.setUint8(writer.at, value);
  writer.at += 1;
}

function u16(writer, value) {
  writer.view.setUint16(writer.at, value, true);
  writer.at += 2;
}

function u32(writer, value) {
  writer.view.setUint32(writer.at, value, true);
  writer.at += 4;
}

function f32(writer, value) {
  writer.view.setFloat32(writer.at, value, true);
  writer.at += 4;
}

function run() {
  assert(core.api === 1, `the core reports api ${core.api}`);

  // 1. Not a typed array: the boundary refuses anything it cannot read as bytes.
  let error = null;
  try {
    core.apply('sixty bytes of nonsense');
  } catch (caught) {
    error = caught;
  }
  assert(error !== null, 'apply accepted a string');

  // 2. A truncated CREATE: one opcode and two bytes of a four-byte handle.
  expectApplyError(() => new Uint8Array([1, 7, 7]), 'E_OPS', 'a truncated CREATE');

  // 3. A property on a handle that does not exist.
  expectApplyError(() => {
    const writer = buffer(10);
    u8(writer, 6);
    u32(writer, 4242);
    u8(writer, 1);
    f32(writer, 10);
    return writer.bytes;
  }, 'E_OPS', 'a property on an unknown handle');

  // 4. A create/delete round trip leaves the node count where it started.
  const before = core.stats().nodes;
  const create = buffer(6 + 9);
  u8(create, 1);
  u32(create, 900);
  u8(create, 0);
  u8(create, 3);
  u32(create, 1);
  u32(create, 900);
  const applied = core.apply(create.bytes.subarray(0, create.at));
  assert(applied === 2, `two ops were read as ${applied}`);
  assert(core.stats().nodes === before + 1,
    `the created node did not appear: ${core.stats().nodes} against ${before}`);

  const remove = buffer(5);
  u8(remove, 2);
  u32(remove, 900);
  core.apply(remove.bytes.subarray(0, remove.at));
  assert(core.stats().nodes === before,
    `the deleted node is still there: ${core.stats().nodes} against ${before}`);

  // 5. The core never writes a property on a handle it removed.
  expectApplyError(() => {
    const writer = buffer(10);
    u8(writer, 6);
    u32(writer, 900);
    u8(writer, 1);
    f32(writer, 10);
    return writer.bytes;
  }, 'E_OPS', 'a property on a deleted handle');

  console.log(`gui: framework protocol rejected 3 malformed frames and round-tripped a node`);
  console.log(`gui: framework protocol ${core.stats().ops} ops applied in total`);
  globalThis.__gui_frames = 1;
  globalThis.__gui_done = true;
}

try {
  run();
} catch (caught) {
  fail(caught && caught.message ? caught.message : String(caught));
}

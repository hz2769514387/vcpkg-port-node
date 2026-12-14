// The runtime has to report the libraries this process linked directly: one copy of each, not
// two (issue #172). The C side passes its own versions as arguments; the runtime's are in
// process.versions.
const arg = (name) => {
  const prefix = `--c-${name}=`;
  const hit = process.argv.find((value) => value.startsWith(prefix));
  return hit ? hit.slice(prefix.length) : null;
};

const failures = [];
const check = (ok, what) => {
  console.log(`${ok ? 'ok   ' : 'FAIL '} ${what}`);
  if (!ok) {
    failures.push(what);
  }
};

const cZlib = arg('zlib');
const cOpenSSL = arg('openssl');

check(
  cZlib !== null && process.versions.zlib === cZlib,
  `zlib is one library (linked ${cZlib}, runtime ${process.versions.zlib})`,
);
check(
  cOpenSSL !== null && process.versions.openssl === cOpenSSL,
  `openssl is one library (linked ${cOpenSSL}, runtime ${process.versions.openssl})`,
);

if (failures.length > 0) {
  console.error(`coexist: ${failures.length} check(s) failed`);
  process.exitCode = 1;
} else {
  console.log('coexist: the runtime reports the libraries this process linked');
}

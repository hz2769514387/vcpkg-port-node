# Registry ports this repository replaces

Every directory under `ports/` is an overlay. When it carries a name that the registry also
has, declaring `overlay-ports` does not just give **node** that library: it gives the whole
dependency graph that library, and there is no per-port opt-out. This file is the disclosure
that goes with that behaviour, and `tools/check_repo.py` fails when a port exists without a
row here.

The versions on the right are what the registry ships at the pinned baseline
(`vcpkg 2026.10.16`, ADR 0003). "Graph gets" is what every consumer in the same manifest
receives.

Both version columns are checked, by two tools that own one column each: `tools/overlay_table.py`
compares "graph gets" with the port's own manifest, and `tools/overlay_report.py` compares
"registry" with `docs/overlay-versions.json` - the recorded reading of a vcpkg checkout at the
pin - and reports whether each overlay is ahead of, level with, or behind the version Node.js
itself vendors. The prose beside them is written by a person; a tool cannot say why a fork
matters.

| port | registry | graph gets | what changes for you |
|---|---|---|---|
| `libuv` | 1.52.1 | 1.52.1 plus Node.js's four backports (`unix/fs.c`, `uv-common.c`, `win/fs-event.c`, `win/tcp.c`) | same version, different source: the registry build does not carry Node.js's fixes. A consumer that links libuv gets Node.js's variant, not upstream 1.52.1 |
| `brotli` | 1.2.0 | **1.2.1** plus Node.js's `c/common/platform.h` | the version is ahead of the registry on purpose: CVE-2026-111497 is fixed in 1.2.1, and Node.js v26.12.1 carries that same fix as a cherry-pick into its 1.2.0. Shipping the registry's 1.2.0 would leave the delivered library vulnerable to a CVE the release it claims to package has fixed. The header patch is unchanged in kind (IA64 target, `BROTLI_MODEL` guards) and regenerated for 1.2.1 |
| `c-ares` | 1.34.8 | **1.34.9** | the registry is one patch release behind the Node.js v26.12.1 tree, and this port externalizes c-ares: the 1.34.9 update is part of that release's security content, so shipping 1.34.8 would deliver a library older than the release it claims to package. No source patches - the built sources are upstream's |
| `ada-url` | 4.0.0 | **4.1.1** | minor version ahead of the registry on purpose: Node.js v26.15.1 ships ada 4.1.1 (its `deps/ada` amalgamation says `ADA_VERSION 4.1.1`), and that bump - URLPattern relative-input matching, IDNA tables, `url_search_params` memory-safety fixes - is the content of the patch release, so the registry's 4.0.0 would deliver an older parser than the release this port claims to package. The 4.0.0 overlay that used to pin this was withdrawn in issue #166 once the registry caught up; Node.js has now moved past the registry again |
| `zlib` | 1.3.2 (madler) | Chromium fork, `1.4` | compression behaviour and `process.versions.zlib` are Node.js's. **248 registry ports depend on zlib** and all of them get the fork. Evidence and accepted downside: `docs/zlib-fork.md` |
| `simdutf` | 9.1.1 | **8.2.0**, built as **C++20** with `SIMDUTF_ATOMIC_REF` | not the version V8 vendors (7.7.0, a single header): the overlay ships the 8.2.0 the port was verified against, and what matters is the build - C++20 with `SIMDUTF_ATOMIC_REF`, which compiles the atomic base64 entry points V8 calls. A consumer that uses simdutf's C++ API must compile as C++20 too |
| `sqlite3` | 3.53.4 | 3.54.1 with `SQLITE_ENABLE_FTS3_PARENTHESIS` and `SQLITE_ENABLE_RBU` | newer minor than the registry, two extra features on. A consumer that links sqlite3 sees both |
| `simdjson` | 5.0.2 | 5.3.0 | minor version; a consumer that also uses simdjson gets the 5.3 C++ API Node.js compiles, not the registry's 5.0.2 |
| `nghttp2` | 1.70.0 | **1.71.0** | minor version; the public header and the session/HPACK internals move, so the registry build is not the library Node.js is tested against |
| `llhttp` | 9.3.1 | **9.5.0** | minor version, generated parser included; a consumer that links llhttp sees the newer parser |
| `zstd` | 1.5.7 | **1.6.0** | minor version; compression behaviour and `process.versions.zstd`-driven paths are the Node.js tree's, and every registry port that names zstd gets this one |
| `hdr-histogram` | 0.11.10 | 0.12.1 | the version Node.js v26.15.1 vendors (`HDR_HISTOGRAM_VERSION 0.12.1`); a patch ahead of 0.12.0, and the registry's 0.11.10 is behind both |
| `libffi` | 3.8.0 | **3.8.2** | patch version; ABI compatible |
| `mbedtls` | 3.6.5 | **4.0.0 development snapshot** | **breaking**: 4.0 splits the library (`libmbedcrypto` becomes `tfpsacrypto`) and changes APIs. LIEF 1.0.0's external branch requires 4.0 (`find_package(MbedTLS 4.0.0)`), so the graph cannot stay on 3.x while this port is consumed. A project that also uses mbedtls 3.x directly will not build against it |
| `frozen` | 1.2.0 | 1.2.0, commit `61dce5a` (post-1.2.0, 2025-07-29) | headers differ in six files; header-only, so a consumer only sees the difference if it relies on behaviour that changed |
| `tcb-span` | 2022-06-15 | 2022-06-15, plus a two-line no-exceptions `#include` fix | additive: the fix only makes the header compile with exceptions disabled |
| `lief` | 0.17.6 | 1.0.0 | major version jump (0.x to 1.0); the C++ and C APIs both moved. All of LIEF's own dependencies are separate vcpkg packages, so those still resolve to the versions listed here Its `utf8cpp` now comes from an overlay as well: the baseline moved that library to 4.2.1, which removed the three-argument `validate_next` LIEF 1.0.0 calls, so `ports/utfcpp` pins 4.1.1 - the last release with that overload and the version the 2026.07.29 baseline shipped. |
| `utfcpp` | 4.2.1 | **4.1.1** | one minor back, on purpose: 4.2 removed `internal::validate_next(it, end, cp)` and LIEF 1.0.0 - the version Node.js v26.12.1 ships - calls it. Same major, so the `utf8cpp::utf8cpp` target and the `share/utf8cpp/cmake` layout are exactly what the registry version gives, and LIEF is the only consumer in this graph |
| `openssl` | 3.6.5 | 3.6.5, with its **C code built by clang-cl** instead of cl.exe | same version and same source; the Windows binary is a different build of it, by the compiler Node.js itself requires. Issue #22: with cl.exe-built OpenSSL, arm64 Windows crashed in 250 silent TLS cases while the official Node.js binary was clean on the same runner; with clang-cl-built OpenSSL the same suite passes (100%, 0 crashes). The port and the consumer are both clang-cl, which is what vcbuild.bat requires of Node.js >= 24 - and so is ICU, which is the other library in the graph whose cl.exe build is load-bearing (see its row) |
| `icu` | 78.3 | 78.3, with Node.js's era-fallback fix, a clang offsetof fix, and a **clang-cl build** | same version and same data. The two patches are dormant with full ICU data (the era fallback only triggers on trimmed data, and the offsetof fix is clang-only) and exist so the tree compiles under clang-cl rather than to change ICU's behaviour. The compiler is the point of the overlay: a cl.exe-built ICU aborts a clang-cl Debug process the first time it formats a date (issue #27) |
| `vcpkg-make` | 2026-07-09 | 2026-07-09#2, driving a clang-cl triplet as well as cl.exe | a helper port, not a library: every autotools-based dependency in the graph runs through these CMake scripts. The registry copy keys its cl.exe special cases on "the frontend variant is MSVC", which clang-cl also is, and two of them are wrong for it: the assembler never reached `PATH` (the shell splits a spaced `CCAS`), and `llvm-lib` was wrapped in `ar-lib` with `ARFLAGS=cr` instead of using `llvm-ar`. This copy gates those two fixes on the compiler id as well, so a cl.exe triplet and every Unix triplet run the registry's code unchanged; everything else stays, including the libtool escaping a Debug build's `-RTC1` needs. The environment is not the port's job: a clang-cl triplet has to set `VCPKG_LOAD_VCVARS_ENV ON` (docs/consumer-recipes.md §6). Why and what was measured: [ADR 0012](decisions/0012-vcpkg-make-supports-clang-cl.md) |
| `node-addon-api` | 8.9.2 | 8.9.2, with `napi.h` resolving against the node port's `include/node/node_api.h` | same upstream version, different dependency and contract: this copy depends on `node` instead of `node-api-headers`, installs no `lib/node.lib` (that is the node executable's import library, which an embedding engine does not have), and supports arm64 Windows, which the registry port's `supports` excludes. It is for an engine that embeds Node.js; a project that builds addons for an installed `node.exe` should use the registry port and not this overlay |
| `node` | - (not in the registry) | Node.js v26.15.1 built as a static or shared library | not a replacement: the curated registry cannot host this port (V8 is a Node.js-maintained fork, so the tree is always built here). Listed because the check requires a row for every port |


One row now reads as "older than the registry", and that is the point of that overlay rather than a
drift: `simdutf` ships the 8.2.0 the port was verified against, compiled the way V8 needs it
(`SIMDUTF_ATOMIC_REF`, C++20) - V8's own copy is 7.7.0, and the registry is now at 9.1.1. `openssl`
is at the registry's 3.6.5 again - the overlay exists for the compiler, not for the
version - and it is a whole portfile derived from a baseline, so refreshing it (#29) means re-deriving
the two deliberate edits rather than editing a version line.

## Why keep these overlays instead of waiting for the registry

The port's contract is that the delivered library behaves like the Node.js release it is built
from: same dependency versions where behaviour is observable, same compression, same unicode
handling, same TLS stack. The registry moves on its own schedule; the release notes for
each overlay are in `ports/<name>/vcpkg.json` and `docs/dependency-disposition.md`. Where the
registry is at or ahead of what the tree needs, this repository uses the registry port - the
overlay list is only the set of exceptions to that rule.

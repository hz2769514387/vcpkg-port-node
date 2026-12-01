# Documentation

Design notes, decisions, and reference material for this repository. Everything here is
versioned with the code and reviewed in pull requests.

## Conventions

- English only, like every tracked file. Personal working notes live in `.user_local/`,
  which is untracked.
- One topic per file, `kebab-case.md`, listed in the index below.
- **Decisions are recorded as ADRs** in `docs/decisions/` — see
  [decisions/0001](decisions/0001-record-decisions-as-adrs.md). An accepted ADR is not
  edited; a change of mind gets a new ADR that supersedes it.
- Long-lived reference material (dependency disposition, build reference, CI reference)
  lives directly under `docs/`.
- Text that only makes sense together with one change belongs in that pull request or
  commit message, not here.

## Index

| Document | Purpose | Status |
|---|---|---|
| [decisions/](decisions/README.md) | Architecture decision records | active |
| [dependency-disposition.md](dependency-disposition.md) | Per-dependency verdict for the Node.js v26 line: externalized, overlay-pinned, or vendored — with the measurements behind each | active |
| [build.md](build.md) | How the port builds Node.js (gyp → ninja): the externalization mechanism, the platform quirks, and the fixes the port must carry | active |
| [zlib-fork.md](zlib-fork.md) | The zlib overlay port: which fork, pinned at which commit, verified how, what it costs consumers, and what it measures | active |
| [ci.md](ci.md) | Workflows, the platform matrix, what each gate decides, caching, the release watcher | active |
| [node-suite.md](node-suite.md) | How Node.js's own test suite is run, how to read a result, and what may be allowed to fail | active |
| [versioning.md](versioning.md) | Versions (release date, Node.js, vcpkg), `versions.json`, branches, tags, and the support window | active |
| [overlay-replacements.md](overlay-replacements.md) | Every port under `ports/` that replaces a registry port, and what that changes for a consumer's graph | active |
| [overlay-versions.json](overlay-versions.json) | The machine-readable half of the two tables above: for every overlay, the registry version at the pinned vcpkg release and the version of the same library inside the Node.js tree. `tools/overlay_report.py` keeps it true and reports the drift | active |
| [consumer-recipes.md](consumer-recipes.md) | The five build shapes a consumer uses - static single executable, shared library, Debug, cross build, clang-cl graph - with the triplet, the preset and the CMake that make each one work; plus native addon loading, the ways a host drives the loop and calls into JavaScript, and the GUI host that needs all of them at once | active |

## Where work items live

Issues, not documents: one issue per verifiable task, with a closing condition. Research
spikes get an issue too — their conclusion is written up here as a document, because an
issue thread is where the deliberation belongs, not the outcome.

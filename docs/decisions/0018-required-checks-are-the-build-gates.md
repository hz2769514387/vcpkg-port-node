# 0018 - The build gates are required checks, kept off documentation changes by a classifier

- Status: Accepted
- Date: 2026-12-15
- Supersedes in part: [0010](0010-build-cells-run-when-a-change-can-affect-the-build.md) and
  [0015](0015-four-ci-gates-on-every-push.md)

## Context

AGENTS.md §4 says a pull request carries green CI and that the full matrix is expected green on
`main` for every commit that touched a build-affecting path. That was a convention, not a gate:
branch protection required only `hygiene`, and `ci.yml`, `debug.yml` and `matrix.yml` were
path-filtered so a documentation-only change did not start them at all (ADR 0010). So a red build
leg could merge, while the one required check - whose last two steps request nodejs.org and
api.github.com - could block every merge whenever an upstream service had a bad day (issue #168).

The build legs were not required for the same reason they were filtered: a job skipped by a path
filter never reports, and a required check that never reports stays pending forever, so a
documentation-only pull request that required the build legs could never merge. `strict: false`
also let a pull request merge without being up to date with `main`, so the green it was measured
against might not be the tree it landed on.

## Decision

Branch protection on `main` requires four checks: `hygiene`, `ci-gate`, `debug-gate` and
`matrix-gate`. `strict` stays false. Every blocking leg runs for two hours, so requiring a branch
to be rebased onto `main` would re-run the whole matrix after every unrelated merge - the CI cost
this repository spends deliberately rather than by accident. The weekly scheduled runs remain the
backstop that builds `main` itself.

The three blocking build workflows no longer filter `pull_request` by path. They start on every
pull request and begin with a cheap `classify` job that reads the pull request's changed files
(`ports/**`, `test/**`, `tools/**`, `.github/**`, `versions.json`, `versions/**`) and decides
whether the change can affect the build. When it cannot, the heavy legs are skipped and the gate
passes in seconds; when it can, the legs run. Push, schedule and manual runs skip that judgement
and always build, matching ADR 0010's rule that those runs exist to notice drift.

Each workflow ends with one gate job - `ci-gate`, `debug-gate`, `matrix-gate` - that fails when any
of that workflow's blocking legs did not succeed and passes when there was nothing to build. The
gate is the required check, not the individual legs: branch protection cannot tell a skipped leg
from a never-registered check, and the gate is always registered. `matrix-gate` aggregates only the
eight blocking cells - the four shared-libnode and the four clang-cl legs (issue #35); the four
experimental cells stay out of it and can still be red without blocking a merge. `skia.yml` stays a
separate, experimental, path-filtered workflow and is not required.

The two upstream-feed probes (`tools/node_release_watch.py --dry-run` and
`tools/vcpkg_release_watch.py --dry-run`) move out of `hygiene` into a separate `upstream-probe`
job that is not required, so a parser regression is still caught without letting an upstream outage
block merges.

## Consequences

- A documentation-only pull request costs about a minute: three `classify` jobs and three
  always-passing gates, instead of the nothing it cost when the workflows were path-filtered. That
  is the price of a required check that is actually present.
- A build-affecting pull request cannot merge on a red blocking leg by the gate rather than by
  convention; a red experimental leg still does not block.
- The path list now lives in three `classify` steps instead of three `paths:` filters. It is the
  same list and carries the same failure mode (a build input missing from it stops being built); it
  is still three files under `.github/**`, so editing it reruns the cells. Anything new at the
  repository root that a build consumes has to be added in the same commit.
- The classifier judges `github.event.pull_request.base.sha...head.sha`, so it sees the files the
  pull request changes rather than whatever else moved on the base meanwhile. A failed diff errs
  toward running the build.
- `strict` stays false, so a pull request may land on a `main` newer than the one it was measured
  against. That gap is accepted for the CI cost it avoids, with the weekly scheduled runs as the
  backstop.

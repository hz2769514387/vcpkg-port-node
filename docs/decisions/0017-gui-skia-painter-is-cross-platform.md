# 0017 - The GUI host's Skia painter is cross-platform, and headless where there is no window

Status: Accepted
Date: 2026-12-04
Supersedes: the Skia bullet of [ADR 0016](0016-gui-host-is-consumption-contract.md)

## Context

ADR 0016 accepted the GUI host with two painters behind one `Renderer` interface, and described
the Skia one as the place "the font question is answered properly (DirectWrite, a preferred
family per locale, per-code-point fallback)". Two things changed after it was accepted, and the
record was edited in place rather than superseded - which is what this ADR is for.

- DirectWrite is Windows-only. A painter built on it cannot be the cross-platform backend the
  contract implies, so the font manager became a system font manager per platform.
- A painter that can only be checked through a window is checked nowhere on Linux, where no
  window exists; `render_skia.cpp`'s fallback was never exercised outside Windows.

## Decision

- The Skia painter uses a system font manager per platform, with a preferred family per locale
  and per-code-point fallback, and consumes the same display list as the GDI painter.
- `gui.skia` asserts the four colours through `Renderer::Snapshot` on platforms where no window
  exists, and `skia.yml` runs that leg on Linux - the only place the font fallback is exercised
  outside Windows. The leg is non-blocking: it pulls the registry `skia` port into the graph, and
  a failure there is a finding rather than a merge blocker.

## Consequences

- The font fallback is exercised outside Windows for the first time, which is where a
  per-platform font manager is most likely to be wrong.
- ADR 0016 reads as accepted history again; this ADR is the current statement of the Skia half.
- A Skia regression on Linux does not block a merge, and `docs/ci.md` says so.

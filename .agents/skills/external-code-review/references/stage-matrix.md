# Stage review matrix & thread lifecycle

Loaded at Phase 0. Purpose: decide whether Gate 3.5 is recommended for a stage, which review lenses apply, and whether the lead should open a NEW AI Studio thread or reuse an existing stage thread.

## Review lenses

| Lens ID | What AI Studio / Local Reviewer Audits |
|---|---|
| `code-concurrency` | C++23 UB, aliasing, lifetime, 64B alignment, zero-alloc hot-path regressions, `std::stop_token`/watchdog/TSan races, `LeaseLock` transitions, signal-safety, USB driver teardown, parser bounds/fuzz safety |
| `security-threat-model` | `local` vs `lan` fail-closed startup, `SCOPED_API_TOKEN` constant-time checks, single-use 30 s `ws-ticket` replay/race, `allowed_cidrs`, `Host`/`Origin`, `capture_id` path confinement, body-size limits, browser in-memory-only token handling |
| `test-gap-spec-drift` | Untested error codes from `docs/project_understanding.md` §5, missing `docs/testing_spec.md` §4 Always-Tested invariants, drift between `schemas/*.schema.json`, `docs/api_projection.md`, C++ serializers, and TS generated types, `CODEOWNERS` / layer import leaks |
| `cold-reader-docs` | Clarity, accuracy, copy-paste correctness, and missing prerequisites in `docs/user/` and `docs/agent/` guides (incl. per-plugin dual docs and `~/.ssh/config` snippets) read as a brand-new engineer/agent |
| `phase-gate-holistic` | Cross-stage integration seam audit before closing a phase and opening the `dev -> main` PR |

## Per-stage Gate 3.5 matrix (`scope-lab`)

| Stage | Scope | Default Gate 3.5 | Active Lenses | Thread Directive |
|---|---|---|---|---|
| `0.1` | Bootstrap, CMake, `deps.json`, UI scaffold, CI | `skip-by-default` *(optional)* | `test-gap-spec-drift` | NEW thread *(only if lead opts in)* |
| `1.1` | `ConfigSystem` + Protected `HardwareSystem` | `recommended` | `code-concurrency`, `test-gap-spec-drift` | **NEW AI Studio thread** |
| `1.2` | Protected `AcquisitionSystem` (`SlabPool`, SIMD, `CaptureStore`, `request_id`) | `recommended` *(high value)* | `code-concurrency`, `test-gap-spec-drift` | **NEW AI Studio thread** |
| `1.3` | `AnalysisSystem`, `PluginRegistry`, Tier-1 plugins + docs | `recommended` | `code-concurrency`, `cold-reader-docs`, `phase-gate-holistic` | **NEW AI Studio thread** |
| `2.1` | `src/details/platform/` + `TransportSystem` (`ApiDispatcher`, `AuthMiddleware`, TLS/WS/UDS) | `recommended` *(critical)* | `security-threat-model`, `code-concurrency`, `test-gap-spec-drift` | **NEW AI Studio thread** |
| `2.2` | 4-artifact `scoped`, `scope-cli`, skills, install/remote docs | `recommended` | `test-gap-spec-drift`, `cold-reader-docs`, `phase-gate-holistic` | **NEW AI Studio thread** |
| `3.1` | Generated TS types, UI client/state/shell, `ws-ticket` auth | `recommended` | `security-threat-model`, `test-gap-spec-drift` | **NEW AI Studio thread** |
| `3.2` | Live UI workspace, rulers, Agent View, `lan`/TLS E2E + UI docs | `recommended` | `cold-reader-docs`, `test-gap-spec-drift`, `phase-gate-holistic` | **NEW AI Studio thread** |
| `4.1` | Opt-in `PicoDriver` (`libps5000a`) + hardware/HIL docs | `recommended` *(high value)* | `code-concurrency`, `cold-reader-docs` | **NEW AI Studio thread** |
| `5.1` | Tier-1.5 plugins (`diff_channel`, UART/SPI/CAN) + dual docs | `recommended` | `code-concurrency`, `cold-reader-docs` | **NEW AI Studio thread** |
| `5.2` | UI protocol overlays + virtualized decode table + `v1.0.0` | `recommended` | `cold-reader-docs`, `phase-gate-holistic` | **NEW AI Studio thread** |

## Dynamic thread rules (always state explicitly to the lead)

- **Default: NEW thread per stage.** Every stage starts a fresh AI Studio thread so prior pre-fix snapshots cannot poison the review.
- **When to REUSE the current stage thread:**
  1. Quick follow-up re-check of `BLOCKER`/`MAJOR` fixes landed inside the **same** stage (commit range `<prev_head>..<fix_head>`).
  2. Splitting a large stage into two back-to-back lens passes (e.g., `security-threat-model` first, then `cold-reader-docs` on the same pushed commit).
- **When to force a NEW thread mid-stage:** If a stage had a major redesign (> 5 files rewritten) or the current AI Studio thread has exceeded ~6 back-and-forth turns / shows stale line-number references — tell the lead explicitly to open a fresh thread and re-import `dev`.

> **Good:** "AI Studio Thread Action: **OPEN A NEW AI STUDIO THREAD** for Stage `2.1` (import `justyourcasualbotbot/scope-lab` branch `dev` at commit `<head_sha>`)."
> **Good (post-fix re-check):** "AI Studio Thread Action: **REUSE your Stage `2.1` AI Studio thread** (re-sync `dev` to `<fix_sha>`) — verifying only the 2 accepted `BLOCKER` fixes."
> **Bad:** Saying "paste this into AI Studio" without telling the lead whether to start fresh or reuse, or carrying one thread across Phases 1 → 3.

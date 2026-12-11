# AI Studio handover prompt template

Loaded at Phase 2. Purpose: produce a tight, low-noise, copy-pasteable prompt for Google AI Studio grounded in the pushed GitHub repository so AI Studio returns structured, verifiable findings instead of style nitpicks.

## Pre-emission checklist (verify before outputting prompt)

1. Confirm `dev` is pushed to `justyourcasualbotbot/scope-lab` via the Version-Control Sub-Agent.
2. Record exact `<base_sha>..<head_sha>` and the exact list of files created/modified in this stage.
3. Choose the exact **AI Studio Thread Action** banner (`OPEN A NEW AI STUDIO THREAD` vs. `REUSE Stage <phase.stage> AI Studio thread`) per `references/stage-matrix.md`.

## Lead header (displayed above the copy-paste block)

```text
=== Gate 3.5 AI Studio Handover — Stage <phase.stage> ===
AI Studio Thread Action: <OPEN A NEW AI STUDIO THREAD | REUSE your Stage <phase.stage> AI Studio thread>
GitHub Repo / Branch: justyourcasualbotbot/scope-lab @ dev (<head_sha>)
Active Lenses: <comma-separated lens IDs>
If AI Studio hits rate/context limits: reply "fallback" (runs local Review Sub-Agent) or "skip" (logs bypass and moves to Gate 4A).
```

## Copy-paste prompt block for AI Studio

```markdown
You are performing an independent **Gate 3.5 External Review** for `scope-lab` (`justyourcasualbotbot/scope-lab`, branch `dev`, commit range `<base_sha>..<head_sha>`).

### Context & Authoritative Baseline (Do NOT Re-Litigate)
Read these authoritative project docs in the repository before reviewing:
- `docs/project_understanding.md` (accepted architecture, 5 Stage-1 systems, error catalog §5, transport modes, UI D1–D21)
- `docs/testing_spec.md` (Four-Gate model, §4 Always-Tested invariants, §5 performance budgets)
- `docs/api_projection.md` (when API/UI surfaces changed)

### Stage Under Review: Stage <phase.stage> — <Stage Name>
- **Stage Goal:** <1-sentence goal from docs/project_plan.md>
- **Changed Files in Scope (`<base_sha>..<head_sha>`):**
  - `<path/1>`
  - `<path/2>`
- **Active Review Lenses (focus strictly on these):**
  - <Lens 1 + 1-line focus>
  - <Lens 2 + 1-line focus>

### Explicit Anti-Nitpick Rules
- **DO NOT** suggest re-architecting decisions already accepted in `docs/project_understanding.md` (e.g., SolidJS vs React, Boost.Beast vs Caddy, JSON+binary WS vs Protobuf, 5 Stage-1 systems).
- **DO NOT** report formatting, import sorting, or lint issues already enforced by `clang-format`, `clang-tidy`, or Biome.
- **DO NOT** invent speculative abstractions or future-proofing outside the active stage scope.
- **DO** cite exact `path:line` and concrete failure scenarios (race condition, UB, security bypass, spec contradiction, missing error code test, or broken user/agent doc step).

### Required Output Format
Return **ONLY** findings in the following structured format (or `NO FINDINGS` if clean). Keep each entry concise:

#### [SEVERITY: BLOCKER | MAJOR | MINOR | QUESTION] — <Short Title>
- **Lens:** `<lens-id>`
- **Location:** `<repo-relative-path>:<line-or-range>`
- **Invariant / Spec Violated:** `<concrete bug, UB, security flaw, or doc section>`
- **Failure Scenario:** `<how this breaks in practice>`
- **Suggested Fix:** `<minimal targeted fix within stage scope>`
```

## Good vs. Bad handover prompts

> **Good:** Pins `dev` SHA, lists the exact 8 changed files, selects `security-threat-model` + `code-concurrency`, explicitly forbids re-litigating Boost.Beast or SolidJS, and requires `path:line` + failure scenario.
> **Bad:** "Review my repo and tell me how to make it better" — produces 30 generic refactor suggestions and wastes triage tokens.

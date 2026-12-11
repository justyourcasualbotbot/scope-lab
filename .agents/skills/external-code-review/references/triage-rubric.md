# Review-Triage & Local-Fallback rubric

Loaded at Phase 3. Purpose: keep the Main Agent free from line-by-line review noise by delegating all verification to a strictly read-only **Review-Triage Sub-Agent** (for AI Studio findings) or **Local Review Sub-Agent** (for `fallback` override).

## Verdict definitions

| Verdict | Criteria | Downstream Action |
|---|---|---|
| **`ACCEPT`** | Verified in actual code/docs AND is a real `BLOCKER` or `MAJOR` defect: UB, memory/lifetime bug, concurrency/TSan race, zero-alloc violation, security bypass (`local`/`lan`/auth/CIDR/traversal), contract/schema mismatch, missing mandatory Always-Tested check or error code, or broken/misleading user/agent doc step. | Targeted fix task(s) executed by Task Sub-Agent through Gates 1–3 before Gate 4A. |
| **`DEFER`** | Verified valid `MINOR` improvement or non-blocking hardening that is outside the current stage's scope or not worth destabilizing the stage right now. | Optional GitHub issue via Version-Control Sub-Agent for a later stage. |
| **`REJECT`** | False positive: hallucinated symbol/line number, misread code (already handled elsewhere), formatting/lint nitpick covered by `clang-format`/`Biome`, or re-litigation of an accepted Doc 1–4 decision. | No code change; cite exact `file:line` or doc section proving rejection. |

## Strict sub-agent verification rules

1. **Read-only always:** Neither the Review-Triage Sub-Agent nor the Local Review Sub-Agent may edit tracked files or run `git`/`gh` write commands.
2. **Verify every single line citation:** Open every `path:line` cited by AI Studio. If the symbol or code doesn't match what AI Studio claimed, mark **`REJECT (stale/hallucinated citation)`** immediately.
3. **Check accepted docs before accepting design critiques:** Check `docs/project_understanding.md` and `docs/testing_spec.md` — any finding that contradicts an accepted decision is **`REJECT (out of spec)`** unless it reveals a genuine safety/security defect in the spec itself (in which case flag as `ESCALATE — SPEC GAP`).
4. **Deduplicate overlapping findings:** Merge duplicate AI Studio items pointing at the same root cause into one clean `ACCEPT` entry with a minimal `Files touched` fix hint.

## Output file format (`tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md`)

```markdown
# Gate 3.5 Review Triage — Stage <phase.stage>

- **Mode:** <triage_ai_studio | local_fallback_review>
- **Branch / Range:** dev (<base_sha>..<head_sha>)
- **Active Lenses:** <lenses>
- **Summary Counts:** ACCEPT=<N> | DEFER=<N> | REJECT=<N> | SPEC_GAP=<N>

## ACCEPT (Fix Before Gate 4A)
1. **[SEVERITY] <Title>** (`<path>:<line>`)
   - **Verified Evidence:** <exact code/doc proof>
   - **Recommended Fix Scope:** <minimal files & behavioral change>

## DEFER (Log Issue / Later Stage)
1. **[MINOR] <Title>** (`<path>:<line>`) — <brief rationale>

## REJECT (False Positive / Out of Spec)
1. **<Title>** — <exact file:line or doc section disproving the claim>
```

## Return contract to Main Agent

The sub-agent returns **only**:
- Triage file path: `tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md`
- One-line count summary: `ACCEPT=<N> (BLOCKER=<b1>, MAJOR=<m1>), DEFER=<N>, REJECT=<N>, SPEC_GAP=<N>`
- 1-line bullet per `ACCEPT` item (title + affected file) so the Main Agent can present the concise decision table to the lead without loading raw AI Studio prose into its own context.

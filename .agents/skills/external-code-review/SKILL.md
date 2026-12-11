---
name: external-code-review
description: Run optional Gate 3.5 external review via AI Studio (with local fallback or skip
  override) before Gate 4. Selects per-stage lenses, tracks AI Studio thread resets, builds GitHub
  handover prompts, and dispatches a read-only Review-Triage Sub-Agent.
whenToUse: When a stage clears Gates 1–3 (Pre-4A Pause) or when the lead asks for an AI Studio
  review, external code review, handover prompt, or review triage. Not for git/PR mechanics (see
  git-workflow) or authoring skills (see create-skill).
---

# External code review — stage-scoped AI Studio gate

## What this skill does

Runs optional **Gate 3.5** inside the Pre-4A Pause (after Gates 1–3 pass, before Gate 4A starts) so an independent reviewer in Google AI Studio can inspect the pushed GitHub state across targeted lenses (`code-concurrency`, `security-threat-model`, `test-gap-spec-drift`, `cold-reader-docs`, `phase-gate-holistic`), while a dedicated read-only **Review-Triage Sub-Agent** filters raw findings into verified `ACCEPT` / `DEFER` / `REJECT` verdicts — keeping the Main Agent free from nitpicking and providing clean `fallback` / `skip` overrides whenever AI Studio hits rate or context limits.

This skill does **not**:
- execute `git` or `gh` write commands directly (use the Version-Control Sub-Agent per `docs/git_workflow.md` / `git-workflow`);
- edit tracked source, config, test, or documentation files (accepted fixes run as normal Task Sub-Agents through Gates 1–3);
- replace Gate 4A/4B user testing (`docs/testing_spec.md` §9);
- author or publish global skills (see `create-skill`).

## Operating principles

1. **Main Agent never triages findings.** All raw AI Studio output goes straight to `tmp/handoff/gate3_5_stage_<phase>_<stage>_raw.md` and is verified exclusively by a read-only Review-Triage Sub-Agent.
2. **Stage-aware lenses, never generic dumps.** Every stage selects only the lenses that match its risk surface (protected core, security, contract drift, cold-reader docs, or holistic phase gate).
3. **Fresh AI Studio thread per stage.** Always instruct the lead explicitly whether to open a **NEW AI Studio thread** (default for every new stage or holistic phase pass) or **REUSE** the active stage's thread (only for a quick post-fix re-check within the same stage).
4. **Pushed `dev` is the source of truth.** Never generate an AI Studio handover prompt from unpushed local commits; ensure `dev` is pushed via the Version-Control Sub-Agent first and pin `<base_sha>..<head_sha>`.
5. **Graceful 3-way override.** Every Gate 3.5 pause offers `ai-studio`, `fallback` (read-only Local Review Sub-Agent with the identical rubric), and `skip` (logged with reason in `docs/worklog.md`) so AI Studio rate limits never block execution.
6. **Evidence over authority.** Every `ACCEPT`, `DEFER`, and `REJECT` verdict must cite concrete `file:line` code or accepted Doc 1–4 sections; accepted architecture decisions are never re-litigated.

## Parameters

| Parameter | Resolution | Notes |
|---|---|---|
| Stage identifier | `Stage <phase.stage>` from `docs/project_plan.md` | Drives stage matrix & handoff filenames |
| Repository & branch | `justyourcasualbotbot/scope-lab` · branch `dev` | Must be pushed before emitting AI Studio prompt |
| Commit range | `<base_sha>..<head_sha>` | Stage start SHA to stage tip SHA on `dev` |
| Raw AI Studio dump | `tmp/handoff/gate3_5_stage_<phase>_<stage>_raw.md` | Gitignored; written verbatim from lead paste |
| Verified triage report | `tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md` | Gitignored; written by Review-Triage / Local-Review Sub-Agent |
| Override modes | `ai-studio` · `fallback` · `skip` | Lead selects at Pre-4A Pause |

## Workflow

Work phases in order. Load each phase's reference when that phase starts.

### Phase 0 — Stage, lens & thread decision

Load [references/stage-matrix.md](references/stage-matrix.md). Match the completed `Stage <phase.stage>` against the matrix to determine:
- recommendation (`recommended` vs. `skip-by-default`),
- active lenses (`code-concurrency`, `security-threat-model`, `test-gap-spec-drift`, `cold-reader-docs`, `phase-gate-holistic`),
- thread directive (`OPEN A NEW AI STUDIO THREAD` vs. `REUSE STAGE <phase.stage> AI STUDIO THREAD` for a post-fix re-check).

### Phase 1 — Mode selection & pre-push sync

Present the Gate 3.5 recommendation, active lenses, and thread directive inside the Pre-4A Pause alongside the Gates 1–3 summary and Hardware Pre-Flight declaration. Wait for the lead to pick:
- **`ai-studio`** → dispatch the Version-Control Sub-Agent to confirm `dev` is pushed and obtain `<base_sha>..<head_sha>` + changed file list, then run Phase 2.
- **`fallback`** (AI Studio rate limit / unavailable) → skip Phase 2 and run Phase 3 in `local_fallback_review` mode.
- **`skip`** → record `Gate 3.5: Skipped (<reason>)` in `docs/worklog.md` and proceed straight to Gate 4A.

### Phase 2 — Handover prompt generation (`ai-studio` mode)

Load [references/handover-template.md](references/handover-template.md). Render a self-contained copy-paste handover prompt for the lead, opening with an unmistakable **AI Studio Thread Instruction** banner (`NEW thread` vs. `REUSE thread`), naming the repo, `dev` branch, `<base_sha>..<head_sha>`, changed files, active lenses, strict output schema (`BLOCKER`/`MAJOR`/`MINOR`/`QUESTION`), and explicit anti-nitpick guardrails. Stop and wait for the lead to paste back AI Studio's response (or reply `fallback` / `skip` if AI Studio hits limits mid-run).

### Phase 3 — Dedicated Review-Triage or Local-Fallback Sub-Agent

Load [references/triage-rubric.md](references/triage-rubric.md).
- In **`ai-studio` mode**: write the lead's pasted response verbatim to `tmp/handoff/gate3_5_stage_<phase>_<stage>_raw.md` without analyzing it in the Main Agent context, then dispatch a read-only **Review-Triage Sub-Agent** (`Mode: triage_ai_studio`).
- In **`fallback` mode**: dispatch a read-only **Local Review Sub-Agent** (`Mode: local_fallback_review`) over `<base_sha>..<head_sha>` with the same active lenses.

The sub-agent writes `tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md` and returns ONLY the `ACCEPT` / `DEFER` / `REJECT` counts and handoff path.

### Phase 4 — Lead sign-off & fix routing

Present the concise triage summary table to the lead.
- **`ACCEPT` (`BLOCKER`/`MAJOR`):** Dispatch targeted Task Sub-Agent fix(es) through Gates 1–3 (and commit/push via Version-Control Sub-Agent). If a fix was non-trivial, offer a quick same-thread AI Studio re-check (`REUSE Stage <phase.stage> thread`) or proceed directly to Gate 4A.
- **`DEFER`:** Optionally have Version-Control Sub-Agent file GitHub issue(s) for later stages.
- **`REJECT`:** No action (evidence preserved in triage handoff).
- Append a concise Gate 3.5 closure line to `docs/worklog.md` and proceed to Gate 4A.

## Guardrails

- Never review or argue line-by-line findings in the Main Agent — always dispatch the Review-Triage Sub-Agent.
- Never emit an AI Studio handover prompt before `dev` is pushed to GitHub.
- Never omit the explicit `OPEN A NEW AI STUDIO THREAD` vs. `REUSE` instruction to the lead.
- Never accept an external finding without `file:line` verification against the real working tree.
- Never re-litigate accepted Doc 1–4 architectural decisions or style rules enforced by `clang-format`/Biome.
- Never let an AI Studio rate limit stall a stage — always honor `fallback` or `skip`.
- Never allow the Review-Triage or Local-Review Sub-Agent to edit tracked files or run `git`/`gh` writes.

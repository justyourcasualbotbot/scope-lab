# scope-lab — Agent Workflow

**Document:** Doc 6 (`docs/agent_workflow.md`)
**Status:** Accepted (2026-12-11)
**Date:** 2026-12-11
**Project / Repository:** `scope-lab` (`justyourcasualbotbot/scope-lab`)
**Governing Inputs:**
- Doc 1: `docs/base_tech_spec.md` (§9–§11), `docs/system_architecture_spec.md` (§15, §16.4, §16.8, §16.10, §17.3)
- Doc 2: `docs/project_understanding.md` (Accepted), `docs/services.md`
- Doc 3: `docs/testing_spec.md` (Accepted)
- Doc 4: `docs/git_workflow.md` (Accepted)
- Doc 5: `docs/project_plan.md` (Accepted)

---

## 1. Roles & Strict Boundaries

Five non-overlapping roles coordinate all execution on `scope-lab`:

| Role | Owns | Explicitly Forbidden |
|---|---|---|
| **Main Agent** *(Planner / Coordinator / Scheduler)* | Reading specs & accepted docs (`docs/system_architecture_spec.md -> docs/project_understanding.md -> docs/project_plan.md -> docs/testing_spec.md`); scheduling tasks via `Depends on`; dispatching self-contained briefs; checking Gates 1–2 pass/fail summaries; running/coordinating Gate 3; enforcing the **Pre-4A Token, Gate 3.5 & Hardware-Setup Pause** before every Gate 4A; editing `docs/project_plan.md` & `docs/worklog.md`; dispatching the Version-Control, Review-Triage, and Gate-4 Testing sub-agents. | Never writes project source code directly; never silently patches a sub-agent's output when a spec/brief gap exists (fixes the brief/spec and re-dispatches); never runs `git`/`gh` write commands once coding starts; never performs line-by-line code review or nitpick triage itself (delegates to Gate 3.5 Review-Triage / Local-Review Sub-Agent); never launches Gate 4A before lead go-ahead (and physical bench confirmation on hardware stages). |
| **Task Sub-Agent** *(Code / Asset / Doc Executor)* | Executing a single Task ID strictly within its `Files touched` list; reading the Stage Brief (mandatory first), Task Brief, and named `tmp/handoff/<dep-task-id>.md` + dependency `docs/worklog.md` entries; running Gates 1–2 self-verification via canonical `scripts/`; writing `tmp/handoff/<task-id>.md`; appending one `---`-separated entry to `docs/worklog.md`; returning only status + handoff filename. | Never reads specs or full conversation history; never modifies files outside `Files touched`; never adds dependencies bypassing `deps.json` / `ui/package.json`; never runs `git` or `gh`; never starts adjacent tasks "while at it"; never runs Gate 3 or Gate 4; never bypasses protected-core (`CODEOWNERS`) layer rules. |
| **Version-Control Sub-Agent** *(Single History Writer)* | All `git` and `gh` write operations (`docs/git_workflow.md` §8): verifying `git status --porcelain` matches `Files touched` exactly, flagging `CODEOWNERS` protected-core touches in PRs, staging explicitly, committing `<Task-ID>: <subject>`, pushing `dev` before Gate 3.5 AI Studio reviews, branching/merging into `dev`, opening phase PRs (`dev -> main`), creating annotated `phase/<N>` and SemVer tags after Gate 4B sign-off, filing/closing `[Gate 4]` issues. | Never edits code, test, config, or doc files; never commits dirty trees outside `Files touched`; never stages secrets, `build/`, `tmp/`, or `var/captures/`; never runs `gh repo create` or force-pushes; never merges into `main` without lead authorization. |
| **Review-Triage / Local-Review Sub-Agent** *(Gate 3.5 — Optional External Review Triage & Fallback)* | Read-only verification agent keeping the Main Agent free from code-review noise. In **`ai-studio` mode**: reads raw AI Studio output from `tmp/handoff/gate3_5_stage_<phase>_<stage>_raw.md`, verifies every finding against actual source files and accepted docs, filters hallucinations/nitpicks/out-of-spec re-litigation, writes `tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md` (`ACCEPT` / `DEFER` / `REJECT` with `file:line` evidence), and returns only summary counts + file path. In **`fallback` mode** (AI Studio rate limit / unavailable): performs the stage's lenses (`code-concurrency`, `security-threat-model`, `test-gap-spec-drift`, `cold-reader-docs`, `phase-gate-holistic`) directly using the same rubric and outputs the same triage file. | Never edits tracked source, config, test, or doc files (strictly read-only); never runs `git` or `gh` write commands; never approves re-opening accepted Doc 1–4 architectural decisions; never invokes Gate 4. |
| **Gate-4 Testing Sub-Agent** *(First-Line User-Level Verifier — Every Stage)* | Dispatched at **every stage gate** **only after** the lead clears the Pre-4A Token, Gate 3.5 & Hardware-Setup Pause following Gates 1–3. Validates real user/operator/agent experience without repeating Gate-3 CI scripts: for backend/core-only stages (Phases 0–1), acts as a **cold consumer** building a throwaway demo under gitignored `tmp/sandbox/stage_<phase>_<stage>/` and writing a Cold-Consumer Audit; for CLI/UI stages (Phases 2–3, 5), runs `tests/stage_<phase>_<stage>_user_test.md` against live `scoped`/`scope-cli`/UI by following `docs/user/` & `docs/agent/` verbatim; for hardware stages (Phase 4 & optional Phase 5 live HW), first verifies `"5444DMSO"` + `profile_matched: true`, runs `[Gate 4A -> 4B]` checks, and stops/escalates immediately on missing/busy USB or unexpected signals. | Never modifies tracked project source, config, manifest, or doc files to "fix as it tests" (throwaway sandbox files allowed strictly inside gitignored `tmp/sandbox/stage_<phase>_<stage>/`); never runs `git`/`gh` write commands; never executes `[Human / Gate 4B]` physical bench steps; never self-approves Gate 4B closure; never launches before lead go-ahead (+ hardware setup confirmation on hardware stages). |

---

## 2. Standard Execution Cycle (Task → Stage → Phase)

1. **Dispatch:** Main agent selects the next ready Task ID(s) from `docs/project_plan.md` whose `Depends on` tasks have closed. Parallel dispatch is permitted **only** when `Files touched` lists are provably disjoint.
2. **Self-Contained Prompting:** Main agent sends the Task Sub-Agent **only**:
   - The owning **Stage Brief** (verbatim system-prompt layer),
   - The **Task Brief** (verbatim instruction layer),
   - Exact filenames of dependency handoff files (`tmp/handoff/<dep-task-id>.md`) and dependency Task IDs to look up in `docs/worklog.md`.
3. **Workspace Execution & Gates 1–2:** Task Sub-Agent executes steps within `Files touched`, invokes only canonical `scripts/` commands (delegating into `$WS_ROOT/ws-workspaces/cpp23-web/run.sh` for offline presets, or host-native for `pico-release`), verifies Gates 1–2 pass, writes `tmp/handoff/<task-id>.md`, appends its `docs/worklog.md` entry, and returns a concise outcome + handoff filename.
4. **Commit:** Main agent reviews self-verify results and dispatches the **Version-Control Sub-Agent** (`docs/git_workflow.md` §8 template) with the exact `Files touched` list to commit to `dev` (or `task/<id>-<slug>`).
5. **Stage Gate — Full Gates 1–4 Closure (Every Stage):**
   - **Gate 3:** After the final task in a stage commits, main agent runs/verifies Gate 3 (`scripts/ci.sh deep` subset applicable to the stage: Clang 21 cross-check, `dev-asan`, `dev-tsan`, `scripts/bench.sh`, C++ daemon+CLI integration, Playwright Chromium + Firefox E2E across `local` & `lan`/TLS).
   - **Pre-4A Token, Gate 3.5 & Hardware-Setup Pause (Mandatory Stop):** Immediately after Gates 1–3 pass for **any stage**, the main agent **stops**, reports a concise **Gates 1–3 findings summary** to the lead, consults `.agents/skills/external-code-review/` to recommend whether **Gate 3.5** should run (`ai-studio` / `fallback` / `skip`), which review lenses apply, and **whether to open a NEW AI Studio thread or reuse the current stage's thread**, and declares **`Hardware required: None (MockDriver / offline)`** or **`Hardware required: YES`** with the complete `docs/testing_spec.md` §9.1.1 Hardware Pre-Flight Setup block.
   - **Gate 3.5 — Optional External Review & Dedicated Triage Sub-Agent:**
     - On **`ai-studio`**: Version-Control Sub-Agent pushes `dev`; Main Agent emits the copy-paste AI Studio handover prompt (naming branch `dev`, commit range, lenses, and strict severity schema). When the lead pastes AI Studio's response, Main Agent writes it to `tmp/handoff/gate3_5_stage_<phase>_<stage>_raw.md` and dispatches the read-only **Review-Triage Sub-Agent** (Main Agent stays free from nitpicking) to produce `tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md` (`ACCEPT` / `DEFER` / `REJECT`). Lead approves accepted fixes → targeted Task Sub-Agent fixes through Gates 1–3 (and optionally re-checks in the same AI Studio thread).
     - On **`fallback`** (AI Studio rate limit / unavailable override): Main Agent dispatches the read-only **Local Review Sub-Agent** using the exact same lenses and triage output format.
     - On **`skip`**: Main Agent logs `Gate 3.5: Skipped (<reason>)` in `docs/worklog.md` and moves to Gate 4A.
   - **Gate 4A (Sub-Agent First Pass):** On lead go-ahead (confirming token readiness, Gate 3.5 closure/skip, and physical bench readiness on hardware stages), main agent dispatches the **Gate-4 Testing Sub-Agent** to execute `tests/stage_<phase>_<stage>_user_test.md` end-to-end. Any failure becomes a `[Gate 4]` GitHub issue (via Version-Control Sub-Agent), is fixed via a targeted task through Gates 1–3, and is re-verified before proceeding.
   - **Gate 4B (Lead Verification & Stage Closure):** Once Gate 4A passes cleanly, main agent hands the Gate-4A report (plus runnable sandbox/app commands) and `tests/stage_<phase>_<stage>_user_test.md` to the **lead** for final hands-on verification (including all `[Human / Gate 4B]` physical bench items). The stage closes in `docs/worklog.md` (and the next stage may begin) only on explicit lead sign-off.
6. **Phase Gate Closure (Final Stage of a Phase):** Closing Gate 4B on a phase's final stage also closes the Phase Gate: the Version-Control Sub-Agent opens the phase PR (`dev -> main`), highlights any `CODEOWNERS` protected-core changes, and after lead merge creates annotated tag `phase/<N>` (plus SemVer release tag where scheduled) and closes the phase entry in `docs/worklog.md`.

---

## 3. Escalation & Timeout Rules

### 3.1 Mandatory Escalation Paths
A sub-agent must **stop, log the blocker in `docs/worklog.md`, and escalate to the main agent** (never improvising silently) whenever any of the following occur:
- **Scope / File-Surface Expansion:** Completing the task requires editing a file outside `Files touched` or altering a contract consumed by another task.
- **Brief Defect / Contradiction:** A step contradicts an inlined contract, references a missing symbol/path, or cannot compile as written → main agent fixes the brief/spec and re-dispatches.
- **Unlisted Dependency:** A capability requires a library not pinned in `deps.json` or `ui/package.json` → main agent evaluates via the library decision tree (including `$WS_ROOT` + `gh repo list ws-base-libs` check) and issues a dedicated manifest commit.
- **Dirty Tree Anomaly:** Version-Control Sub-Agent detects modified/untracked non-ignored files outside `Files touched` → halts commit immediately and escalates.
- **Hardware Anomaly (Phase 4–5):** Gate-4A Testing Sub-Agent sees missing USB (`DeviceNotFound`), `DeviceBusy`, `profile_matched: false` on a 5444D MSO, or unexpected floating/clipped signals → stops immediately and escalates to main agent/lead without blind retries.
- **Lead-Only Gate:** Creating any GitHub repository/org (`scope-lab`, `ws-base-libs/*`), rotating fine-grained PATs, merging into `main`, or signing off Gate 4B → main agent hands the exact request block to the lead.

### 3.2 Test Timeout Triage Rule
Whenever any automated test or E2E spec hits a timeout:
1. Diagnose **hang/deadlock/regression vs. legitimate workload** under the active preset (`dev-asan`/`dev-tsan` overhead, cold Playwright browser launch, or large fixture decimation).
2. Verify whether the configured timer is realistic for that specific test and preset.
3. Fix hangs/slowdowns first; if the work is genuinely heavier and deterministic, escalate to set an **explicit, documented per-test or per-preset timeout override** rather than blindly raising global timeouts or masking flakes with retries.

---

## 4. Standardized Dispatch Prompt Templates

### 4.1 Task Sub-Agent Prompt Template
```text
Role: Task Sub-Agent (scope-lab) — Task <Task-ID>

Mandatory operating rules:
- Read the Stage Brief below first (it is your governing contract), then the Task Brief.
- Read ONLY the listed dependency handoff files and dependency entries in docs/worklog.md.
- Edit ONLY files listed in Files touched. Escalate immediately if anything outside Files touched or a missing dependency is needed.
- Run commands ONLY via canonical scripts/ wrappers (delegating into $WS_ROOT/ws-workspaces/cpp23-web/run.sh for offline presets; host-native for pico-release).
- Never pollute ~/.portmap/registry.json (always use mktemp -d PORTMAP_HOME in tests) and never commit secrets or host absolute paths.
- Never run git or gh commands.
- Run Gates 1–2 self-verification (applying Timeout Triage if any test times out), write tmp/handoff/<Task-ID>.md, append one --- entry to docs/worklog.md, and return ONLY your self-verify outcome and handoff filename.

Dependency handoff files to read:
- tmp/handoff/<dep-id>.md  (or "None")

=== STAGE BRIEF ===
<Verbatim Stage Brief from docs/project_plan.md>

=== TASK BRIEF ===
<Verbatim Task Brief from docs/project_plan.md>
```

### 4.2 Gate-4 Testing Sub-Agent Prompt Template *(Every Stage — Dispatched Only After Pre-4A Lead Go-Ahead)*
```text
Role: Gate-4 Testing Sub-Agent (scope-lab) — Stage <phase.stage>
Mode: <Cold-Consumer Sandbox | Live Software & UI | Host-Native Hardware HIL>

Objective:
Validate real user/operator/agent experience for Stage <phase.stage> as Gate 4A (first-line verification before lead handoff) without merely repeating Gate-3 CI scripts:
- Cold-Consumer Sandbox mode (Phases 0–1): using ONLY the public headers/contracts and docs/user/ + docs/agent/ guides named below (NEVER reading internal source, planning docs, or tests), build a throwaway demo strictly inside gitignored tmp/sandbox/stage_<phase>_<stage>/ and record a candid Cold-Consumer Audit of docs, API ergonomics, and error clarity.
- Live Software & UI mode (Phases 2–3, 5): execute tests/stage_<phase>_<stage>_user_test.md end-to-end against live scoped/scope-cli/UI by following docs/user/ and docs/agent/ guides verbatim across Functionality, Light/Dark Visuals, Security (local + lan HTTPS/Bearer/ws-ticket), and Performance budgets.
- Host-Native Hardware HIL mode (Phase 4 & optional Phase 5 HW): lead has confirmed physical bench setup per docs/testing_spec.md §9.1.1. First verify /api/v1/capabilities reports "5444DMSO" and profile_matched: true; immediately stop and escalate if USB is missing/busy or signals are unexpected/clipped. Execute all [Gate 4A -> 4B] checklist items; leave [Human / Gate 4B] physical actions clearly marked for the lead.

Rules:
- Never modify any tracked project source, config, manifest, or doc file, and never run git/gh write commands.
- Any throwaway sandbox files live strictly inside gitignored tmp/sandbox/stage_<phase>_<stage>/.
- Never pollute ~/.portmap/registry.json (use isolated temp PORTMAP_HOME for automated portmap checks).
- Record every check PASS/FAIL with concrete measurements, evidence paths under tmp/handoff/gate4_stage_<phase>_<stage>/, and exact reproduction steps for any failure.

Output:
Write tmp/handoff/gate4_stage_<phase>_<stage>.md (including copy-pasteable commands for Gate 4B) and return a concise summary of PASS/FAIL counts, doc/ergonomic audit findings, measured budgets, and any blockers.
```

### 4.3 Review-Triage / Local-Review Sub-Agent Prompt Template *(Gate 3.5 — Keeps Main Agent Free From Review Noise)*
```text
Role: Review-Triage / Local-Review Sub-Agent (scope-lab) — Stage <phase.stage>
Mode: <triage_ai_studio | local_fallback_review>
Active Lenses: <code-concurrency | security-threat-model | test-gap-spec-drift | cold-reader-docs | phase-gate-holistic>

Objective:
- If Mode = triage_ai_studio: read raw external review findings from tmp/handoff/gate3_5_stage_<phase>_<stage>_raw.md. Independently inspect EVERY cited file:line and accepted doc (docs/project_understanding.md, docs/testing_spec.md, docs/api_projection.md) to verify each claim. Classify every finding strictly as:
  - ACCEPT (fix before Gate 4): real BLOCKER/MAJOR bug, UB, race, security flaw, spec/contract violation, or missing mandatory test/doc.
  - DEFER (log GitHub issue / later stage): valid minor improvement or non-blocking polish outside current stage scope.
  - REJECT (false positive / out of spec): hallucinated symbol/line, formatting nitpick covered by clang-format/Biome, or re-litigation of an accepted Doc 1–4 decision (cite exact file:line or doc section).
- If Mode = local_fallback_review: inspect the stage diff (<base_sha>..<head_sha> on dev) across the Active Lenses above and produce findings directly in the same ACCEPT / DEFER / REJECT triage format.

Rules:
- Strictly read-only: NEVER modify tracked source, config, test, or doc files, and NEVER run git/gh write commands.
- Ground every verdict in actual file:line evidence — never accept an external reviewer's claim on faith.

Output:
Write tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md (ordered ACCEPT -> DEFER -> REJECT with exact file:line, severity, evidence, and proposed targeted fix scope for ACCEPT items) and return ONLY the concise counts (ACCEPT / DEFER / REJECT) and handoff filename to the Main Agent.
```

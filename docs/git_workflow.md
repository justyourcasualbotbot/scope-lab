# scope-lab — Git & GitHub Workflow

**Document:** Doc 4 (`docs/git_workflow.md`)
**Status:** Accepted (2026-12-11)
**Date:** 2026-12-11
**Project / Repository:** `scope-lab` (`justyourcasualbotbot/scope-lab`)
**Governing Inputs:**
- Doc 1: `docs/base_tech_spec.md` (§3, §10), `docs/system_architecture_spec.md` (§13, §14, §17)
- Doc 2: `docs/project_understanding.md` (Accepted), `docs/services.md`
- Doc 3: `docs/testing_spec.md` (Accepted)

---

## 1. Repository Topology & Credentials

- **App Repository:** `justyourcasualbotbot/scope-lab` — repository root is the project root directly (no wrapper directory).
- **Base Libraries (`ws-base-libs` org):** Reused libraries (`ws-error-cpp23` `v0.2.0`, `ws-config-cpp23` `v0.2.0`, `ws-bus-cpp23` `v0.2.0`, `ws-error-typescript` `v0.1.0`) live in dedicated repositories under `ws-base-libs`, tagged and consumed strictly via `deps.json` pins linked from `$WS_ROOT/ws-libs/`. Any future extraction of the 5 internal universal candidates requires explicit lead sign-off and a fresh `$WS_ROOT` + `gh repo list ws-base-libs` check first.
- **Workspace Container (`ws-workspaces` org):** `$WS_ROOT/ws-workspaces/cpp23-web/` (`ws-workspaces/cpp23-web`) is reused as-is for offline builds, sanitizers, benchmarks, and UI tests.
- **Transport & Auth:**
  - `git` uses SSH (`origin -> git@github.com:justyourcasualbotbot/scope-lab.git`); credentials are never embedded in remote URLs.
  - `gh` CLI authenticates via a scoped **fine-grained PAT** with finite expiry (verified before use; never logged, echoed, stored in repo files, or committed).
  - **Repository and organisation creation is lead-only.** Agents prepare the exact repo request block and verify reachability via `git ls-remote`; agents never run `gh repo create`.

---

## 2. Branch Model & Protected-Core Review

Two long-lived branches (`main` + `dev`), plus optional short-lived task branches for parallel tasks or larger refactors:

| Branch | Role | Who Writes | Merge / Landing Rule |
|---|---|---|---|
| **`main`** | Stable, phase-gated live version | Merges from `dev` only (via PR) | Merges **only at closed Phase Gates** after Gates 1–3, Gate 4A (sub-agent pass), and Gate 4B (lead sign-off) all pass. Tagged `phase/<N>` immediately upon merge. |
| **`dev`** | Active buildable integration branch | Version-control sub-agent (serial) | Receives one commit per completed task after **Gates 1–2** pass (always buildable). Stage gates close on `dev` after **Gate 3 + Gate 4A/4B** pass. |
| **`task/<id>-<slug>`** *(optional)* | Short-lived isolation for parallel or multi-step work | Version-control sub-agent | Branched from `dev`; merged cleanly back to `dev` once Gates 1–2 pass, then deleted. |

**Protected-Core (`CODEOWNERS`) Rule:**
- `CODEOWNERS` protects `include/system/systems/hardware/`, `src/systems/hardware/`, `src/details/systems/hardware/`, `include/system/systems/acquisition/`, `src/systems/acquisition/`, and `src/details/systems/acquisition/`.
- Any PR or stage touching protected-core paths calls them out explicitly in the PR description for lead review.

**Immutable History Rules:**
- Never rewrite published history; never force-push `main` or `dev`.
- Mistakes in published history are corrected with forward commits (`git revert`).
- Every commit landing on `dev` or `main` must leave the branch buildable with Gates 1–2 green.

---

## 3. Commit Discipline & Message Format

- **One logical unit per commit (minimum one commit per Task ID):** Never combine two tasks' `Files-touched` surfaces in a single commit.
- **Deliberate staging:** Stage only explicit paths from the task's `Files-touched` list and inspect `git diff --cached` before every `git commit`.
- **Manifest-only pin commits:** Third-party and `ws-base-libs` version pins change **only** in dedicated `deps.json` / `ui/pnpm-lock.yaml` commits — never mixed with feature code.
- **Same-change contract rules:**
  - API wire changes update `schemas/*.schema.json`, `docs/api_projection.md`, and generated `ui/src/types/generated/` (plus error-display map) in the same commit/task.
  - Error-code additions update both `<name>_types.h` and `docs/project_understanding.md` §5 in the same change.
  - Every plugin stage delivers both `docs/user/plugins/<plugin>.md` and `docs/agent/plugins/<plugin>.md`.
- **Subject format (`<= 72` chars, imperative mood, no trailing period):**
  - *Plan tasks:* `<Task-ID>: <imperative summary>`
    - Example: `1.2.1: implement 64-byte aligned SlabPool arena`
  - *Docs / Planning / Manifest / CI:* `<scope>: <imperative summary>`
    - Examples: `docs: accept git_workflow.md`, `deps: pin ws-bus-cpp23 v0.2.0`
- **Optional body:** Wrapped at 72 chars; explains non-obvious trade-offs, protected-core touches, generated-file triggers, or issue links (`Closes #<N>`).

---

## 4. `.gitignore` Baseline

Committed before the first source file so build outputs, runtime captures, and secrets never enter history:
- `build/` (all CMake presets)
- `third_party/` (materialized `deps.json` fetch cache)
- `tmp/` (`tmp/scratchpad/`, `tmp/handoff/`, `tmp/sandbox/`, `tmp/test_captures/`)
- `var/captures/` (default runtime `data_dir` — note: committed golden fixtures live strictly under `tests/fixtures/`)
- `ui/dist/`, `ui/node_modules/`, `ui/playwright-report/`, `ui/test-results/`
- Local TLS certificates/keys (`*.pem`, `*.key`, `*.crt`), `.env*`, local sockets (`*.sock`), `*.log`, and OS/IDE scratch files
- **Secrets rule:** Never commit `SCOPED_API_TOKEN`, `SCOPED_TOKEN`, PATs, private keys, or credentials anywhere — including tests, fixtures, or docs.

---

## 5. Tags & Releases

- **Phase Gate Tags:** Annotated tags created by the version-control sub-agent on `main` immediately after a Phase Gate closes (Gate 4B signed off): `phase/0`, `phase/1`, `phase/2`, `phase/3`, `phase/4`, `phase/5`.
  - Command pattern: `git tag -a phase/<N> -m "Phase <N>: <milestone summary>"`
- **Version Releases — on hold (lead decision, `2026-12-26`):** The project is public but still being built, and a release or version tag would suggest that it is usable. Create neither until the lead asks for it; closed phases get only their `phase/<N>` tag. Planned versions, as annotated SemVer tags with GitHub release notes generated from closed phase tasks and Gate-4 checklists:
  - `v0.1.0` — Phase 2 closed (offline `scoped` + `scope-cli` + remote SSH/transport seams + skills)
  - `v0.2.0` — Phase 3 closed (Browser UI MVP + `lan` HTTPS/Bearer/`ws-ticket` verification)
  - `v0.3.0` — Phase 4 closed (`PicoDriver` + PicoScope 5444D MSO HIL verified)
  - `v1.0.0` — Phase 5 closed (Tier 1.5 SPI/UART/CAN/`diff_channel` pack + UI protocol overlays)

---

## 6. Issue Workflow (Gate-4 Failures & Defects)

- Every defect surfaced during **Gate 4A (sub-agent pass)** that cannot be fixed within the active task cycle, and every failure during **Gate 4B (lead verification / Phase 4 HIL)**, is recorded as a GitHub Issue so findings remain durable and searchable.
- **Required Issue Fields:**
  - **Title:** `[Gate 4] <Phase/Stage/Task ID>: <concise failure summary>`
  - **Body:** affected Phase/Stage/Task IDs, checklist reference (`tests/stage_<phase>_<stage>_user_test.md` or `tests/hil/phase4_hil_test.md`), canonical reproduction steps, expected vs. actual behavior, and relevant logs/metrics.
  - **Labels:** `gate-4` (or `bug`) plus surface label (`core`, `hardware`, `acquisition`, `analysis`, `transport`, `cli`, `ui`, `security`, `docs`, `hil`, `perf`).
- **Closure Rule:** An issue closes only after the fix lands with Gates 1–3 green **and** the failed Gate-4 checklist item is re-run and confirmed passing.

---

## 7. `gh` & Git Authority Matrix

| Operation | Version-Control Sub-Agent | Lead Only |
|---|:---:|:---:|
| `git status`, `diff`, `log`, `add` *(explicit paths)*, `commit` | Yes *(on main agent instruction)* | Yes |
| `git checkout -b task/...`, merge `task/... -> dev`, `git push origin dev` | Yes *(after Gates 1–2 pass)* | Yes |
| `git tag -a phase/<N>` & push tag | Yes *(only after Gate 4B lead sign-off)* | Yes |
| `gh pr create` (`dev -> main` at Phase Gate), `gh pr view/checks` | Yes | Yes |
| `gh issue create/comment/close` *(Gate-4 findings & fixes)* | Yes | Yes |
| `gh pr merge` into `main` | No *(unless explicitly authorized per PR)* | **Lead** |
| Create GitHub repos or orgs (`scope-lab`, `ws-base-libs/*`) | **Forbidden** | **Lead** |
| Create/rotate fine-grained PATs, branch protection, force-push | **Forbidden** | **Lead** |

---

## 8. Version-Control Sub-Agent Contract & Invocation Template

Per `docs/system_architecture_spec.md` §17.3, **one dedicated version-control sub-agent owns all `git` and `gh` write operations** once coding starts. Code-writing sub-agents never run `git` or `gh` commands; they edit files, pass Gates 1–2, write their handoff file, and stop.

**Strict Guardrails for the Version-Control Sub-Agent:**
- Never edit source, config, test, or doc files — only stage, commit, branch, merge, tag, push, or run authorized `gh` commands.
- Before staging, compare `git status --porcelain` against the main agent's supplied `Files-touched` list. If **any** modified or untracked non-ignored file lies outside `Files-touched`, **stop immediately without committing** and report the anomaly to the main agent as a scope escalation.
- Never commit when Gates 1–2 are not confirmed passing.
- Verify no secrets, tokens, private keys, `build/`, `tmp/`, or `var/captures/` artifacts are staged.
- Return only factual results: commit SHA, branch, tag name, PR URL, or issue number (or anomaly report).

### Standard Invocation Prompt Template *(Main Agent → Version-Control Sub-Agent)*

```text
Role: Version-Control Sub-Agent (scope-lab)
Action: <commit_task | close_stage_gate | open_phase_pr | tag_phase_gate | file_gate4_issue>

Context:
- Branch: <dev | task/<id>-<slug> | main>
- Task / Stage / Phase ID: <e.g., 1.2.1>
- Goal summary: <1-line imperative description>
- Gate status: <Gate 1 PASS, Gate 2 PASS [, Gate 3 PASS, Gate 4A PASS, Gate 4B SIGNED OFF]>
- Protected-core (`CODEOWNERS`) touched: <yes (paths) | no>
- Expected Files-touched (exact relative paths):
  - <path/to/file1>
  - <path/to/file2>

Required operations:
1. Verify `git status --porcelain` matches ONLY the Expected Files-touched list above (halt and escalate on any unexpected dirty file).
2. Stage the listed files explicitly and review `git diff --cached` (confirm no secrets, tokens, build/, tmp/, or var/captures/ artifacts).
3. Commit with message: `<Task-ID>: <imperative subject>` (+ optional body if provided).
4. <Push branch / create PR / create annotated tag phase/<N> / file or close GitHub issue #N>.

Return: commit SHA, branch/push status, and any tag/PR/issue URL or anomaly.
```

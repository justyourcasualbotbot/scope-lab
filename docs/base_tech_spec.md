# base_tech_spec.md — Base Specification (Language-Agnostic)

This document holds the **shared ideas** — the rules, processes, and principles every tech spec in this family carries regardless of language, toolchain, or stack. It is written once and reused. The family has three layers, assembled in this order: this **base** (every set), one **language spec** per language the project is written in, and the **architecture specs** the project matches (with their companions). A project written in several languages carries several language specs — one per language, never bundled.

**How the layers relate.** This base states the shared rules. A language spec realizes them in one language — standards, toolchain, physical layouts, naming, build mechanics — and never restates them. An architecture spec shapes the system those rules govern and binds to the language specs its project uses. Where a spec states a rule, it is implementing a rule stated here; where this document is silent, the layer above decides; where the layers appear to conflict, this document's rule stands until the lead deliberately amends it (§14 records amendments). A spec that needs to deviate says so explicitly and records why.

**What this document is not.** It is not a template to fill in, and it contains no language mechanics — no include trees, no build commands, no type-system vocabulary. Those are the language spec's job. The altitude here is: what the system is shaped like, how the work is organised, and how decisions get made and recorded.

## 1. The Document Set

Every project builds from a numbered doc set under `docs/`, relative to the project root (§3). Creation is ordered and layered: first **doc 1 — the spec set** — is assembled from the library (base → language(s) → architecture), then **the rest**, docs 2–7; each doc is created, accepted, and left behind before the next begins:

| # | Document | Scope | Created |
|---|---|---|---|
| 1a | base_tech_spec.md (this doc) | Language-agnostic shared ideas — the foundation every set contains | Once, reused; mandated in every set |
| 1b | language spec(s) | One per language the project is written in: that language's realization of this base (standards, toolchain, physical layout, naming, build mechanics). A multi-language project carries several | Once per language, reused; created with the lead where the library lacks one |
| 1c | architecture specs + companions | The universal architecture documents the project matches (e.g. `system_architecture_spec.md`, `embedded_system_spec.md`, `web_ui_tech_spec.md`, `hardware_tech_spec.md`) — layers, contracts, deployment, or hardware design/safety, matched to the project's surfaces and concerns | Once, reused |
| 2 | project_understanding.md | Project idea, systems and contracts, per-system decisions, accepted stack, catalogs | Per project |
| 3 | testing_spec.md | When, how, what to verify; CI gates | Per project |
| 4 | git_workflow.md | Project's git/GitHub conventions | Per project |
| 5 | project_plan.md | Phased plan — Phase → Stage → Task with self-contained briefs | Per project |
| 6 | agent_workflow.md | Agent operating rules (only when agents are used) | Per project, optional |
| 7 | worklog.md | Append-only execution log, one entry per Task ID | Per project |

The spec set is **assembled, not authored from scratch**: the base is included by definition, each language spec follows from the project's languages (one per language, decided per language), and each architecture spec is matched with evidence against the project's surfaces and concerns. A project with custom hardware also carries `hardware_tech_spec.md` (language-unbound, sitting directly on this base; its artifacts live under `hardware/`). The assembly leaves a **selection record** — which specs, why, what was rejected, what was created — that seeds doc 2. (A concrete project's doc map enumerates the spec-set files individually; the 1a–1c rows above are the family view.)

Optional artefacts (audit records, research notes, the spec-selection record) may join `docs/` outside the numbered set; they are referenced by name and never become inputs to the creation loop. User-facing documentation is a **deliverable**, not a planning artefact: it explains how to use the product, never how to build or test it, and is exercised at gate 4.

## 2. The Creation Process

**Assembling the spec set (doc 1).** Doc 1 comes first and is assembled in layers, strictly in order: the **base** (in every set — no matching, no opt-out), the **language spec(s)** — one per language the project is written in, matched by the project's languages and created with the lead where the library has no spec for one — and the **architecture specs** the project matches, with their companions. A multi-language project assembles one language spec per language and closes the layer only when every project language has one. No per-project doc (docs 2–7) begins until the set is assembled and accepted; the selection record it leaves carries the evidence, the rejections, and any accepted stack forward.

**The creation loop (docs 2–7).** Each per-project doc runs in its own **doc cycle**: (1) a **fresh context** reads only that doc's inputs — never a previous doc's conversation; (2) **questioning rounds** (or a confirm-mode draft) are **targeted, not all-encompassing** — a questioning round that would exhaust the context is asking the wrong questions; (3) before the doc exists, the agent keeps a scratchpad with three sections — include, exclude, open questions — and writes the doc from the scratchpad plus the accepted answers; (4) the lead **accepts** the doc (and its status updates to accepted), and no doc starts before the previous one is accepted; (5) context **resets** at the end of each **doc cycle** so the next doc starts clean.

**Stack acceptance — before doc 2 is written.** The stack — the language, toolchain, and major frameworks that everything downstream leans on — is settled at the first point it is needed: normally doc 2's first round, but during doc 1's assembly whenever the language layer cannot close without it (language specs follow the languages, so an open stack leaves the set incomplete). The protocol is the same either way. The agent asks the lead which of three states holds: **a full stack in mind**, **a partial stack**, or **no stack yet**. The state sets the round: a full stack is **reviewed** — the agent checks the choice against the project's needs and states its concerns plainly, naming every conflict (choices that work against each other or against the architecture) and every weak fit with its reason; a partial stack is **completed** — options and a recommendation per open piece, plus the same review of the named ones; no stack is **proposed** — coherent stack options with trade-offs and one recommendation. In all three cases the same thing happens before the doc is written: options and a recommendation on the table, every concern stated, and a real discussion. **The lead makes the final decision** — a stack chosen against the agent's recommendation is a valid outcome — but the discussion is mandatory: the requirement is an *accepted* stack, not an *agreed* one. The accepted stack, the options it was chosen from, and any objections stated are recorded in `project_understanding.md`. When acceptance happened during doc 1's assembly, doc 2's first round **ratifies** it — re-states the decision and its recorded objections — instead of re-opening it; the lead may still revisit, which restarts the protocol.

**Self-sufficiency.** Every accepted doc carries everything needed to use it: the what and the which, never the why-we-decided — with one deliberate exception: the stack-acceptance record (options considered and objections stated) is kept in `project_understanding.md` because stack acceptance is a mandatory discussion. No later work depends on conversation history. The docs are the recovery point after context loss, and the final check: a statement that contradicts an accepted doc is context pollution and is wrong.

**The depth ladder.** Each doc stops at a fixed altitude: the spec set fixes the **universal rules** (how any project in this family is shaped, built, and worked on), the understanding fixes the **what** (systems, contracts, data and names — behavior contracts for UI/CLI), the plan pins every **cross-task decision** (data, compulsory function/type names, libs, outcomes and their routing), and the implementer writes the code — free beneath the pinned surface, never inventing anything that crosses tasks. A step that can only be stated by writing code is too fine; a step two implementers would execute in structurally different ways is too coarse.

## 3. Repository & GitHub Topology

**The project root is the app.** The root directory is named after the app, and the app's GitHub repository begins at this root: the repository carries the project's name, cloning it yields the project root directly with no wrapper directory in between, and the on-disk folder name, the repo name, and the app name are one and the same object. All paths in specs, plans, and briefs are relative to this root; absolute paths are forbidden (they break in any environment the reader did not choose).

**The working area is not the project root.** An agent's working directory or a machine's work area may serve several projects (or one class of projects); the project root is a directory inside it, named after the app. Naming the app and creating its root directory is an early act of every project — before the doc set is staged — so every path from then on resolves against the right root.

**One home per repo type.** GitHub is organised so a repository's type is visible from its location, never inferred from its contents:

- **Apps** — the lead's own GitHub account, one repository per app, named for the project.
- **Base libraries** — the `ws-base-libs` organisation, one repository per lib.
- **Sandboxes** — the `ws-sandboxes` organisation, one repository per sandbox.
- **Workspaces** — the `ws-workspaces` organisation, one repository per containerized workspace (e.g. `stm32`, `esp32`, `web-ts-vite`, `cpp23`), cloned directly into `$WS_ROOT/ws-workspaces/<workspace>/`.

The split exists for planning as much as for tidiness: when a planner looks for prior art — does this lib already exist, is there a sandbox to point at, how did an earlier app solve this — it looks in a dedicated place instead of searching the lead's repositories and guessing each repo's type. New repo types will appear as projects grow; the standing rule is one namespace per type, so type and location never drift apart.

**One local root — `$WS_ROOT`.** Where a machine does real work, every repo type materialises under one local root, `$WS_ROOT` (`~/ws/` by convention): `ws-libs/`, `ws-cache/`, `ws-sandboxes/`, `ws-workspaces/`, `ws-tools/`, `ws-docs/`. Projects, agents, and workspace containers look there first — no re-downloading a lib per project, no guessing where one lives; containers mount or sync it. The root is a local cache and consumption surface — never the authoring home and never the version source: `ws-` libs are created, tagged, and modified in the `ws-base-libs` repositories (the workshop) and consumed identically to third-party libs. Under the **one-authoritative-manifest-per-dependency** rule (§8), `$WS_ROOT/ws-cache/` holds shared machine caches for managed-ecosystem manifests, `$WS_ROOT/ws-libs/` holds `deps.json` refs materialised by `$WS_ROOT/ws-tools/sync` for unmanaged/source-linked ecosystems and cross-language assets, and in multi-language projects root `deps.json` acts as the project-level hydration index for `ws-tools/sync` without duplicating native manifest pins. A dependency is **never copied into a project's source tree** (build-time materialisation in clean CI environments lives inside the disposable build dir or synced cache, never the source tree). Pinned refs, plus major tags for breaking changes, keep older projects building unchanged. On a fresh machine, Phase 0 bootstraps `$WS_ROOT`, `ws-tools/sync`, and the GitHub organisations (`ws-base-libs`, `ws-sandboxes`, `ws-workspaces`) on first use. Specs, briefs, and commands refer to `$WS_ROOT`, never an absolute path.

**Shared documents follow the same rule.** Component documents (datasheets, reference manuals, errata sheets) live in the shared docs store under `$WS_ROOT/ws-docs/` and are **tracked by reference** from the project — a catalog or manifest line naming the file, never a copy. Only project-specific documents live in the project repository.

## 4. Core Principles

- **Systems are independent providers.** Each owns one responsibility, its own state, and a public contract. Systems know about data — they receive and produce it — never about other systems' behavior.
- **Communication is bus-mediated.** No system calls another's methods; everything flows through events (broadcast, informational) and commands (directed, actionable). The single exception is the lifecycle — initialize, start, stop — called directly before the message loop starts and after it drains.
- **The app is the customer.** The application exposes exactly one public surface; user code calls high-level operations and never reaches into system internals. Behind that surface, an implementation wires systems to the bus and orchestrates only through it.
- **Base libraries are reusable primitives.** Not project-specific, not domain-aware; consumed exactly like third-party libraries, from day one.
- **Deployment evolves per system, with no forced end stage.** Each system's target shape (in-process, separate process, remote service) is a planning decision; the code is identical across shapes and only the transport beneath its contract changes.
- **The public surface is minimal.** Each layer exposes the smallest surface consumers need; internals are hidden and physically unreachable.
- **Errors are values.** Fallible operations return a typed error value carrying a code plus optional message and source — enough to trace any failure to its origin. Exceptions never cross boundaries.

## 5. Communication Contract

- **Events** are broadcast, past-tense, informational; nobody expects a direct response. **Commands** are directed, imperative, and handled by exactly one system — the single handler for their type, or, where a command carries a target, the named system's handler. Naming is normative: past tense for events, imperative for commands.
- **Correlation.** Commands carry a correlation id; responses are events carrying the same id. Request/response is a pattern over the bus, never a second channel.
- **Bounded history.** Where order and history matter, systems keep bounded queues with a declared overflow policy; latency-sensitive consumers coalesce to a render cadence rather than processing every message.
- **Dispatch shape.** One inbound queue per system, processed serially in arrival order; publishing enqueues, never recurses; handlers return promptly and offload long work, announcing completion as an event. This shape maps 1:1 onto process and network boundaries, so systems need no rework when promoted across deployment stages.
- **Serialization by stage.** Whether a system's payloads must be serializable follows from its target deployment stage — declared at planning time, not assumed.
- **Only intra-system pipelines are declarative.** A system's internal processing graph may live in its config; the cross-system shape **emerges** from subscriptions and is never configured — a configured topology would be exactly the coupling the architecture forbids.

## 6. System Contract & App Layer

- Every system implements the same contract: synchronous lifecycle (initialize from its own config plus its user-override section, start, stop), identity, and health reporting. Lifecycle errors are universal; domain error codes are per system and live in that system's shared-types surface, in one place with their error-value alias.
- The app layer splits four ways: the **public contract** (the only surface user code may import or include), the **generated type surface re-export** (so user code names domain types without any internal surface being reachable), the **hidden implementation** (wiring at startup, bus-only orchestration after), and the **user-written entry point**.
- The split is **enforced by construction**, not convention: user code's build target simply cannot see internal module or interface surfaces. Any rule a build can enforce is enforced by the build; rules that cannot be are stated as rules and checked by tests.
- Generated artifacts are build-owned: regenerated when their sources change, dependency-wired so nothing compiles against a missing artifact, and they coexist safely with their sources (a language spec fixes the mechanics).

## 7. Configuration

- **Three tiers:** code defaults → system/developer config → user overrides. The user tier sets only fields the owning system has explicitly whitelisted.
- **Ownership is single-pointed:** the system owns its config contract — fields, types, defaults, whitelist, restart markers — and is its only enforcer. The config machinery parses, extracts, diffs, and routes; it never interprets values or decides validity.
- **Fail loud, never ignore:** a non-whitelisted or invalid value is rejected and named. Silently ignoring a setting is the cardinal sin — it convinces the user the setting took effect.
- **Hot reload is a field-level diff,** not a file re-read: changed fields are routed to their owner; a field marked restart-required escalates visibly instead of half-applying. The whitelist applies at every application, startup or hot.

## 8. Library Strategy

- **Decision tree per capability:** does it exist in our libs (workshop, manifest, `ws-base-libs` org)? → does a well-tested third-party lib exist? → does a constraint forbid it? → is it a general-purpose reusable primitive (make a base lib) or domain-specific (implement in the system)? Never reinvent what exists; never promote a one-off.
- **Lifecycle: workshop → publish → consume.** A new lib is developed in a workshop area built and tested standalone, published and tagged in its own repo (`ws-base-libs`) when complete, and consumed **only** through the ecosystem's authoritative dependency manifest — exactly like a third-party lib (as a native tagged module/package in managed ecosystems, or by pinned ref in `deps.json` in unmanaged/source-linked ones). There is no path from the workshop into the project build. Changes to existing libs stage the same way: branch, test, offer upstream (PR preferred), never copy-paste.
- **Manifest discipline (one authoritative manifest per dependency).** Every dependency has exactly one authoritative manifest with strict pinned refs — never duplicate a pin across two files:
  - *Managed-ecosystem languages* (e.g. Go `go.mod`/`go.sum`, TypeScript `package.json` + lockfile, Python `pyproject.toml` + lockfile) use their native lockfile-backed manifest as the sole authoritative manifest for all dependencies in that language (both third-party packages and `ws-*-<language>` base libs published as native tagged modules/packages), with shared machine caches rooted under `$WS_ROOT/ws-cache/`.
  - *Unmanaged / source-linked ecosystems* (e.g. C, Embedded C, C++) and *cross-language or non-registry assets* use `deps.json`, materialised into `$WS_ROOT/ws-libs/` by `$WS_ROOT/ws-tools/sync`.
  - *Project-level dependency index:* in multi-language projects, root `deps.json` also references each native language manifest path without duplicating its pins, so `ws-tools/sync` stays the single hydration entry point and phase-gate lifecycle reviews have one starting point.

  Pins change only through deliberate manifest commits; dependencies are never copied into a project's source tree; anything not declared in its authoritative manifest does not exist.
- **Naming carries the language where a capability exists in several.** A base lib's name states its language when the same capability could exist in others — `ws-<name>-<language>`, with `<language>` the language token (`embedded-c`, `embedded-cpp20`, `cpp23`, `go`, `typescript`, `python`). Full example: the Embedded C logging lib is `ws-logger-embedded-c`; its C++23 sibling is `ws-logger-cpp23`. An embedded-C lib is never mistaken for a C++, Go, TypeScript, or Python lib of the same capability.
- **Shared root & live GitHub org inventory first (two mandatory checkpoints).** Local `$WS_ROOT` (§3) is only a per-machine synced cache — it does not show repos created for other projects. Therefore the decision tree must check **both** `$WS_ROOT/{ws-libs,ws-workspaces,ws-sandboxes}` **and** the live GitHub organisations (`gh repo list ws-base-libs`, `ws-workspaces`, `ws-sandboxes`), matching by **capability and language across both `<language>`-suffixed names (`ws-<name>-<language>`) and legacy un-suffixed repos** (e.g., `ws-eventbus` vs. `ws-bus-cpp23`). Use an existing lib when it fits; extend it upstream (branch, test, PR) when it is close; create a new workshop lib only when nothing suitable exists. This inventory runs at **two mandatory checkpoints**:
  1. **Once during project planning** (before `project_understanding.md` or `project_plan.md` schedules any base-lib, workspace, or sandbox creation) — recorded as a reuse / extend / create inventory in the selection record (`docs/spec_selection.md`) and ratified in `docs/project_understanding.md`.
  2. **Before creating any base library mid-project** — whenever an agent identifies a new reusable capability after planning, it must re-run the `$WS_ROOT` + GitHub org scan, audit any existing sibling or legacy repo, present the reuse / extend / create recommendation, and obtain **explicit lead sign-off** before creating a workshop copy or requesting a new repository.
  Compatibility is mechanical, never careful: pinned refs mean a lib update cannot break a project until that project moves its pin; breaking changes are major tags and upgrades are deliberate.
- **Lifecycle reviews.** Run at every phase gate (and before any release): pin hygiene, unmerged-branch register, continued justification for each lib, workshop hygiene.
- **Bootstrap order.** Scaffold first (repo, build system, manifest, directory skeleton), then the first-needed base libs (error/values and communication primitives before the systems that speak them), then systems, then the app layer.

## 9. Planning & Decomposition

- **Phase → Stage → Task.** Phases are sequential milestones the user can run and review, closed by **phase gates**; stages are coherent deliverables; tasks are single-executor units. Cross-task work is serialised or made additive — two parallel tasks never touch the same file. A phase gate passes when every constituent task has closed gates 1–2, every constituent stage has closed its stage gate (gate 3, and gate 4 where stage-scoped), the phase's library lifecycle review has run (§8), the phase's user-facing outcome has been demonstrated to and signed off by the lead, and the closing commit is tagged.
- **Briefs are self-contained.** An executor's entire prompt is the stage brief (the shared context, stated once) followed by its task brief (the task slice). Executors never read the spec. No "see §X" pointers — if it matters, it is inlined.
- **Steps are a floor, not a script.** A step states what to do, what data moves, which names are compulsory, and how the result should behave — never how to implement it. The implementer fills in everything else to industry standards within the task's scope.
- **Files-touched surfaces are explicit and disjoint** across parallel tasks; anything outside the surface is an escalation, never a silent fix.
- **Four gates (with optional Gate 3.5 and two-stage Gate 4A/4B default):** build → unit tests → integration → (optional external review, Gate 3.5) → user test (default two-stage handshake: Gate 4A agent UX/functionality/docs pass without repeating Gate 3 suites → Gate 4B lead final sign-off; §13). The user test is the final gate and is the only one that says "done" in the user's terms.
- **Handoff files, not pushed context.** A completed task writes its execution state to disk and passes back only the filename; the reader pulls the detail. The worklog is the durable audit trail — short, factual, append-only, one entry per task.

## 10. Git & GitHub Workflow

All work lands in git; a change that exists only on disk does not exist. One commit per task minimum, referencing its Task ID so history and plan cross-reference mechanically. Long-lived branches stay buildable; published history is never rewritten; phase gates are tagged; dependency pins change only via manifest commits. Where agents participate, version control is centralised in one dedicated sub-agent — one writer to history — and a project git-workflow doc records the project-specific decisions (branch model, commit format, PR/issue policy).

## 11. Agent Workflow

The main agent plans and reviews; sub-agents execute self-contained briefs and self-verify before handoff. The main agent never writes project code — it edits the plan and the worklog. Every escalation path (scope expansion, wrong step, dirty tree, spec gap) is defined before execution starts; a spec gap is fixed in the spec and re-dispatched, never patched silently in an executor's output.

## 12. Sandbox (optional)

Where behaviour and feel must be seen rather than described, a project may adopt a sandbox: a standalone, never-a-build-dependency local app with working samples on mocked data — one sample per demonstrated feature — plus a live mode that renders the running system's observable stream. During planning, briefs point at named samples instead of approximating behaviour in prose; at user-test gates, the sample shows the intended and the live view the actual. The sandbox is developed in the workshop, published to `ws-sandboxes`, and referenced clone-and-run. *When* a project builds one is a project decision, recorded in its understanding.

## 13. Testing

Every system is testable standalone against an in-process bus, with peers simulated — no test requires a second real system. Every base lib is tested standalone with zero project dependencies before anything consumes it. Each task declares its minimum tests; tests run in CI (for target-dependent software such as firmware, CI runs the host/fake-HAL tier and on-target/HIL tests run where hardware is attached, per the owning architecture spec); time is a test dimension (timeouts on everything that can hang, and resource/timing budgets — e.g. latency, flash, RAM, stack — recorded with explicit headroom). Projects with custom hardware that stores or delivers hazardous energy also carry a hardware safety case and energising gates (`hardware_tech_spec.md`); projects controlling hazardous energy solely through unmodified off-the-shelf hardware record their hazard mitigations and fail-safe rules in `project_understanding.md`. Testing cadence is phase-scoped: the gate-4 checklist accumulates across the phase so regressions surface where they occur.

- **Default testing workflow & Doc 3 appropriateness gate.** Every project starts from the family's default testing workflow:
  1. **Timeout triage & realism:** When a test hits its timeout, diagnose hang/bug vs. legitimately tight timer before changing limits; fix hangs/regressions first and record only justified per-test overrides (never blind global bumps or silent retry masking).
  2. **Optional Gate 3.5 external review (`external-code-review` skill):** Pre-4A pause offering stage-scoped external review (`ai-studio` + dedicated read-only Review-Triage Sub-Agent, `fallback` local read-only reviewer, or `skip` logged in `worklog.md`), keeping the main agent free from line-by-line review triage.
  3. **Two-stage Gate 4A → 4B handshake (strict no Gate-3 redundancy):** Gate 4A dispatches a dedicated Testing Sub-Agent to exercise real user experience, interactive workflows, and cold-reader execution of deliverable docs (`README.md`, user, dev, and agent guides) **without re-running automated Gate 1–3 suites**; Gate 4B hands off to the lead for final hands-on verification and sign-off.
  4. **Mandatory Doc 3 appropriateness check:** During `testing_spec.md` (Doc 3) planning, the agent **must assess** whether the full default workflow (Gate 3.5, Gate 4A/4B split, cold-consumer sandbox, and deliverable doc surfaces) fits the project's scale, surfaces, and risk profile — proposing either the full default or a tailored/streamlined variant (e.g., Gate 4B-only or skip Gate 3.5 for tiny single-purpose scripts) with concrete reasoning for explicit lead sign-off or override before drafting `testing_spec.md`.

## 14. Amendments — Failure-Mode First

This document changes deliberately and rarely, with the lead's explicit permission. Every spec in this family maintains two distinct record lanes at the bottom of the file (existing specs adopt `## Amendments` on their next revision):

- **Amendments** — lessons taught by building real projects, recorded in **failure-mode-first form** (*what broke → why → rule that prevents it next time*) in the owning spec (this base for shared rules, the language or architecture spec for its own), so the next project starts with the lesson instead of paying for it again.
- **Change Log** — ordinary structural or editorial changes to the spec (*what changed → where*).

## Amendments

| What broke | Why | Rule | Where |
|---|---|---|---|
| Created duplicate C++23 base libraries (`ws-error-cpp23`, `ws-bus-cpp23`, `ws-config-cpp23`) when older C++23 repos (`ws-error`, `ws-eventbus`, `ws-config`) already existed in `ws-base-libs` | Checked only local `$WS_ROOT/ws-libs/` (which only held another project's Embedded C libs) and assumed the newer `ws-<name>-<language>` convention meant no C++23 repos existed; never enumerated `gh repo list ws-base-libs` during planning | Enumerate live GitHub orgs (`ws-base-libs`, `ws-workspaces`, `ws-sandboxes`) alongside `$WS_ROOT` — matching by capability across both legacy un-suffixed and `<language>`-suffixed names — once during planning and again (with explicit lead sign-off) before creating any mid-project base lib | §8 |

## Change Log

| Change | Where |
|---|---|
| Shared local workspace root: `$WS_ROOT` holds every repo type locally; it is the cache and the workshop *(superseded by row below — workshop lives in `ws-base-libs`, `$WS_ROOT` is the consumption cache)*, manifest pins stay authoritative, and a `sync` entry point materialises them | §3 |
| Shared-root-first library flow: use → extend upstream → create; compatibility is mechanical through pinning, breaking changes are major tags | §8 |
| Workshop vs cache made explicit: `ws-base-libs` is where `ws-` libs are created and modified; `$WS_ROOT` is the synced consumption cache; `deps.json` links every dependency (third-party included) — never copied into a project's tree; pins + major tags keep older projects building | §3, §8 |
| Working area ≠ project root: name the app early and create its root directory first; an agent's working directory may serve several projects | §3 |
| Shared component docs (datasheets, reference manuals, errata) live in `$WS_ROOT/ws-docs/`, tracked by reference from the project; only project-specific docs stay in the project repository | §3 |
| Base lib names carry the language when the capability exists in several (`ws-<name>-<language>`, e.g. `ws-error-embedded-c`) | §8 |
| Spec-audit cleanup (A1–A8): hardware architecture class acknowledged (§1, §13); questioning round vs doc cycle disambiguated and stack-acceptance why-exception carved out (§2); `$WS_ROOT`/`ws-docs/`/`sync` bootstrap clarified (§3); §6 de-C-ified to language-neutral surface wording; lifecycle review cadence pinned to phase gates (§8); phase-gate pass criteria defined (§9); firmware CI split and budget examples added (§13); Amendments (failure-mode-first) separated explicitly from Change Log (§14) | §1, §2, §3, §6, §8, §9, §13, §14 |
| Lead decision: workspaces live in their own `ws-workspaces` GitHub organisation (one repository per workspace, cloned 1:1 into `$WS_ROOT/ws-workspaces/<workspace>/`), symmetric with `ws-base-libs` and `ws-sandboxes` | §3 |
| Strengthened library discovery to mandate live GitHub org scans (`ws-base-libs`, `ws-workspaces`, `ws-sandboxes`) alongside `$WS_ROOT` across both legacy un-suffixed and language-suffixed names, at two checkpoints (once in planning, and with lead sign-off before any mid-project base lib); recorded first failure-mode-first Amendment | §8, Amendments |
| Generalised dependency manifest authority across multi-language projects (one authoritative manifest per dependency — native lockfile-backed manifests with shared `$WS_ROOT/ws-cache/` for managed ecosystems, `deps.json` + `$WS_ROOT/ws-libs/` for unmanaged/source-linked ecosystems and cross-language assets, with root `deps.json` as project-level index without duplicating pins) and added `go` to the base-lib language tokens | §3, §8 |
| Replaced `ws-error-embedded-c` / `ws-error-cpp23` naming example with `ws-logger-embedded-c` / `ws-logger-cpp23` so it no longer echoes the legacy-`ws-error` Amendment directly beneath it | §8 |
| Added `embedded-cpp20` to the §8 base-lib language token list and tightened §9 phase-gate pass criteria (tasks close gates 1–2, stages close stage gates, phase library lifecycle review runs, lead signs off, closing commit tagged) to align with architecture specs | §8, §9 |
| Established default testing workflow (timeout triage & realism, optional Gate 3.5 external review via shared `external-code-review` skill, two-stage Gate 4A/4B handshake with strict no Gate-3 redundancy and deliverable-doc clarity checks) and mandatory Doc 3 appropriateness recommendation gate for lead sign-off or override | §9, §13 |

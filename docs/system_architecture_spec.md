# system_architecture_spec.md — Technical Specification (Architecture)

This document specifies the architecture of the project. It is concerned with how the system is structured, not what it does — see `project_understanding.md` for the project idea, features, third-party library catalog, and project-specific concerns. The two documents are intentionally separated so the architecture can be reasoned about and challenged independently of the product vision.

This document is domain-free and stack-free: it mandates shapes, contracts, and workflow, never a language, toolchain, framework, or tool. It describes layers, contracts, deployment shapes, library strategy, and development workflow. Every rule is stated in neutral terms; wherever a rule needs language mechanics to be realized, this document states the rule and points at the language spec that owns the mechanics — realized in the language spec (`cpp23_tech_spec.md` for C++23/CMake). Naming, namespace, include, type, and build conventions are that spec's business, not this one's.

Code blocks in this document are neutral examples or pseudocode; the names and shapes they introduce are normative. Concrete realizations — headers, types, build files, command lines — live in the language specs.

**Applicability.** It applies to process-based software — host-side services, desktop tools, CLIs, and networked backends. Firmware images running on an MCU or SoC carry `embedded_system_spec.md` instead; when a project is firmware-only, this document is ignored in its entirety. Products with both firmware and host-side software carry both specs, each governing its own side.

## 0. Document Map
This spec is one of a set. All planning artefacts live under `docs/` relative to the project root (see §16.3 for the canonical layout and the no-absolute-paths rule). The spec set (rows 1a–1c) is assembled first; the per-project docs (rows 2–7) are then created one at a time, in the numbered order below — §0.1 defines the creation process and the depth at which each doc stops.

| # | Document | Path | Scope | Created |
|---|---|---|---|---|
| 1a | `base_tech_spec.md` | `docs/base_tech_spec.md` | Language-agnostic shared ideas — in every set | Once, reused; mandated in every set |
| 1b | language spec(s) | `docs/<language>_tech_spec.md` | One per language the project is written in; C++23 example: `cpp23_tech_spec.md` | Once per language, reused |
| 1c | `system_architecture_spec.md` (this doc) | `docs/system_architecture_spec.md` | Universal architecture — layers, contracts, communication, workflow | Once, reused across projects |
| 1c | `web_ui_tech_spec.md` (companion) | `docs/web_ui_tech_spec.md` | Universal web/UI guidelines — browser UI layers, transport binding, API projection, UI config, testing, D1–D21 planning catalog (its §0 defines how it joins the set) | Once, reused across projects — in the set only when a browser UI is in scope |
| 2 | `project_understanding.md` | `docs/project_understanding.md` | Project idea, features, third-party catalog, library constraints, per-system deployment targets, per-system concurrency/serialization decisions, error-code catalog; the understanding funnel is fixed by §0.1 and the full answer checklist is the canonical list below | Per project |
| 3 | `testing_spec.md` | `docs/testing_spec.md` | When to test, how to test, how to verify, CI gates | Per project |
| 4 | `git_workflow.md` | `docs/git_workflow.md` | Project's git/GitHub conventions — branch model, commit format, PR/issue policy, version-control sub-agent cadence (Section 17) | Per project, required when agents are used |
| 5 | `project_plan.md` | `docs/project_plan.md` | Phased plan; follows §16 (Phase → Stage → Task, self-contained briefs, stage + task templates, four-gate model). Each task lists its minimum tests and its Files-touched surface; brief depth is fixed by §0.1 and §16.5 | Per project |
| 6 | `agent_workflow.md` | `docs/agent_workflow.md` | How AI coding agents work on this project (optional — only when agents are used; see Section 15) | Per project, optional |
| 7 | `worklog.md` | `docs/worklog.md` | Append-only execution log; one entry per Task ID; sub-agents append after self-verify; the main agent closes stage-gate entries (§16.3, §16.10) | Per project, required when §16 is in use |

The spec set is assembled **base → language spec(s) → architecture (with companions)** before any per-project doc begins, and the assembly leaves a **selection record** at `docs/spec_selection.md` — which specs, why, what was rejected, what was created, plus the planning reuse/extend/create library inventory (§14.1) — that seeds doc 2 (aligns with `base_tech_spec.md` §1 & §8).

Several sections in this document state a universal default and mark the project-specific decision points that must be resolved in `docs/project_understanding.md`. These are the discussion points during project planning, not open questions in the architecture.

**What the project understanding answers — the canonical checklist.** Every "recorded in the project understanding" statement in this spec points at this list; together these are the complete answer set doc 2 must produce:

- The project idea, scope, and features — and the systems needed, their responsibilities, and their data contracts (the understanding funnel, §0.1).
- The **accepted stack**, the options it was chosen from, and any recorded objections (§0.1, stack acceptance).
- Per-system target deployment stage (§2.5); per-system concurrency and serialization decisions (§5.7, §5.8).
- The error-code catalog — every code, its meaning, its typical recovery (§6.3).
- The library decisions: the ratified reuse / extend / create planning inventory from `docs/spec_selection.md` (§14.1), the third-party library catalog and its versions, the library constraints register, the base library catalog, the authoritative manifest map, and the branch-ref register for unmerged extensions (§13, §14).
- The toolchain answers — the language spec's planning-time toolchain questions (build presets and their build directories, task-automation scripts, workspace containerization, toolchain pin, test framework, README surface) — which become the project's canonical command set (§3.1).
- Per-system bus specifics deferred by §5.7 (queue depths, overflow policies, priorities).
- Sandbox adoption, and where adopted: the repository location, run commands, sample catalogue, each mode's permitted use, and when the sandbox is built — pre-plan branch-off (default when adopted upfront) or a designated phase (§18).
- Where a browser UI or CLI is in scope: its behavior contracts, frontend framework and deps, and the UI companion spec's D1–D21 answers (recorded per that spec's §16.3).
- The phased-plan table rows the plan decomposes (§16.2).

### 0.1 Document creation order and process

The docs in the map are not written in one pass. Each is created, accepted, and left behind before the next begins, in the map's numbered order:

- **Doc 1 — the spec set (`base_tech_spec.md` → language spec(s) → `system_architecture_spec.md` + companions)** is assembled before anything else, in that layered order, together with a description of the project. The description is an input to doc 2, not a deliverable — it never becomes a file in `docs/`. The assembly's selection record (`docs/spec_selection.md`, §0) is doc 2's seed.
- **Doc 2 — `project_understanding.md`** is the first agent-authored doc. The agent reads the assembled spec set, `docs/spec_selection.md`, and the project description, then runs questioning rounds with the lead: targeted questions plus recommendations on anything not fully fleshed out, round after round, until a clear picture of the project exists. Only then is the doc written.
- **Doc 3 — `testing_spec.md`** repeats the loop and asks its own questions — what the spec set and project understanding leave open (frameworks, CI, gate mechanics, timeouts, resource/timing budgets).
- **Docs 4–6 are confirm-mode.** Their content is already pinned by this spec and the accepted docs, so the agent drafts each and the lead confirms rather than answers open questions: doc 4 (`git_workflow.md`) drafts the project-specific git/GitHub conventions on top of §17; doc 5 (`project_plan.md`) drafts the plan from §16 plus the accepted docs; doc 6 (`agent_workflow.md`, optional — agent-built projects only) drafts the agent operating rules from §15/§16.10.
- **Doc 7 — `worklog.md`** is initialized from its template the moment the plan is accepted; its first entry records the bootstrap itself.
- **Optional sandbox branch-off** — *when* a project that adopts a sandbox (Section 18) builds it is a project decision recorded in `project_understanding.md` (`base_tech_spec.md` §12). When a project adopts a sandbox upfront so plan briefs can point at named samples, the default slot is a dedicated branch-off between doc 4 and doc 5: a miniature plan is written for the sandbox alone (the Section 16 decomposition discipline scaled down, outside the project's phased plan), the sandbox is built in a standalone workshop outside the project repository and promoted to the `ws-sandboxes` organisation (§17.2, §18), and the doc sequence resumes with the sandbox existing as a referenceable tool. Alternatively, a project may schedule building the sandbox in a designated phase of `project_plan.md`.

**Stack acceptance — before doc 2 is written.** The stack — the language, toolchain, and major frameworks that everything downstream leans on — is settled at the first point it is needed: normally doc 2's first round, but during doc 1's assembly whenever the language layer cannot close without it (language specs follow the languages, so an open stack leaves the set incomplete). The protocol is the same either way. The agent asks the lead which of three states holds: **a full stack in mind**, **a partial stack**, or **no stack yet**. The state sets the round: a full stack is **reviewed** — the agent checks the choice against the project's needs and states its concerns plainly, naming every conflict (choices that work against each other or against the architecture) and every weak fit with its reason; a partial stack is **completed** — options and a recommendation per open piece, plus the same review of the named ones; no stack is **proposed** — coherent stack options with trade-offs and one recommendation. In all three cases the same thing happens before the doc is written: options and a recommendation on the table, every concern stated, and a real discussion. **The lead makes the final decision** — a stack chosen against the agent's recommendation is a valid outcome — but the discussion is mandatory: the requirement is an *accepted* stack, not an *agreed* one. The accepted stack, the options it was chosen from, and any objections stated are recorded in `project_understanding.md`. When acceptance happened during doc 1's assembly, doc 2's first round **ratifies** it — re-states the decision and its recorded objections — instead of re-opening it; the lead may still revisit, which restarts the protocol. Everything downstream — the toolchain answers (§3.1), library choices (§14), the UI stack rounds (the UI companion spec's §3/§16, when a browser UI is in scope) — happens under the accepted stack.

**The creation loop.** For each agent-authored doc, execution runs in its own **doc cycle**: (1) the agent starts with a **fresh context** and reads only that doc's inputs — never the previous doc's conversation; (2) the questioning rounds (or the confirm-mode draft) are **targeted, not all-encompassing** — a questioning round that would exhaust the context is asking the wrong questions; (3) while questioning, before the doc exists, the agent organizes in a scratchpad at `tmp/scratchpad/planning/<doc>.md` — inside the project, project-root-relative, gitignored with the rest of `tmp/` (§16.3) — three sections: what to **include**, what to **exclude**, **open questions** — and writes the doc from the scratchpad plus the accepted answers; (4) the lead **accepts** the doc, and no doc starts before the previous one is accepted; (5) the context **resets** at the end of each **doc cycle**, so the next doc starts clean. A mid-cycle reset happens only if the context is genuinely exhausted — which targeted rounds should prevent.

**Scratchpad vs handoff.** Both live under the gitignored `tmp/` directory (§16.3), and neither is ever committed or referenced by an accepted doc. `tmp/scratchpad/` is planning-time scratch — written during the questioning rounds, expendable once its doc is accepted. `tmp/handoff/` (§16.3, §16.10) is execution-time state — written and read by tasks as the plan runs. Same mechanic, context that survives a context reset; different lifetime.

**Self-sufficiency.** Every accepted doc carries everything needed to use it: the what and the which, never the why-we-decided — with one deliberate exception: the stack-acceptance record (options considered and objections stated) is kept in `project_understanding.md` because stack acceptance is a mandatory discussion (`base_tech_spec.md` §2). No later work depends on conversation history. This is deliberate twice over: if context is lost, the docs are the recovery point; and because they are complete, they double as the final check — a statement that contradicts the accepted docs is context pollution or hallucination, and is wrong.

**The depth ladder.** Each doc stops at a fixed depth; the next takes over:

- `project_understanding.md` descends from high to low — the systems needed → how the systems tie together as a whole → each system as a component: its key functions, data, and types, as names and shapes, not implementations. It also fixes the surrounding choices: which third-party libs to adopt, which existing internal libs to reuse or extend, which base libs to create for this project; frontend framework and deps; language and standards; and, where a UI or CLI is in scope, its behavior contracts — what each control does (button X sends the prompt to server Y via function Z), which commands exist and what they look like. What and which — never how.
- `project_plan.md` turns that picture into ordered build steps with every cross-task decision pinned: the data, the key functions, the libs and interfaces, the branch outcomes (validate via `validate_credentials`; invalid → this error payload to that component). Detailed enough that the implementer never makes a structural decision; never so detailed that the implementer is transcribing code. §16.5 fixes the granularity.
- The implementer — sub-agent or developer — writes the code. Everything beneath the pinned decisions is theirs, by judgement and experience. They are **not limited to the functions, types, and data the plan names** — those are the compulsory surface, and the implementer adds whatever further helpers, types, and internal structure the task needs. Additions serve *this* task alone: anything that would cross tasks — a helper a second task would also need, a contract another task consumes — is worked out and implemented in the plan, never invented unilaterally at implementation time. The plan does its best to provide every detail; where something was not fully captured, the implementer still owns the judgement within their task's scope.

**Depth-ladder example — one requirement at every altitude.** The requirement: a user logs in through the login form.

- **Good — understanding altitude:** *The login form's Submit button submits the username and password for validation; a success opens the main view; a rejection shows the form's error line with the reason.* The interactors, the data, the behavior — nothing about code.
- **Good — plan altitude:** *On Submit click, gather the form's username and password into a `CredentialsRequest` and validate them via `validate_credentials()`; on success, transition to the main view; on an auth error value, show `ErrorLine` with the error's `message`.* What to do, what data, the compulsory names, and where every outcome goes — the implementer writes the code however the stack demands.
- **Bad — too fine:** *On Submit click, read the two input fields, trim the username, hash the password, build the lookup query, open the credentials table, iterate its rows comparing the stored hash byte-for-byte…* The step has become the code — the implementer is transcribing, not implementing.
- **Bad — too coarse:** *On Submit click, check the credentials and show the result.* No data, no compulsory names, no failure routing — two implementers would produce two different systems.

## 1. Architectural Overview
The architecture is built on the explicit separation of three axes — responsibility, communication, and deployment — and on a strict data-only contract between systems. A system owns one responsibility, exposes a data contract (the commands it accepts and the events it publishes), and is deployed in some shape (in-process, separate process, remote service). The system's code is identical across deployment shapes; only the transport adapter wired underneath its data contract changes.

The project is organised in three library tiers:

- **Universal base libs** — third-party-style libraries authored by us, never coupled to a specific project: the event bus, command dispatch, ring buffer, graph executor, policy engine, error-value primitive. These are usable in any project written in the same language, exactly like a third-party library. They are created in the phase where they are first needed, not upfront. A new base lib (or a modification to an existing one) is developed in a **standalone workshop repository outside the project tree** — never inside `<project-root>/`, never on the project's consumption path, and never consumed directly by any system. The moment a lib reaches the level the project needs, it is pushed to the `ws-base-libs` GitHub organisation (`ws-<name>-<language>` for capabilities that can exist across languages, preserving legacy un-suffixed repos), tagged, declared in the ecosystem's authoritative dependency manifest (`deps.json` hydrated into `$WS_ROOT/ws-libs/` via `$WS_ROOT/ws-tools/sync` for unmanaged/source-linked ecosystems, or the native lockfile-backed manifest with `$WS_ROOT/ws-cache/` for managed ecosystems — Section 13, Section 14.3), and consumed identically to any third-party lib. Before creating any new base lib, scan both `$WS_ROOT` and the live `ws-base-libs` GitHub organisation across both language-suffixed and legacy un-suffixed repos (Section 14.1, Step 0).
- **System-specific libs** — each system is its own library that depends on the universal libs and implements one responsibility. Systems do not depend on each other's behavior. They may consume each other's shared-type surfaces for shared type definitions only.
- **App** — the top-level entry artifact. Exposes a single public contract plus a generated types re-export (Section 7.6) — the only thing user-facing code consumes (alongside the isolated error-value primitive surface where required by the language spec, §7.5). Internally, the app implementation creates systems, wires them to the bus, and sends initial commands. After startup, the app orchestrates only through the bus — never direct system calls.

The app's job is to wire systems together, expose them to the outside world (via a transport system's request/stream servers, or any other entry point the project needs), and stay out of the way. Systems do the work. Universal libs provide the patterns systems are built on.

```text
┌─────────────────────────────────────────────┐
│ USER APPLICATION                            │
│ (user-written entry point)                  │
│ Consumes ONLY the public contract           │
│ Calls app.start(config_path)                │
│ Knows: the public contract                  │
│ Does NOT know: systems, bus, base libs      │
├─────────────────────────────────────────────┤
│ APP API (PUBLIC SURFACE)                    │
│ the public contract (§7.1)                  │
│ generated types re-export (§7.6)            │
│ (assembled from user-facing shared types)   │
├─────────────────────────────────────────────┤
│ APP IMPLEMENTATION                          │
│ (hidden from user — §7.2)                   │
│ Creates systems, wires bus, sends commands. │
│ After startup, orchestrates ONLY via bus.   │
│ Knows: system public APIs, bus API          │
├─────────────────────────────────────────────┤
│ SYSTEMS                                     │
│ Config │ Bus │ Model │ Cache │ ...          │
│ Each is an independent provider.            │
│ Knows: bus API, own public API, own state,  │
│ other systems' shared types only            │
│ Does NOT know: other systems' behavior,     │
│ app, app implementation                     │
├─────────────────────────────────────────────┤
│ BASE LIBRARIES                              │
│ ringbuffer │ pubsub │ command │ eventbus    │
│ config │ policy │ graph │ transport         │
│ Reusable, not project-specific.             │
│ Knows: nothing about systems or app         │
├─────────────────────────────────────────────┤
│ THIRD-PARTY DEPENDENCIES                    │
│ External libs (transport, config, log, …)   │
│ Authoritative manifest / $WS_ROOT (§13)     │
└─────────────────────────────────────────────┘
```

**Layer rules:**

- The user application (the user-written entry point) consumes ONLY the public contract (and, transitively, the generated types re-export and the isolated error-value primitive surface where the language spec requires it — §7.5).
- The app implementation may consume system surfaces (the internal tree) and base library surfaces (resolved per §4.1).
- Systems may consume base library surfaces and other systems' **shared-type** surfaces. Systems may NOT consume other systems' **behavior** surfaces.
- Base libraries include nothing from app, systems, or other base libraries (unless explicitly composed — e.g. the event bus composes pub/sub + command dispatch).
- Third-party dependencies are included only where needed. Any third-party lib that crosses system boundaries is wrapped by exactly one system.

> **Good** — a system consumes another system's shared types for data only:
> ```text
> // the inference system consumes the model system's shared types
> // (ModelHandle, ModelMetadata) and uses ModelHandle as a data type
> ```
>
> **Bad** — a system consumes another system's behavior surface:
> ```text
> // the inference system consumes the model system's behavior interface
> model.acquire_context(...)        // direct behavioral coupling
> ```

> **Domain-agnostic example** — a payment system that needs an order's identifier:
> ```text
> // the payment system consumes the order system's shared types
> // (OrderId, OrderSnapshot) and uses OrderId as a data type
> // when emitting payment.completed events
> ```
>
> **Bad** — payment reaches into order's behavior:
> ```text
> order.recalculate_total(...)      // Payment now depends on Order's behavior
> ```

---

## 2. Core Principles

### 2.1 Systems Are Independent Providers

Each system manages its own responsibilities, owns its own state, and exposes a public API. Systems do not know about other systems' behavior. They know about data: they receive data and they produce data.

> **Domain-agnostic example** — an auth system, a logging system, and a notification system all coexist without knowing about each other. Auth subscribes to `request.received`, validates tokens, publishes `auth.decision`. Logging subscribes to all events (wildcard) and writes them to disk. Notification subscribes to `user.signup` and sends a welcome email. None consumes another's behavior surface.

### 2.2 Communication Is Bus-Mediated

No system calls another system's methods directly. All inter-system communication flows through the event bus via events (broadcast, informational) and commands (directed, actionable). The app, after startup, also communicates with systems only via the bus — it never reaches into a system's methods. The **only exception** is the lifecycle calls `initialize()`, `start()`, and `stop()`, which the app implementation makes directly before the message loop starts and after it drains (Section 5.7).

### 2.3 App Is the Customer

The application exposes a single public contract that defines the complete user-facing interface. The user's entry point consumes only this contract. The app API is intentionally high-level — the user calls `app.start(config_path)`, not `some_system.load(...)`.

Internally, the implementation behind the public contract creates systems, wires them to the bus, and sends initial commands. After startup, the implementation observes and orchestrates through the bus. The user-facing code never reaches into system internals.

> **Good** — user sees a single high-level call:
> ```text
> app = App()
> if app.start(config_path) fails -> report the error value and exit
> ...                                   // the app runs
> app.stop()                            // one call to shut down
> ```
>
> **Bad** — user performs system wiring itself:
> ```text
> bus   = InProcBus()
> model = ModelSystem(bus, model_config)
> cache = CacheSystem(bus, cache_config)
> bus.connect(model, cache)
> model.load(config.get("model_path"))
> ```

### 2.4 Base Libraries Are Reusable Primitives

Base libraries provide general-purpose reusable abstractions — not just communication primitives, but any foundational building block that systems can apply to their specific use without writing everything from scratch. Examples: ring buffers, pub/sub, command dispatch, parsers, type-safe identifiers, bounded queues, graph executors, policy engines.

These libraries are not project-specific. They are general-purpose tools usable in any project written in the same language. They carry no knowledge of systems, the app, or the domain. **Systems use base libraries as tools, exactly as they use third-party libraries** — the lib provides a universal capability, the system applies it to its specific task (Section 14.3).

### 2.5 Deployment Evolution Is Per-System, With No Strict End Stage

Each system evolves through deployment stages at its own pace. **There is no "final" stage that all systems must reach.** The required end stage for each system is determined at **planning time** and recorded in `project_understanding.md`.

The deployment stages a system *can* evolve through:

| Stage | Description | Bus Transport |
|---|---|---|
| 1. Monolithic | System linked into the main executable | In-process function calls |
| 2. Shared library | System built as a library, still one process | In-process, linked |
| 3. Local process | System runs as its own process on the same host | IPC (local sockets, shared memory) |
| 4. Distributed service | System runs on a different host, accessed via network | Network transport with serialization |
| 5. Hybrid | System picks its deployment per environment via config | Bus routes per-system |

**Some systems will only ever need Stage 1.** A config system that loads config files has no reason to be a separate process. **Some systems need Stage 4 from day one.** A system that requires a GPU on a different host must be a remote service. The planning stage for each system declares its target stage; the system is then designed to that target — including the serialization constraints of Section 5.8. The architecture supports all five stages, but does not require any system to reach Stage 5.

> **Good** — per-system target stage declared at planning time:
> - **Logging system** → Stage 1 (monolithic) forever. Loading config files and writing log lines is in-process work; no isolation benefit justifies the complexity of separation.
> - **Config system** → Stage 1 forever. Same reasoning.
> - **Payment system** → Stage 3 (local process). Financial logic benefits from process isolation; if it crashes, the rest of the app keeps running.
> - **Inference system** (example from a project) → Stage 4 (distributed service). Needs a GPU on a different host, so must be a network service.
> - **Auth system** → Stage 4 (distributed service). Needs to be shared across multiple app instances, so runs as a standalone service.
>
> **Bad** — assume every system reaches Stage 5:
> - Promote Logging to a separate process just because "we might want to centralize logs across hosts someday." Adds operational complexity with no current benefit. If that day comes, promote then.
> - Refuse to start work on Auth because "we don't know yet whether it'll be Stage 3 or Stage 4." Decide at planning time, design to that stage, revisit if requirements change.

At any point in time, the project can be in a mixed state:

```text
┌──────────────────────────────┐
│ Main Executable              │
│ ┌──────┐  ┌──────┐           │
│ │Config│  │Log   │           │
│ └──────┘  └──────┘           │
│ (Stage 1, in-process)        │
└──────────┬───────────────────┘
           │ (in-process bus segment)
┌──────────┴───────────────────┐
│ Separate Process (local)     │
│ ┌──────┐  ┌──────┐           │
│ │Model │  │Cache │           │
│ └──────┘  └──────┘           │
│ (Stage 3, IPC bus)           │
└──────────┬───────────────────┘
           │ (network bus segment)
┌──────────┴───────────────────┐
│ Remote Service (GPU machine) │
│ ┌──────┐                     │
│ │Infer │                     │
│ └──────┘                     │
│ (Stage 4, network bus)       │
└──────────────────────────────┘
```

The bus abstraction handles routing transparently. System code does not change when its deployment evolves. Only the bus transport for that system changes.

### 2.6 Public API Is Minimal

Each system exposes the smallest possible surface. Internal implementation is hidden — physically unreachable from outside the library (the language spec's internal-surface convention). The public surface contains only what consumers need.

### 2.7 Errors Are Values, With Optional Context

Fallible operations return an **error value** (a result-or-error); nullable values use a distinct nullable notion — absence is not an error. Exceptions are reserved for truly exceptional, unrecoverable situations and never cross system boundaries.

Errors are strongly typed **records**, not bare codes. The shape of an error value:

- **code** — a strongly typed code from the owning scope's error-code set;
- **optional message** — pinpoints where and why the failure occurred;
- **optional source** — the failure's origin (a location, or `system::method`).

The `message` and `source` fields exist precisely so that a single error code — which may be produced from several call sites — can always be traced to its origin.

**Where the error type lives.** The error type's concrete home and form are the language spec's (C++23: `ws-error`, `Error<Code>` over `std::expected` — realized in the language spec, `cpp23_tech_spec.md` §6). One shared error type serves base libs, systems, and the app contract. It is the first lib bootstrapped (or reused from `ws-base-libs`, §14.1 Step 0 & §14.5), and it is the single deliberate base-lib exception to §7.6's user-exported type-surface include rule: a user-facing shared-types surface may consume the error type's isolated primitive surface and nothing else beyond the language's standard facilities, because the error alias (naming the error-value form over a code set) belongs in the same surface as its code enum (§6.3).

Full error-handling rules, examples, and the error-code catalog policy are in Sections 11 and 6.3.

## 3. Language & Toolchain — Owned by the Language Specs

Every language this project is written in is fixed by its language spec in the set: the standards it targets, naming and namespace conventions, the toolchain and build presets, the automation surface, the canonical command set, and the planning-time toolchain questions all live there. This spec fixes none of them — it requires only that each be fixed once, in a language spec, and never re-decided per project. (C++23: `cpp23_tech_spec.md` §§2–4 — language & standards, toolchain/presets/targets/testing, naming & namespace.)

### 3.1 Toolchain, Presets, and Automation — Planning-Time Questions

The language spec owns the list of planning-time toolchain questions (build presets and their build directories, task-automation scripts, workspace containerization, toolchain pin, test framework, README surface) and the defaults behind them. The project answers them at planning time — before the build-system task executes in the scaffold phase — and records the answers in `project_understanding.md`; the answers become the project's **canonical command set**, used verbatim by humans, agents, CI, and docs. (C++23: `cpp23_tech_spec.md` §3, §14.)

Good — one canonical command set everywhere:

```text
README, task briefs, user-test checklists, and CI all say:

  scripts/build.sh debug      # one canonical build invocation
  scripts/test.sh debug       # one canonical test invocation
```

Bad — every surface invents its own invocation:

```text
README:      builds one way with one flag set
CI:          builds another way with another flag set
a task brief: builds a third way with a third flag set
# Three builds, three flag sets, no one can reproduce anyone else's binary.
```

## 4. Public/Internal Separation
The project enforces a clean two-way split between the user-facing surface and the internal surface. This split is a **contract rule**: the user-facing surface is the only thing user code may consume; internals are unreachable. The separation is **enforced by construction — by the build, never by convention**, so the user contract is unambiguous: user code literally cannot consume anything outside the public surface, the generated types re-export, and (where required by the language spec for the shared error-value type) the isolated error-value primitive surface (§7.5). The language spec realizes the split physically — include roots, spellings, build scoping (C++23: `cpp23_tech_spec.md` §5).

### 4.1 The Two Roots
The project maintains two authored roots (physical spellings and layout are the language spec's — C++23: `cpp23_tech_spec.md` §5):

```text
├── <user-facing root>        ★ USER CONTRACT — only the user entry point consumes this
│   └── <public contract>     ★ the only authored surface user code may consume
│
└── <internal root>           ★ INTERNAL — used by systems + app implementation
    ├── <system contract>     — base system interface (§6)
    └── <systems>             — system surfaces
        ├── <name> shared types    — shared types (other systems may consume)
        └── <name> behavior        — behavioral interface (only app impl consumes)
```

Physical location note: the base-library root is never authored under the project's trees, and dependencies are never copied into the project's source tree (`base_tech_spec.md` §3 & §8). Base libs — ours and external alike — are declared in the ecosystem's authoritative dependency manifest (`deps.json` hydrated into `$WS_ROOT/ws-libs/` by `$WS_ROOT/ws-tools/sync` for unmanaged/source-linked ecosystems, or the native lockfile-backed manifest with `$WS_ROOT/ws-cache/` for managed ecosystems — Section 13), and each dependency exposes its own isolated public surface through its build target, so consumers name a base lib's surface identically to a third-party lib's (Section 16.7). A lib under development in a standalone workshop repository outside `<project-root>/` (Section 14.3) is never on the project's consumption path — it is built and tested standalone in its own tree. Because consumed repos preserve the identical internal layout, no consumer statement ever changes across version bumps.

### 4.2 Consumption Rules

Each surface is its own root — no shared parent directory is ever on the path, so a consumption spelling carries no tree prefix. The exact spellings are the language spec's; the rule here is that a spelling must never require a shared root, which would put every surface on every target's path and make the split unenforceable (C++23: `cpp23_tech_spec.md` §5).

| Code location | May consume the user-facing surface + generated types (+ isolated error-value primitive, §7.5) | May consume the internal surface and other base libs |
|---|---|---|
| user entry point | YES | NO — enforced by the build (§7.5–7.6) |
| app implementation | YES (it implements the public contract) | YES |
| system implementation | NO (except isolated error-value primitive via base libs) | YES — base libs + other systems' shared types only |
| base lib implementation (standalone workshop, §14.3) | NO (except isolated error-value primitive if composed) | NO — only its own public surface and composed base libs' surfaces (§14.3) |

Good — the user entry point consumes only the user contract:

```text
// user entry point
app = App(); app.start("config/app.config.json");
```

Bad — the user entry point reaches into system internals:

```text
// user entry point
app = App();
consume <a system behavior surface>      // forbidden by build scoping
consume <a base lib surface>             // forbidden by build scoping
```

### 4.3 Internal Surfaces
For every library (universal base lib or system lib), internal surfaces live with the implementation — implementation details, helper types, internal APIs. They are never consumable from outside the library's own tree. Public surfaces live where §4.1 places them, and those are the only surfaces consumers may use. The build enforces this via per-target scoping (the language spec's mechanism — C++23: `cpp23_tech_spec.md` §5).

Good — consumer reaches for the public surface:

```text
consume <lib public surface>
bus = Bus(); bus.subscribe(Event, handler);
```

Bad — consumer reaches into the implementation:

```text
consume <lib internal surface>           // private — not on any consumer's path
bus.topic_manager.dispatch_internal(...) // tightly coupled to impl details
```

### 4.4 Why Two Roots Instead of Three
The project effectively has three surfaces in play, but only two are authored here. The user-facing and internal roots are authored in this repository; each base library's public surface is supplied via its build target from `$WS_ROOT/ws-libs/` (or the managed ecosystem's package cache under `$WS_ROOT/ws-cache/`, Section 13). The two authored roots were chosen because:

- It encodes the only contract that matters: user code may only consume the user-facing surface (+ generated types + the isolated error-value primitive surface, §7.5); everything else is internal.
- Base libs and systems are both "internal" — both are consumed by the app implementation and by system implementations. Consuming base libs from `$WS_ROOT` via build targets makes them physically indistinguishable from third-party libs (Section 16.7): a public surface and a build target, nothing more.
- Keeping each base lib's public surface isolated per target makes exposing the error-value primitive surface to user code (§7.5) safe: it cannot leak the event bus or any other base lib.

## 5. Communication Model
### 5.1 Event Bus
The bus is the runtime spine. Every system receives a bus reference at construction. The bus supports:

- **Publish/Subscribe** — systems subscribe to topics (event types). When an event is published, all subscribers receive it.
- **Command Dispatch** — commands are directed to exactly one handler. A command without a target has exactly one registered handler for its type; a command carrying a target (Section 5.4) is delivered only to the named system's handler, so several systems may handle the same command type when each is addressed explicitly.
- **Event Filtering** — subscribers can filter by predicate (e.g. only events from a specific source, only events matching a schema field).
- **Correlation Tracking** — commands carry a `correlation_id`; the handling system emits events with the same id so the original sender can correlate the response.

### 5.2 Ring Buffers
When the order of events or commands matters and systems need bounded history rather than just the latest value, systems include ring buffers. The ring buffer library is a general-purpose base library — see Section 14.

When a system uses ring buffers:

- Maintaining a sliding window of recent events (log history, metrics history).
- Buffering streaming output before delivery.
- Queuing commands with bounded depth and overflow policy.
- Any case where consuming only the latest value loses important ordering information.

When a system does NOT use ring buffers:

- Simple pub/sub where only the latest state matters (e.g. current model status, current user session).
- Command dispatch where each command is handled immediately.
- Fire-and-forget event observation.

Good — ring buffer for ordered history:

```text
log_history : RingBuffer<LogEntry, 1024>
// Keeps last 1024 log entries in order.
// New subscribers can replay recent history.
```

Good — simple pub/sub for latest state:

```text
bus.subscribe(UserSessionActive, handler)
// Only care about the current session state, not history.
```

Bad — ring buffer for everything:

```text
session_history : RingBuffer<UserSessionActive, 256>
// Do you really need 256 session events buffered?
// If you only care about current state, this wastes memory.
```

Domain-agnostic example — a metrics system keeping recent samples for charts:

```text
recent_samples : RingBuffer<MetricSample, 3600>
// 1 hour of samples at 1-second resolution; older samples age out automatically.
```

### 5.3 Events
Events are broadcast, informational, past-tense. They announce that something happened. No system expects a direct response to an event.

Event structure:

| Field | Type | Notes |
|---|---|---|
| type | name (interned/static) | e.g. `"model.loaded"` or `"order.created"`. Must resolve to static/interned storage — the bus never copies or owns it |
| source | name | system name |
| timestamp | timestamp | when the event was emitted |
| payload | typed payload | event-specific data (serialization constraints: §5.8) |
| correlation_id | optional correlation id | matches a command's correlation id |

Good event names — past tense, descriptive:

```text
model.loaded          model.unloaded        inference.completed

order.created         order.cancelled       payment.completed    payment.failed
user.signup           user.login            user.logout
auth.token_issued     auth.token_revoked
cache.evicted         cache.compacted       cache.hit
config.changed        config.loaded         config.rejected         config.requires_restart
agent.created         agent.destroyed
request.received      request.validated     request.rejected
```

Bad event names — imperative, ambiguous, or vague:

```text
do_load               # Imperative — this is a command, not an event
model_loading         # Present tense — ambiguous state
handle_cache          # Action verb — not informational
stuff_happened        # Vague — tells nothing about what or why
process               # Process what?
```

### 5.4 Commands
Commands are directed, imperative, present-tense. They request that a specific system perform an action. Each command is handled by exactly one system: either the single handler registered for its type, or — where the command carries a `target` — the named system's handler.

Command structure:

| Field | Type | Notes |
|---|---|---|
| type | name (interned/static) | e.g. `"LoadModel"` or `"ProcessPayment"`. Same static-storage rule as events |
| source | name | system or app name |
| target | optional name | addressing: the name of the system that must handle this command. Absent ⇒ the type's single registered handler |
| timestamp | timestamp | when the command was sent |
| payload | typed payload | command-specific data (serialization constraints: §5.8) |
| correlation_id | correlation id | for response tracking |
| expects_response | flag | if true, handler emits an event with matching correlation id |

Good command names — imperative, specific:

```text
LoadModel             UnloadModel           RunInference
EvictCache            CompactCache          ClearCache

CreateOrder           CancelOrder           ProcessPayment
RefundPayment         SendNotification      ValidateToken
IssueSession          ReloadConfig          UpdatePolicy
```

Bad command names — vague, generic:

```text
DoStuff               # What stuff?
Process               # Process what?
Handle{type, data}    # Generic handler — not a command
Go                    # Go where?
```

### 5.5 Request/Response via Commands
When a command expects a response, the handling system emits an event with the same `correlation_id`:

```text
App/System → Bus: Command{LoadModel, correlation_id="abc123"}
Model System ← Bus: receives LoadModel
Model System → Bus: Event{model.loaded, correlation_id="abc123"}
Original sender ← Bus: correlates response via "abc123"
```

Domain-agnostic example — payment processing flow:

```text
Order System → Bus: Command{ProcessPayment, correlation_id="ord-42",
                             payload={order_id: "ord-42", amount: 9900, currency: "USD"}}
Payment System ← Bus: receives ProcessPayment
Payment System → Bus: Event{payment.completed, correlation_id="ord-42",
                              payload={transaction_id: "txn-7", status: "succeeded"}}
Order System ← Bus: correlates response via "ord-42", marks order paid
Notification System ← Bus: also subscribed to payment.completed, sends receipt email
```

### 5.6 Bus Implementation Stages
The bus abstraction supports per-system deployment evolution:

| Stage | Implementation |
|---|---|
| Monolithic | In-process dispatch to per-system queues (§5.7) |
| Shared Libraries | Same, linked as static/shared library |
| Local Processes | Local IPC (sockets or shared memory) |
| Distributed | Network transport with serialization |
| Hybrid | Mix of the above based on system location |

Each system's bus transport can evolve independently. A system can move from in-process to remote without other systems knowing or caring.

### 5.7 Threading & Dispatch Model
Universal defaults below. Per-system specifics — queue depths, overflow policies, priorities — are project decisions recorded in `project_understanding.md` at planning time.

- **Each system has one inbound queue** and processes messages serially on its own worker thread, in arrival order. The bus dispatches commands and events to the target system's queue; it never executes a handler on the publisher's thread.
- **Re-entrant publishing enqueues, never recurses.** A handler that publishes an event or sends a command causes that message to be enqueued on its target's queue. This makes cyclic command/response flows impossible to deadlock.
- **Queues are bounded.** When a system's queue is full, the bus applies that system's overflow policy: `Block` (backpressure the publisher), `DropNewest`, or `DropOldest`. The policy is chosen per system at planning time.
- **Handlers return promptly.** A handler that kicks off long-running work (inference, large file I/O) offloads it to system-internal execution threads and returns; completion is announced by publishing an event onto the system's own queue.
- **Startup and shutdown are the exception.** `initialize()`, `start()`, and `stop()` are called synchronously by the app implementation — before the message loop starts and after it drains. This is the only permitted direct call into a system.
- **This model is transport-shaped.** One queue + serial processing per system maps 1:1 onto a process boundary (Stage 3) or a network service (Stage 4), where the queue becomes the socket buffer. Systems designed against this model need no rework when promoted.

Good — handler offloads and publishes completion (neutral pseudocode):

```text
on RunInference(cmd):
    executor.submit(cmd, result =>
        publish(InferenceCompleted{ result, correlation_id: cmd.correlation_id }))
    // handler returns immediately; the system's worker thread stays free
```

Bad — handler blocks its system's only worker:

```text
on RunInference(cmd):
    result = model.generate(cmd.input)    // 30 seconds on the worker thread
    publish(...)                          // every other message queues behind it
```

### 5.8 Serialization Constraints Across Deployment Stages
Universal rule. Whether a system's payloads must be serializable is determined by its target deployment stage, declared at planning time (Section 2.5) and recorded in `project_understanding.md`.

- **Target Stage 1–2 (in-process): no constraint.** Payloads may use non-owning views (language-specific) freely (C++23 details: `cpp23_tech_spec.md` §9).
- **Target Stage 3+ (IPC/network): every event and command payload that system sends or receives must be serializable:**
  - Value semantics only — no pointers, no references, no non-owning views in payload fields.
  - Registered with the transport library's schema registry so the bus segment can encode/decode.
- The universal header fields (`type`, `source`, `timestamp`, `correlation_id` — plus `target` and `expects_response` for commands, §5.4) are always serializable, in every system, regardless of stage.
- **Promotion triggers an audit.** Moving a Stage-1 system to Stage 3+ requires a payload audit before the transport switch. This cost is the trade-off for keeping Stage-1 systems simple — accept it knowingly.

Good — Stage-4 system's payload is wire-ready (neutral pseudocode):

```text
InferenceCompleted {
    request_id     : string        // owning
    text           : string        // owning
    correlation_id : optional id
}
```

Bad — Stage-4 system's payload holds a view into memory that dies with the process:

```text
InferenceCompleted {
    text   : non-owning string view    // points into model state — meaningless over a wire
    tokens : non-owning token span
}
```

## 6. System Contract
Every system implements a common contract. Its concrete form (header, interface spelling, error type) is the language spec's (C++23: `cpp23_tech_spec.md` §7). The contract itself:

- **Lifecycle** — synchronous, in fixed order:
  - `initialize(config_path, user_overrides)` — the system reads, validates, and applies defaults to its own config file, and applies the whitelisted fields of its user-override section (Section 8). Returns success or an error value. The app knows only paths and opaque user-override sections — never the fields. User overrides arrive through `initialize()`, never as a pre-start bus command: startup is synchronous (Section 5.7). A config failure inside `initialize()` surfaces as `InitFailed` with the detail in the error value's message/source.
  - `start()` — start the system; success or an error value.
  - `stop()` — stop the system; success or an error value.
- **Identity** — `name()`, `version()`.
- **Health** — `health()` returns a status — `Healthy`, `Degraded`, `Stopped`, `Failed` — plus an optional detail (e.g. `"queue overflow: dropping oldest since 12:04"`).

Error taxonomy (rules; the type's home is the language spec's — `cpp23_tech_spec.md` §§6–7):

- **Universal lifecycle codes.** One lifecycle error-code set serves every system: `InitFailed`, `StartFailed`, `StopFailed`, `InvalidState`.
- **Per-system domain codes.** Domain error codes (`ModelErrorCode`, `PaymentErrorCode`, `AuthErrorCode`, …) are per-system and defined in that system's shared-types surface, in one place together with their error-value alias (§6.3).
- **Library error types are owned by their library.** The config library owns the config error type; consumers alias it, never redefine it (§11.3).

### 6.1 System Internal Structure
Every system follows the same internal layout (physical spellings are the language spec's — C++23: `cpp23_tech_spec.md` §§5, 7):

```text
System (e.g. Model System, or Payment System, or Auth System)
├── Public surface
│   ├── Shared types       → the system's shared-types surface (other systems may consume)
│   └── Behavior interface → consumed only by the app implementation
├── Internal surfaces      → implementation details (managers, registries, helpers);
│                            never consumable from outside the system
├── Implementation         → the system's implementation sources
└── Config schema          → config/systems/<name>.json
```

### 6.2 System Communication
A system subscribes to commands and events it cares about. It emits events when state changes or work completes. It never calls another system.

Good — system subscribes to a command and emits an event (neutral pseudocode):

```text
// in the payment system's initialize():
subscribe(ProcessPayment, cmd -> on_process(cmd))
// later, on completion:
publish(PaymentCompleted{ transaction_id, correlation_id: cmd.correlation_id })
```

Bad — system calls another system directly:

```text
order.mark_paid(order_id)
notification.send_receipt(order_id)
// Now Payment depends on Order and Notification. Adding/removing either means
// changing Payment. The data-only contract is broken.
```

Good — instead, publish an event and let other systems react:

```text
publish(PaymentCompleted{...})
// Order System subscribes to PaymentCompleted and marks itself paid.
// Notification System subscribes to PaymentCompleted and sends a receipt.
// Payment doesn't know they exist.
```

### 6.3 Error Code Catalogs — Where They Live
The architecture defines the error mechanism (the error-value shape, §2.7). The catalog of domain error codes is project-specific:

- Each system's error code enum (`ModelErrorCode`, `PaymentErrorCode`, `AuthErrorCode`, …) is defined in that system's shared-types surface (C++23: `<name>_types.h`), together with its error-value alias (§2.7) — one surface, never split across surfaces. Library error enums belong to their library (the config error type belongs to the config library; a system's config-related types may alias it, never redefine it).
- **Include-isolation rule:** any system shared-type surface that aliases a library error type beyond the shared error-value primitive (such as a config system's shared types aliasing the config library's error enum) is **internal-only** and must **never** be listed in the user-facing generated types re-export (§7.5, §7.6). Startup configuration failures reach user code through the app contract's own error codes (§7.1).
- The full catalog — every code, its meaning, and its typical recovery — is maintained in `project_understanding.md`. When adding an error code, update both places in the same change.

Good — catalog entry tells a reader what happened and what to do:

```text
ModelErrorCode::FileNotFound    — model file missing at the configured path.
                                  Recovery: verify 'path' in config/systems/model.json; check file exists.
ModelErrorCode::ContextOverflow — request exceeds configured context_size.
                                  Recovery: truncate input or raise context_size in system config.
```

Bad — catalog entries that add no information:

```text
ModelErrorCode::Error1          — an error occurred
ModelErrorCode::GenericFailure  — used from 12 call sites; nobody can tell which one fired
```

### 6.4 Testing
Universal rules below (`base_tech_spec.md` §13). The when/how/verify detail lives in each project's `docs/testing_spec.md`; each task's minimum tests are listed in `docs/project_plan.md` and may be extended during build and test.

- **Standalone system tests:** every system is unit-testable standalone against an in-process bus — no test requires a second real system. Other systems are simulated by publishing events and asserting on emitted commands/events.
- **Standalone base-lib tests:** every base library is unit-tested standalone, with zero project dependencies, before any system consumes it.
- **Time as a test dimension:** every test that can hang (queues, drains, async executors, IPC/network) carries an explicit timeout, and any latency or resource budgets are recorded with explicit headroom and verified in tests.
- **CI and phase-scoped cadence:** tests run in CI; a system is not "done" until its `project_plan.md` minimum tests pass. Gate-4 user-test checklists accumulate across each phase so regressions surface where they occur (§16.8).

## 7. App Layer Design — Four Artifacts
The app layer has four artifacts, each with a clear role. The physical spellings of all four are the language spec's (C++23: `cpp23_tech_spec.md` §8).

### 7.1 The Public Contract
The only authored surface that user-facing code may consume. It declares the app handle with a minimal high-level interface — create, `start(config_path)`, `stop()`, `status()` — and consumes the generated types re-export (Section 7.6), which assembles the user-facing type surfaces from systems so user code can refer to domain types (a model handle, cache stats) without any system surface being on its path. Its error-code set covers app-level lifecycle failures: config not found, config invalid, system init failed, already running, not running. Project-specific status detail (e.g. which model is active) is surfaced through events observed by the app implementation and mapped into generic status fields, or defined as project-specific extensions in `project_understanding.md`. The architecture's status shape stays domain-free. (C++23: `cpp23_tech_spec.md` §8.)

### 7.2 The Hidden Implementation
Implements the public contract. This artifact is not on any public consumption path; it is compiled into the final executable but its source is invisible to user code. It does the wiring once at startup, then orchestrates only through the bus:

- **startup:** load the top-level config; create the bus (in-process by default, transport selected per-system from config); create all systems declared in config; wire systems to the bus; initialize each system with its own config path plus that system's user-override section (§8.3) — any rejection aborts startup here (startup is synchronous, §5.7); start all systems; send initial commands via the bus. From here: observe and orchestrate ONLY via the bus.
- **shutdown:** let the message loop drain (§2.2: lifecycle calls run after it drains); call `stop()` directly on each system in reverse initialization order — the §2.2/§5.7 lifecycle exception; there is no Stop command: shutdown is not bus-mediated; destroy systems in reverse initialization order.
- **status:** subscribe to health/monitoring events on the bus and aggregate them into a high-level summary — never reach into systems.

(C++23: `cpp23_tech_spec.md` §8.)

### 7.3 The User-Written Entry Point
Lives at the top-level `app/` directory (not under `src/`). This is the user's file — they own it. It consumes only the public contract and does nothing but create the app and call `start()`.

That is the entire user-facing application. Everything else is internal.

### 7.4 Why this split
| Artifact | Owned by | Consumes | Purpose |
|---|---|---|---|
| public contract | The architecture (the contract) | core facilities + isolated error-value primitive + generated types re-export | Declares the user-facing API. Stable across refactors. |
| generated types re-export | The build (from user-facing systems' shared-type surfaces) | core facilities + isolated error-value primitive only (enforced) | Re-exports user-facing system types to user code without exposing the internal surface or other base libs. |
| hidden implementation | The architecture team (internal) | public contract + system behavior surfaces + base lib surfaces | Implements the API. Refactors freely without affecting user code. |
| user entry point | The user | only the public contract | The user's entry point. Adding a system never requires changing it. |

Good — adding a new system is contained:

- If the system exports user-facing types (obeying §7.6's strict isolation rule), add its shared-types surface to the generation list (§7.6).
- Add the system's wiring to the hidden implementation.
- The user entry point does not change.

Bad — adding a system requires editing user code:

```text
// user entry point — user shouldn't have to touch this when a system is added
agent_system = AgentSystem(bus)
app.add_system("agents", agent_system)
// This couples user code to the existence of a specific system.
```

### 7.5 Enforcement
The split is enforced physically, by construction — never by convention (`base_tech_spec.md` §6). The language spec names the physical roots and the enforcement mechanism (C++23: build include-path scoping plus header generation — `cpp23_tech_spec.md` §8.6). The rule this spec fixes:

- The user entry point's build target sees only the public surface, the generated types root, and (where the language spec requires it for the shared error-value type, §2.7) the isolated error-value primitive surface. Because each base lib exposes its own isolated surface, exposing the error-value primitive never leaks the event bus, config library, or any other base lib. The user target never sees the internal surface.
- The hidden implementation's build target has private access to the internal surface and all base-lib/system surfaces.
- Any attempt to consume an internal surface or another base lib from user code fails at compile time with a clear "not found" error — the surface is simply not on the path.

### 7.6 Generating the Types Re-Export
The public contract must re-export user-facing system types without exposing internal surfaces or internal base libraries to user code. This is solved with a build-time generated artifact: a list names the user-facing type surfaces (systems' shared-type surfaces); a build step assembles them into one generated types surface, which is added to the user's target alongside the public surface and the isolated error-value primitive surface. The concrete generation recipe is the language spec's (C++23: `cpp23_tech_spec.md` §8.5).

Rules for every type surface listed in the user-facing re-export (the generation step fails loudly when violated):

- **Self-contained under strict isolation:** consume only the language's standard facilities plus the shared error-value primitive surface (§2.7's single base-lib exception, so the error alias belongs alongside its code enum). Never consume another system's surface; never consume any other base-lib surface (such as the config library's error surface). Any shared-type surface that aliases another base lib's types stays internal-only and must never enter the generation list (§6.3).
- **Types and compile-time helpers only** — no functions with external linkage, no static state.
- **Stage 3+ serialization:** if the owning system targets Stage 3+, its payload types must satisfy §5.8.
- **Named self-containment guards preserved:** guards are kept exactly as authored — never stripped. The generated copy must be able to coexist with the original in one consumer unit, and stripped guards turn that into a redefinition wall; the generation step fails loudly on a listed surface that lacks one or consumes a forbidden surface.
- **Regeneration and dependency wiring:** the generated artifact is regenerated whenever a listed source or the generation list/script changes, and is dependency-wired — nothing may compile against it before it exists (`base_tech_spec.md` §6).

**Fallback (no codegen — explicit deviation from `base_tech_spec.md` §6).** A small project may opt out of code generation by having the public contract consume the user-facing type surfaces directly and exposing the internal surface publicly to the app implementation. Because `base_tech_spec.md` §6 mandates that the user/internal split is *enforced by construction, not convention*, choosing this fallback is a **deliberate, opt-in deviation** (`base_tech_spec.md` Intro): it must be explicitly recorded with its rationale in `project_understanding.md`, acknowledging that the "user code cannot consume system surfaces" guarantee degrades from a compile-time error to convention. The generated approach is the default.

## 8. Configuration Architecture
### 8.1 Three Tiers
| Tier | File | Owner | Can set |
|---|---|---|---|
| 0 — Code defaults | (none — in system source) | System developers | Baseline values for every field |
| 1 — System config | `config/systems/<name>.json` | System developers | Every field in the system's schema |
| 2 — User overrides | `config/user.config.json` | The app user | Only fields the system has explicitly marked `user_override` |

Resolution order: code default → system config → user override. There is no app-level override of system fields — the app only knows paths.

Tier 1 files ship with the application but are developer-owned: they document every knob, including internal ones (`worker_threads`, `socket_backlog`) that app users must never touch. Tier 2 is the only file an app user edits.

Each system's Tier 1 schema declares field metadata — most importantly, whether each field is `hot-swappable` or `requires_restart` (§8.4) — alongside `config/systems/<name>.json`. **Validation ownership is single-pointed: the system owns its config contract** — fields, types, defaults, the `user_override` whitelist, and the metadata above are all declared in its schema — and is its only enforcer, at `initialize()` and at every later application of a value (§8.3). The config system parses, extracts, diffs, and routes; it never interprets values or decides validity.

### 8.2 App INIT Config (`config/app.config.json`)

```json
{
  "app": {
    "name": "app-name",
    "version": "0.1.0",
    "log_level": "info",
    "data_dir": "./data",
    "user_config": "config/user.config.json"
  },
  "systems": {
    "model":     { "config": "config/systems/model.json" },
    "cache":     { "config": "config/systems/cache.json" },
    "transport": { "config": "config/systems/transport.json" }
  }
}
```

No server block — ports and hosts belong to the transport system's config (Tier 1, or user-overridable per its schema).

### 8.3 User Override Flow
Each system's config schema declares which fields are `"user_override": true`. The flow keeps systems in full control of their own validation — the config system routes, the system enforces:

1. `ConfigSystem` initializes first; parses `user.config.json` (generic JSON) and extracts each system's section.
2. Each system initializes from its Tier 1 file plus its section — the app hands the section over as opaque JSON text in `initialize()` (§6). The system reads, validates against its own schema, and applies defaults and whitelisted overrides. Startup is synchronous (§5.7): no bus command is involved, because no message loop runs yet.
3. Validation is fail-loud at every application, startup or hot:
   - field is whitelisted (`user_override`) → apply over Tier 1 value
   - field is NOT whitelisted → emit `config.rejected` with the field name — fail loud, never ignore
4. Systems emit `config.loaded` / `config.rejected` events; a rejection aborts startup, reaching the app in the `initialize()` result.
5. The whitelist is not a startup-only filter: when `user.config.json` changes at runtime, the config system routes each system's changed fields as a `config.changed` diff (§8.4), and the system runs the same check — a non-whitelisted change is rejected with running values untouched.

Good — user changes what was exposed to them:

```json
// config/user.config.json — transport schema marks host/port/max_request_body as user_override
{ "transport": { "port": 9090 } }
```

Bad — user reaches for an internal knob; startup fails with a precise error:

```json
{ "transport": { "worker_threads": 32 } }
// → config.rejected: "transport.worker_threads is not user-overridable"
// (silently ignoring it would be worse — the user would believe it took effect)
```

Projects with no user-facing configuration may omit Tier 2 entirely.

### 8.4 Hot Reload — Field-Level Diff

The config system maintains the last-applied parsed config per system in memory. When a watched file changes (or, if the project supports it, a manual signal is received) on either tier, the config system:

1. Re-parses the changed file.
2. Walks both the old and new parsed trees leaf-by-leaf.
3. Computes a field-level diff — a list of `{system, field_path, old_value, new_value}` tuples, containing only fields whose values actually changed.
4. Publishes `config.changed` carrying the diff (not the full file).

Each system subscribes to `config.changed` filtered to its own name and reacts only to its changed fields. Most systems hot-swap the changed value in place with no broader state change. For fields the system's schema has marked `requires_restart: true`, the system emits a `config.requires_restart` event with the field list, and the app decides whether to unload and reload that system.

Byte-level comparison (e.g. XOR) is not used — it would tell us the file changed, not which field, and the field identity is required to route the change correctly.

A change that fails the owning system's validation — schema failure or a non-whitelisted user field (§8.3) — is rejected by that system: it publishes `config.rejected` naming the field, and running values stay untouched.

**Field metadata — `requires_restart`.** Each system's Tier 1 schema marks every field as either `hot-swappable` (default) or `requires_restart: true`. Hot-swappable fields can be applied to the running system without broader state change; `requires_restart` fields cannot be hot-applied and must escalate via `config.requires_restart`. The marker is part of the schema convention declared alongside `config/systems/<name>.json` and is enforced by the owning system wherever a value is applied (§8.3).

## 9. Graph Execution Model
Two levels of graph execution operate at different scales.

### 9.1 System Orchestration Graph (Macro)
When a request arrives, it traverses a directed graph of systems via bus commands/events. The exact topology is domain-specific, but the shape is always: an entry system receives the request, emits an event, and downstream systems react.

Domain-agnostic example — an e-commerce order flow:

```text
[HTTP Request: POST /orders]
        │
        ▼
┌────────────────┐
│ API Transport  │ ── Event: request.received
└───────┬────────┘
        ▼
┌────────────────┐
│ Order System   │ ── Event: order.created ──┐
└───────┬────────┘                           │
        │                                    ▼
        │                         ┌────────────────┐
        │                         │ Payment Sys    │ ── Command: ProcessPayment
        │                         └───────┬────────┘
        │                                 ▼
        │                         ┌────────────────┐
        │                         │ Payment.event  │ ── Event: payment.completed
        │                         └───────┬────────┘
        ▼                                 │
┌────────────────┐                        ▼
│ Order System   │ ◀── reacts to payment.completed, marks order paid
└───────┬────────┘
        ▼
┌────────────────┐
│ Notification   │ ── also subscribed to payment.completed, sends receipt
│ System         │
└────────────────┘
```

No system knows about the others. Each subscribes to events it cares about.

### 9.2 Pipeline Graph (Micro)
Within a system, processing may follow its own DAG. The shape below is generic — the specific pipeline for any system is project-specific and documented in `project_understanding.md`.

Domain-agnostic example — a payment processing pipeline (micro):

```text
[Payment Request]
     │
     ▼
┌──────────────┐
│ Validate     │
└──────┬───────┘
       ▼
┌──────────────┐     ┌──────────────┐
│ Check Risk   │────▶│ Hold for     │ (high risk)
└──────┬───────┘     │ Review       │
       │ (low risk)  └──────────────┘
       ▼
┌──────────────┐
│ Charge Card  │
└──────┬───────┘
       ▼
┌──────────────┐
│ Settle       │
└──────┬───────┘
       ▼
[Payment Completed]
```

Only the micro graph is declarative: a system's internal pipeline shape lives in its own config, the graph base library provides the executor, the system registers its nodes, and the topology is loaded at startup. The macro graph is **never** configured: it emerges from what each system subscribes to (§9.1), and a configured orchestration topology would be exactly the cross-system coupling this architecture forbids.

## 10. Policy Framework
Policies are pluggable strategies that a system can use to change behavior without modifying its core logic. Systems own their policies. There is no global `system_policy` — each system declares the policy dimensions relevant to its responsibility.

### 10.1 Example policy dimensions (per system, across domains)
| System | Policy | Description | Good Default |
|---|---|---|---|
| Cache | Eviction | Which entries to remove when memory is full | LRU |
| Cache | Compaction | When/how to shrink existing caches | Compact when >80% capacity |
| Cache | Response TTL | How long to keep response cache entries | 30 minutes |
| Model | Loading | Eager (startup), Lazy (first request), On-demand | Eager for default, Lazy for others |
| Model | Memory Release | When to release: Never, LRU, Threshold | Threshold |
| Payment | Risk Threshold | Above what amount to hold for review | $500 |
| Payment | Retry Strategy | How many times to retry a failed charge | 3 with exponential backoff |
| Auth | Token TTL | How long a session token is valid | 24 hours |
| Auth | Failed Login Lockout | After N failed attempts, lock account | 5 attempts → 15 min lockout |
| Scheduling | Request Priority | FIFO, priority-based, weighted fair queuing | FIFO |
| Scheduling | Batching | Single request, continuous batching | Single request |

### 10.2 Policy Implementation Pattern

The pattern's shape: **a policy is data** — a small value that answers a fixed question (which victim to evict, when to release memory, how long a token stays valid, how many retries and how spaced) — and **one engine applies it**. A system holds its policy values and queries them at its decision points; swapping a policy replaces the value, never the system's code. The concrete pattern (the language's idiom for pluggable strategies — interfaces, wiring, type constraints) is the language spec's (C++23: `cpp23_tech_spec.md` §2 — Concepts, e.g. a `Policy` concept).

Good — policy is pluggable, system core unchanged:

```text
cache.eviction_policy = LRU
// later, swap for a different policy without touching the cache system's code
cache.eviction_policy = Priority
```

Bad — policy is hardcoded in the system:

```text
// inside the cache system's evict path
if entries.size > capacity:
    # hardcoded LRU logic — to change it you must rewrite the cache system
```

Domain-agnostic example — auth system's password policy:

```text
auth.password_policy = StrongPassword   // min 12 chars, upper+lower+digits+symbols
auth.password_policy = RelaxedPassword  // min 8 chars, no complexity — a low-security internal tool
// AuthSystem code is unchanged; only the policy value differs.
```

## 11. Error Handling Strategy
### 11.1 Errors as Values, With Optional Context
Every fallible operation returns an error value in the §2.7 shape — a strongly typed record carrying a code plus an optional message and source. Nullable results use a distinct nullable notion, never an error. Exceptions are reserved for truly exceptional, unrecoverable situations and never cross system boundaries. The error type's concrete form is the language spec's (C++23: `Error<Code>` over `std::expected` — `cpp23_tech_spec.md` §6).

Good — error value pinpoints the failure:

```text
Failure: { code = FileNotFound,
           message = "config/systems/model.json: missing 'path' field",
           source  = "ModelSystem::initialize" }
```

Bad — bare code, no context:

```text
Failure: FileNotFound
// Was it the config file? The model file? Caller can't tell.
```

Domain-agnostic example — payment failure:

```text
Failure: { code = CardDeclined,
           message = "issuer returned code 51 - insufficient funds",
           source  = "PaymentSystem::charge_card" }
```

Good — errors as values, caller decides:

```text
result = process_payment(req)
if result ok:  use(result.value)
else:          log_error(result.error)
               emit_failure_event(result.error, correlation_id)
```

Bad — exceptions for expected failures:

```text
load_model(config) -> LoadedModel     // throws on failure
```

### 11.2 Error Propagation Through the Bus
When a system encounters an error during command handling, it emits a failure event with the matching `correlation_id` and its §11.3 severity class:

```text
Bus → Command: ProcessPayment (correlation_id="ord-42")
Payment System → error occurs
Payment System → Bus → Event: payment.failed {
    correlation_id: "ord-42",
    error: {
        code: "CARD_DECLINED",
        severity: "recoverable",
        message: "issuer returned code 51 - insufficient funds",
        source: "PaymentSystem::charge_card"
    }
}
Order System → receives payment.failed → marks order as failed, notifies user
```

### 11.3 Error Categories
Severity levels: **Recoverable** (retry or fallback possible), **Degraded** (service continues with reduced capability), **Fatal** (system must shut down).

Each system owns its own error types — a code enum in its shared-types surface plus the error-value alias over it (`ModelError`, `CacheError`, `PaymentError`, `AuthError`, … — catalogued per §6.3). Library-level error types are owned by their library: the config error type belongs to the config library and is aliased by consumers, never redefined (keeping any shared-type surface that aliases another base lib's error enum internal-only per §6.3 and §7.6). The error values are strongly typed records over those enums, never bare integers or strings.

Bad — exceptions crossing system boundaries:

```text
try process_payment(req)             // throws on failure
catch any: /* swallow — no correlation id, no recovery info */
```

## 12. Good vs Bad — Comprehensive Reference
**Application Layer**

| Good | Bad |
|---|---|
| user code calls the one entry point and nothing else | user code consumes system surfaces and wires each system manually |
| the user entry point is a handful of lines | the user entry point is pages of orchestration |
| status returns a high-level summary | the app polls individual systems for status |
| stop is one call: the app drains the loop and stops systems in reverse order (§5.7 lifecycle) | the entry point stops systems one by one, or a system is stopped mid-stream outside the lifecycle |
| adding a system never requires changing the user entry point | adding a system means rewriting the entry point |
| the app communicates with systems only via bus after startup | the app calls system behavior methods directly |
| the hidden implementation is the only place that knows system internals | user code directly constructs the bus and systems |

**System Design**

| Good | Bad |
|---|---|
| System subscribes to commands, emits events | System has public behavior methods called by app |
| System validates its own config at init (given its config path plus its opaque user-override section, §6, §8.3) | App parses/validates system config before passing fields |
| System handles its own errors, emits failure events | System throws exceptions that propagate to caller |
| New feature = new event handler or new internal module | New feature = modifying existing public methods |
| System reuses the base ring-buffer lib when ordered history is needed | System implements its own circular buffer from scratch |
| Third-party dep consumed by exactly one system | Multiple systems consume the same third-party surface directly |
| Per-system target deployment stage declared at planning time | Assume every system must reach Stage 5 (distributed) |
| Handlers offload long work and publish completion (§5.7) | Handler blocks its system's worker thread for seconds |
| Stage-3+ system's payloads are owning, serializable types (§5.8) | Non-owning view payloads on a system targeted for IPC |

**Communication**

| Good | Bad |
|---|---|
| `model.loaded` (past tense, descriptive) | `do_load` (imperative — that's a command) |
| `LoadModel` command with typed payload | `SendCommand("load", raw blob)` |
| Correlation IDs for request/response | Synchronous blocking calls between systems |
| Event payload is a typed payload | Event payload is an untyped blob |
| Ring buffer for ordered, bounded history | Unbounded container that grows forever |
| Payment system publishes `payment.completed`; order & notification react | Payment calls order and notification directly |

**Error Handling**

| Good | Bad |
|---|---|
| error value: code + optional message + source | bare error code, no context |
| error value with source pinpoints failure location | same error code returned from 5 different call sites |
| error events with correlation ID and severity | exceptions crossing system boundaries |
| caller checks the error value and decides | caller swallows a failure |

**Configuration**

| Good | Bad |
|---|---|
| App INIT file → system config files → user overrides (§8.1) | One giant config file for everything |
| System validates its own config | App validates config for all systems |
| Defaults in code (Tier 0), overridden by config | Required fields with no defaults (breaks if missing) |
| `user.config` sets only whitelisted (`user_override`) fields | `user.config` sets internal knobs — rejected loudly at load |
| Hot reload publishes `config.changed` with a field-level diff; systems react only to changed fields | Hot reload re-applies the whole file (or restarts the process) |
| `requires_restart` fields escalate via `config.requires_restart` event | System silently ignores a field it can't hot-swap |

**Reusable Libraries**

| Good | Bad |
|---|---|
| Scan both `$WS_ROOT` and live GitHub orgs (`gh repo list ws-base-libs`, `ws-workspaces`, `ws-sandboxes`) by capability and language across both `<language>`-suffixed and legacy un-suffixed repos before creating any new base lib (§14.1 Step 0) | Create a new base lib that duplicates an existing or legacy repo |
| Reuse the base ring-buffer library | Hand-roll a size-limited queue in each system |
| Systems use base libs as tools, like third-party libs | Systems treat base libs as project-internal code to modify |
| Extend a base lib via standalone clone → branch → PR (preferred) or recorded branch-ref in the authoritative manifest | Copy-paste base lib code into a system, or edit `$WS_ROOT/ws-libs/` directly |
| Use a well-tested third-party lib when one exists | Write your own HTTP server / config parser when well-tested ones exist |
| Create a base lib in a standalone workshop outside `<project-root>/`, promote to `ws-base-libs` at first use, consume via the authoritative manifest (`deps.json` + `$WS_ROOT/ws-libs/` or native lockfile + `$WS_ROOT/ws-cache/`) | Consume a base lib directly from a workshop inside the project build, or copy dependencies into the source tree |
| Unpromoted workshop repos never appear in any manifest or project build | Systems consume surfaces out of a workshop clone mid-development |

## 13. Project Dependencies — `deps.json` & Authoritative Manifests

Realizes `base_tech_spec.md` §3 & §8 (**one authoritative manifest per dependency**; dependencies are never copied into a project's source tree; anything not declared in its authoritative manifest does not exist):

- **Unmanaged / source-linked ecosystems** (e.g. C++23, C) and **cross-language or non-registry assets** declare all third-party dependencies and consumed `ws-*` base libs in `deps.json` at the project root, with pinned refs hydrated into `$WS_ROOT/ws-libs/` by `$WS_ROOT/ws-tools/sync`.
- **Managed-ecosystem languages** (e.g. Go `go.mod`/`go.sum`, TypeScript `package.json` + lockfile, Python `pyproject.toml` + lockfile) use their native lockfile-backed manifest as the sole authoritative manifest for all dependencies in that language (both third-party packages and `ws-*-<language>` base libs published as native tagged modules/packages), with shared machine caches rooted under `$WS_ROOT/ws-cache/`. Never duplicate a pin across two files.
- **Multi-language project index:** in multi-language projects, root `deps.json` also carries an optional top-level `native_manifests` map referencing each companion language's native manifest path without duplicating its pins, so `$WS_ROOT/ws-tools/sync` stays the single hydration entry point and phase-gate lifecycle reviews (§14.4) have one starting point.

`deps.json` is build-time only — it has no runtime counterpart and no relationship to the `config/` runtime hierarchy (Section 8). How each build consumes its manifest is the language spec's (C++23: `cpp23_tech_spec.md` §10).

### 13.1 The file
```json
{
  "third_party": {
    "dir": "$WS_ROOT/ws-libs",
    "search_paths": [],
    "external_libs": {
      "ws-error":        { "type": "git", "url": "https://github.com/ws-base-libs/ws-error",        "ref": "v1.0.0" },
      "ws-eventbus":     { "type": "git", "url": "https://github.com/ws-base-libs/ws-eventbus",     "ref": "v1.0.0" },
      "ws-logger-cpp23": { "type": "git", "url": "https://github.com/ws-base-libs/ws-logger-cpp23", "ref": "v1.0.0" },
      "ws-command":      { "type": "git", "url": "https://github.com/ws-base-libs/ws-command",      "ref": "project-x-ext" }
    },
    "downloaded_libs": {
      "example-json-lib": { "type": "fetchcontent", "url": "https://example.org/example-json-lib", "tag": "v1.2.3" },
      "example-log-lib":  { "type": "fetchcontent", "url": "https://example.org/example-log-lib",  "tag": "v2.0.1" },
      "example-http-lib": { "type": "fetchcontent", "url": "https://example.org/example-http-lib", "tag": "v0.15.3" },
      "example-test-lib": { "type": "fetchcontent", "url": "https://example.org/example-test-lib", "tag": "v1.4.0" }
    },
    "system_packages": {
      "example-crypto-lib": {
        "package": "example-crypto-lib",
        "fallback": {
          "type": "fetchcontent",
          "url": "https://example.org/example-crypto-lib",
          "tag": "v3.2.0"
        }
      }
    }
  },
  "native_manifests": {
    "ui": "ui/package.json"
  }
}
```

No comments — this file is strict JSON, validated against `schemas/deps.schema.json` at configure time. Invalid configs fail fast with a precise error pointing at the offending field. Field reference:

| Field | Values / type | Meaning |
|---|---|---|
| `third_party` (top-level key) | object | Historical manifest root key for unmanaged/source-linked deps; does **not** imply an in-tree `third_party/` directory |
| `third_party.dir` | path / `$WS_ROOT/ws-libs` | Logical cache location where `$WS_ROOT/ws-tools/sync` materialises pinned deps (never copied into the project source tree) |
| `third_party.search_paths` | path[] | Optional build-host search prefixes appended to the build's package-search path (the sole place build-host absolute paths are permitted, §16.3; builds skip missing host paths gracefully and honor local overrides) |
| `third_party.external_libs` / `third_party.downloaded_libs` | map of entry | `type` ∈ `git \| fetchcontent`; requires `url` and **exactly one** of `ref` or `tag` (pinned tag, commit SHA, or recorded extension branch). Git submodules are disallowed because they check dependencies out inside the project source tree, contradicting `base_tech_spec.md` §3 |
| `third_party.system_packages` | map of entry | `package` (system lookup), optional `version` and `components`, optional `fallback` (`{ "type": "git" \| "fetchcontent", "url": "...", "ref" \| "tag": "..." }`) |
| `native_manifests` *(optional top-level key, sibling to `third_party`)* | `map<string, path>` | Maps each companion surface/ecosystem name (e.g. `"ui"`, `"api"`, `"tools"`) to its project-root-relative native lockfile-backed manifest path (e.g. `"ui/package.json"`, `"api/go.mod"`, `"tools/pyproject.toml"`) without duplicating pins (`base_tech_spec.md` §3 & §8) |

Entry rules:

- **`git` / `fetchcontent`** — materialised into `$WS_ROOT/ws-libs/` by `$WS_ROOT/ws-tools/sync` at the pinned `ref` or `tag` (and into the disposable build directory in clean CI environments when `$WS_ROOT/ws-libs/` is not pre-populated — never into the project source tree). This is the consumption path for unmanaged-ecosystem base libs and third-party source libs alike.
- **Workshop rule** — `deps.json` (and every native manifest) lists only consumed, promoted libraries. A lib under development or modification in a standalone workshop outside `<project-root>/` (Section 14.3) never appears here: there is no workshop consumption path, no `type: local`, and no include-dir override. The lib enters the authoritative manifest at the moment of promotion and leaves only if retired.
- **Pin policy** — ref pins (tags/commits) change only via a deliberate manifest commit/PR that updates the authoritative manifest and re-runs CI. Branch refs are permitted only for project-extension branches and must be listed with rationale in `project_understanding.md`'s branch-ref register.

### 13.2 How the Build Consumes It
`$WS_ROOT/ws-tools/sync` hydrates every pinned entry in `deps.json` into `$WS_ROOT/ws-libs/` (and delegates `native_manifests` to their respective native package managers using `$WS_ROOT/ws-cache/`). At configure time, each unmanaged-ecosystem build validates `deps.json`, verifies and links its synced entries from `$WS_ROOT/ws-libs/` (failing loudly to run `$WS_ROOT/ws-tools/sync` if missing on local/container builds, or materialising into the disposable build dir in clean CI — never into the project source tree), skips non-existent host `search_paths` gracefully, and ignores foreign-ecosystem `native_manifests` entries. The concrete consumption mechanics are the language spec's (C++23: `cpp23_tech_spec.md` §10). This spec fixes only the manifest's content, discipline, and validation.

### 13.3 How agents use it
When a coding agent (or developer) needs a library for this project:

1. Read the language's authoritative manifest first (`deps.json` for unmanaged/source-linked languages; the native lockfile-backed manifest for managed languages). If the lib is already listed, it is accounted for — use it as the manifest describes (its build target name is fixed by the language spec's convention).
2. If not listed, consult `docs/project_understanding.md` — its third-party library catalog. If listed there, add the pinned entry to the authoritative manifest and run `$WS_ROOT/ws-tools/sync` (or the native lockfile update).
3. If still not listed, follow the decision tree in Section 14.

Good — agent reads the manifest before adding a dependency:

```text
Agent needs an HTTP client.
Agent reads deps.json → sees one listed under downloaded_libs.
Agent uses the existing entry and its build target.
```

Bad — agent adds a new dependency without checking:

```text
Agent declares a second HTTP client directly in the build, bypassing the manifest.
# Now the project has two HTTP clients — for no good reason.
```

## 14. Third-Party and Base Library Strategy
### 14.1 Decision Tree

Realizes `base_tech_spec.md` §8 (including the two mandatory live GitHub org inventory checkpoints):

```text
For each capability needed:

0. Does the capability already exist in OUR OWN libs?
   Check BOTH local $WS_ROOT AND the live GitHub organisations
   (local $WS_ROOT is only a per-machine synced cache — never assume it
   shows repos created for other projects):
     (a) $WS_ROOT/{ws-libs,ws-workspaces,ws-sandboxes} and this project's
         authoritative manifest(s)
     (b) live GitHub orgs: `gh repo list ws-base-libs`, `ws-workspaces`,
         and `ws-sandboxes` — matching by CAPABILITY AND LANGUAGE across
         both `<language>`-suffixed names (`ws-<name>-<language>`) and
         legacy un-suffixed repos (e.g. `ws-eventbus` vs `ws-bus-cpp23`)
   → YES (fits): use it via the authoritative manifest.
   → YES (close): extend it upstream in a standalone clone (branch, test,
                  PR preferred; or recorded branch-ref — §14.3).
   → NO: step 1.

1. Does a commonly used, well-tested third-party library exist?
   → YES: Use it. Don't reinvent. Record in the authoritative manifest.
   → NO: step 2.

2. Does this project have a constraint against a specific existing library
   (licensing, security, maintainership)? Constraints are recorded in
   `project_understanding.md`'s library constraints register — check there.
   → YES: Create a custom base library; record the constraint alongside it.
   → NO: step 3.

3. Is the capability a general-purpose reusable primitive?
   → YES: Create a custom base library with docs and tests (after passing
          the mandatory inventory checkpoint below).
   → NO: Implement directly in the system.
```

**Two mandatory inventory checkpoints (`base_tech_spec.md` §8):**

1. **Once during project planning** — before `docs/project_understanding.md` or `docs/project_plan.md` schedules any base-lib, workspace, or sandbox creation, run Step 0 across `$WS_ROOT` and all three live GitHub orgs (`ws-base-libs`, `ws-workspaces`, `ws-sandboxes`). Record the reuse / extend / create inventory in `docs/spec_selection.md` and ratify it in `docs/project_understanding.md`.
2. **Before creating any base library mid-project** — whenever a new reusable capability surfaces after planning, re-run the `$WS_ROOT` + GitHub org scan, audit any existing sibling or legacy repo, present the reuse / extend / create recommendation, and obtain **explicit lead sign-off** before creating a standalone workshop copy or requesting a new repository.

Good — follow the decision tree:

- HTTP server needed → check `$WS_ROOT` + `ws-base-libs` (none) → a well-tested third-party HTTP lib exists → use it. Add to the authoritative manifest.
- Ring buffer needed → check `$WS_ROOT` + `ws-base-libs` → none in this language → no common standalone lib → obtain lead sign-off (if mid-project) and create a standalone ring-buffer base lib (`ws-ringbuffer-<language>`) in the workshop outside `<project-root>/`.
- Payment fraud detection needed → not a reusable primitive, very domain-specific → implement directly in the payment system.

Bad — ignore the decision tree:

- "Let me write my own HTTP server" — when a well-tested one already exists.
- "Let me create `ws-bus-cpp23`" — without running `gh repo list ws-base-libs`, duplicating legacy `ws-eventbus`.
- "Let me copy-paste a ring buffer into each system" — when a ring buffer could be a base lib.
- "Let me make a base lib for fraud detection" — when it's a one-off feature of the payment system.

### 14.2 External third-party libraries
Catalogued in `project_understanding.md`'s third-party library catalog. Not repeated here to keep this document domain-free. Consult that section for the canonical list of libraries, versions, and where each is used.

### 14.3 Base libraries created by this project
Catalogued in `project_understanding.md`'s base library catalog. Per `base_tech_spec.md` §8, a newly created base lib's repository name carries its language token when the capability can exist across languages (`ws-<name>-<language>`, e.g. `ws-logger-cpp23`, `ws-logger-go`); legacy un-suffixed repos already in `ws-base-libs` (such as `ws-error`, `ws-eventbus`, `ws-config`) keep their existing repo names and are reused or extended rather than duplicated. Each base library has a three-stage lifecycle: **creation in a standalone workshop repo → promotion at first use → consumption via the authoritative manifest**.

**Creation — standalone workshop (outside `<project-root>/`).** A new base lib is developed standalone in its own repository working copy in the working area outside the project's source tree — never committed inside the app repository — with the canonical layout (the language spec fixes the permanent include/layout convention — C++23: `cpp23_tech_spec.md` §11):

```text
ws-<name>-<language>/                  ← standalone workshop repo — never inside `<project-root>/`
├── <public surface>                   ← per the language spec's permanent convention
├── <implementation>                   ← the lib's implementation sources
├── <internal surfaces>                ← never consumable from outside the lib
├── tests/                             ← standalone, zero project deps
├── <standalone build manifest>        ← builds and tests the lib standalone
└── README.md
```

There is **no path from the workshop into the project build**: the project never includes a workshop directory, no target links against it, and no unpromoted lib appears in any dependency manifest. While in the workshop, the lib is built and tested **standalone** — its own build manifest, its own build directory, its own dependencies.

**Promotion — at first use.** The moment the project needs the lib, it is promoted: pushed to the `ws-base-libs` organisation as its own repository (`ws-base-libs/ws-<name>-<language>`, or the legacy repo name when extending an existing one — by the version-control sub-agent, Section 17.3), tagged (e.g. `v0.1.0`), declared with the pinned tag in the project's authoritative manifest (`deps.json` hydrated into `$WS_ROOT/ws-libs/` via `$WS_ROOT/ws-tools/sync` for unmanaged/source-linked ecosystems, or the native lockfile-backed manifest with `$WS_ROOT/ws-cache/` for managed ones), and consumed identically to any third-party lib. The hosted `ws-base-libs` repository is the single source of truth from the first consumed commit onward. Promotion is not deferred until "maturity": a lib that is good enough for this project to consume is good enough to live in its own repo.

**Modification — standalone clone again.** To change a base lib (ours, or an existing third-party lib that needs a project-specific extension): clone its repository into the working area (outside `<project-root>/` and outside read-only `$WS_ROOT/ws-libs/`), make the change on a branch, run the lib's standalone tests, then either:

- **Upstream it** — PR to the lib's main branch (preferred, benefits every consumer).
- **Branch it** — a project-specific branch on the lib's repo, consumed via a pinned branch ref in the authoritative manifest, with intent to upstream. Recorded in `project_understanding.md`'s branch-ref register.

Never copy-paste lib code into a system, never edit files inside `$WS_ROOT/ws-libs/` directly, and never consume an unpromoted workshop copy.

Every base library, at every stage of this lifecycle:

- Is self-contained and knows nothing about systems, the app, or the domain.
- Includes documentation: README with purpose, usage examples, API reference, extension points; interface comments explaining design decisions; unit tests.
- Keeps the layout above permanently, so consumers name the lib's public surface and build target identically across every version bump (the permanent spellings are the language spec's — C++23: `cpp23_tech_spec.md` §11).

### 14.4 Lib lifecycle reviews
Promotion timing is not a decision (it happens at first use, Section 14.3). What deserves periodic review is the health of the lib set — run **at every phase gate and before any release** (`base_tech_spec.md` §8):

- **Pin hygiene** — every manifest ref for our libs is a tag (or locked release), not a stale branch; version bumps worth taking are taken deliberately.
- **Branch-ref register** — every branch-ref extension still unmerged upstream is listed with rationale and PR status, or has been retired.
- **Continued justification** — a lib that never generalized beyond this project is a candidate to fold back into the system that uses it; a lib that outgrew the project is confirmed to live in its own repo with its own README and tests passing standalone.
- **Workshop hygiene** — no forgotten or orphaned standalone workshop clones left unpromoted or unmerged in the working area.

### 14.5 Project Bootstrap Order
A new project using this architecture proceeds in this order (reflected in the project's phased plan; on a fresh machine, Phase 0 bootstraps `$WS_ROOT`, `$WS_ROOT/ws-tools/sync`, and the GitHub organisations `ws-base-libs`, `ws-sandboxes`, and `ws-workspaces` per `base_tech_spec.md` §3):

1. **Scaffold** — repo, build tooling (presets and task scripts per the language spec, §3.1), authoritative manifest(s) (`deps.json` + schema validation, plus native manifests where applicable), directory skeleton.
2. **First-needed base libs** — at minimum the error-value and communication libs (the error type first, then the bus and config libs), since every system depends on them; others are created when first needed, never upfront. Apply §14.1 Step 0 first — reuse or extend existing repos in `ws-base-libs` wherever they fit; any newly created lib is built in a standalone workshop outside `<project-root>/` and promoted to `ws-base-libs` at first use (Section 14.3).
3. **Implement systems** — each consuming the promoted libs via the authoritative manifest (`$WS_ROOT/ws-libs/` or `$WS_ROOT/ws-cache/`) like any third-party dependency, with tests per `testing_spec.md` / `project_plan.md`.
4. **Implement the app layer** — its four artifacts (§7).

## 15. Agent Workflow (optional)
This section applies only when AI coding agents participate in building the project. If they do, the project must maintain `docs/agent_workflow.md`, which defines the specifics (prompting conventions, review gates, escalation to a human). The universal minimums:

- **Reading order before any code change (main agent at planning time):** the assembled spec set (`docs/base_tech_spec.md` → language spec(s) → `docs/system_architecture_spec.md` + matched companions) → `docs/project_understanding.md` → `docs/project_plan.md` (the task) → `docs/testing_spec.md`. (Per §16.4, sub-agents do not read these — only the main agent does. Sub-agents receive a self-contained brief.)
- **Dependencies:** read the authoritative manifest (`deps.json` or native manifest) first (Section 13.3). Never add an ad-hoc dependency declaration that duplicates an existing manifest entry.
- **Change scope:** a change stays within one layer unless the task explicitly spans layers; layer-boundary violations are escalated, not improvised.
- **Version control:** when agents participate, all `git` and `gh` operations are centralised in the version-control sub-agent (Section 17); code-writing sub-agents never commit.
- **Verification:** the task's minimum tests from `docs/project_plan.md` must pass before a change is considered done (see §16.8 for the four-gate model).

Everything agent-specific lives in `docs/agent_workflow.md`, and everything git-specific lives in `docs/git_workflow.md` — not here.

## 16. Project Plan & Task Decomposition

`project_plan.md` is the source of truth for what gets built, in what order, and how each piece is verified. This section defines the standard that plan follows — the decomposition shape, the brief template, the sizing rules, the gates, and the execution model. The plan itself is a per-project artefact (see §0); the rules in this section are universal and apply to **every project, agent-built or human-built**. The mechanics are described in agent terms (sub-agents, briefs as prompts); §16.10 gives the direct human-team mapping. A project may mix modes — some tasks agent-executed, some human-executed — without changing the plan's structure.

### 16.1 Why structured decomposition

Projects fail at scale not because the code is bad but because the work is uncoordinated. A project big enough to need many hands — people building different parts at different times, joining mid-stream, reviewing each other's work, resuming after months away — cannot rely on any one participant holding the whole design in their head. A well-structured plan externalizes what would otherwise live in heads: explicit decomposition (Phase → Stage → Task), explicit dependencies, explicit verification per unit, explicit file surfaces. With that written down, work can be parallelized without collisions, handed over without archaeology, reviewed gate by gate, and audited after the fact. This holds identically for human teams and AI agents — the plan is the coordination mechanism that lets any contributor execute one small piece correctly without knowing the rest of the project.

For AI coding agents there is a second, sharper reason: the agent's context window is finite, KV-cache compression slides earlier context out of attention, and conversation history grows too large to reason about. Even when the model can technically hold the full transcript, accuracy degrades as it grows: facts get blurred, earlier decisions are quietly re-litigated, and small inconsistencies compound into architectural drift. The remedy is the same written plan, with one addition — the executing agent cannot be handed "the plan so far" and expected to find its place; it must receive a self-contained brief (§16.4).

In both cases the plan serves the same purpose the rest of this document's separations serve: boundaries keep each participant's job small enough to be reliable. The plan is the boundary between "knowing the project" (the planner's job) and "executing one piece of it" (a contributor's job — human or agent).

### 16.2 Three-level hierarchy: Phase → Stage → Task

The plan is structured in three levels. Each level has a different purpose and a different reader.

**Phase** — a major milestone of the project, validated end-to-end by a phase gate (§16.8). A phase corresponds to one row in the project understanding's phased-plan table. Phases are sequential; no two phases run in parallel. A phase is the unit of user-visible progress: when a phase closes, the user gets something they can run and review. Phases are the right granularity for the user and the planner; executors (sub-agents or contributors) do not see phases as a unit of work.

**Stage** — a sub-unit of a phase, validated by a stage gate (§16.8). A stage groups tasks that share a goal — "build the config base lib", "implement the model system", "wire the cache into the pipeline". A stage carries a **stage brief** (§16.5) that holds the context shared by every task in the stage. Tasks within a stage are mostly serial, occasionally parallel where the file-surface analysis (§16.6) shows it is safe. Stages are the right granularity for the planner and for tracking dependencies across tasks.

**Task** — a single piece of work an executor (a sub-agent, or a contributor on a human team) can complete and self-verify in one run. A task carries a **task brief** (§16.5) that is fully self-contained: the executor receives the brief as its entire prompt and needs no other context. Tasks are sized so they neither require the executor to know the whole project nor require it to modify existing code to grow it (§16.6). Tasks are the only unit an executor sees.

### 16.3 Where the docs live; paths are relative to project root

**The project root is the app.** The root directory is named after the app, and the app's GitHub repository begins at this root: the repository carries the project's name, cloning it yields `<project-root>` directly — the `docs/`, `src/`, and the rest of the layout below, with no wrapper directory in between — and the on-disk folder name, the repo name, and the app name are one and the same object. Which GitHub home each repo type gets — the lead's own account for an app, `ws-base-libs` for a base lib, `ws-sandboxes` for a sandbox, `ws-workspaces` for a containerized workspace — and how they materialise under `$WS_ROOT` are fixed by §17.2 and `base_tech_spec.md` §3.

Every planning artefact lives under `docs/`, relative to the project root. The directory is canonical; agents and humans find every written artefact there. The layout:

```text
<project-root>/
├── docs/
│   ├── spec_selection.md                # spec-assembly record + planning reuse/extend/create inventory (§0, §14.1)
│   ├── base_tech_spec.md                # 1a — base spec — language-agnostic shared ideas
│   ├── <language>_tech_spec.md          # 1b — language spec(s), one per language
│   ├── system_architecture_spec.md      # 1c — this document — universal architecture
│   ├── web_ui_tech_spec.md              # 1c — UI companion (only when a browser UI is in scope)
│   ├── project_understanding.md         # 2 — idea, features, per-system decisions, toolchain answers, error catalog
│   ├── testing_spec.md                  # 3 — when to test, how to test, CI gates (per project)
│   ├── git_workflow.md                  # 4 — git/GitHub conventions (per project; required with agents — §17)
│   ├── project_plan.md                  # 5 — phased plan with stage + task briefs
│   ├── agent_workflow.md                # 6 — agent-specific conventions (optional, per project)
│   ├── api_projection.md                # optional — browser API projection, when the UI companion's D10(b) applies
│   └── worklog.md                       # 7 — append-only execution log, one entry per Task ID
├── app/                                 # user-written entry point (§7.3)
├── src/
├── tests/
├── schemas/                             # schema files, e.g. deps.schema.json (§13.1)
├── config/
├── tmp/                                 # ephemeral agent working files — gitignored, never a deliverable
│   ├── handoff/                         # handoff files (§16.10): tmp/handoff/<task-id>.md
│   └── scratchpad/                      # planning scratchpads (§0.1): tmp/scratchpad/planning/<doc>.md
├── deps.json                            # authoritative manifest / multi-language hydration index (§13)
└── README.md
```

Language specs add their own build and include roots to this layout (C++23: `include/`, `cmake/`, `scripts/`, `CMakeLists.txt`, `CMakePresets.json`; `cpp23_tech_spec.md` §12), and matched companion specs add their own top-level directories when in scope (e.g. `ui/` owned by `web_ui_tech_spec.md`, `hardware/` owned by `hardware_tech_spec.md`). External dependencies are **never** stored inside `<project-root>/` — they live under `$WS_ROOT/ws-libs/` or `$WS_ROOT/ws-cache/` (§13). Standalone base-lib and sandbox workshops live outside `<project-root>/` (§14.3, §18), and shared component documents (datasheets, reference manuals) live in `$WS_ROOT/ws-docs/` tracked by reference (`base_tech_spec.md` §3).

**Absolute paths are forbidden in the spec, in the plan, and in any brief.** Every path is relative to the project root (or uses `$WS_ROOT` when referring to the shared local workspace root). A path like `src/app/` means `<project-root>/src/app/`; a path like `docs/system_architecture_spec.md` means `<project-root>/docs/system_architecture_spec.md`. This rule exists because sub-agents clone the repo into an environment-dependent location and cannot assume any absolute path; absolute paths in a brief silently break the sub-agent's reproduction steps. The one exception is `search_paths` in `deps.json` (§13.1), which are absolute because they refer to system-level locations on the build host, not to project files; builds skip missing host entries gracefully so committed manifests stay portable.

The worklog (`docs/worklog.md`) is append-only. Every agent that completes a Task ID appends a new section starting with `---` on its own line; no agent edits or rewrites an earlier section. Sub-agents read only the entries for their task's dependency Task IDs before starting, not the whole log — the worklog is for cross-task handoff, not for context recovery.

`tmp/` is the ephemeral counterpart to `docs/`: it holds agent working files that must survive between runs but must never become project artefacts. Its occupants are `tmp/handoff/` — the handoff-file directory (§16.10), written and read by executing tasks — and `tmp/scratchpad/` — the planning scratchpads (§0.1), used while the docs themselves are being authored and expendable once each doc is accepted. `tmp/` is gitignored in its entirety; nothing under it is committed, and its contents may be deleted once the tasks or doc rounds that read them have closed. The division of labour is deliberate: `docs/worklog.md` is the durable, committed audit trail (short, factual, one entry per task), while `tmp/handoff/` files are the detailed, disposable execution state (long, specific, read once by the next sub-agent and then expendable). Keeping the two apart means the repository never accumulates transient agent chatter, and no sub-agent's context ever has to hold another sub-agent's detail.

### 16.4 Briefs are self-contained: the boundary rule

The single most important rule of this section: **an executor's entire prompt is the stage brief followed by its task brief.** The executor does not read the spec. It does not read the project understanding. It does not read other tasks' transcripts. It does not read the conversation history. Everything it needs is in the two briefs.

The two briefs play the roles a system prompt and a user instruction play for a model:

- **Stage brief — the system-prompt layer, and mandatory reading for every task in the stage.** Written once at the top of the stage, before the task list. Its purpose is to keep every task in the stage aligned with the project's philosophy and structure: the key extracts from the spec set and project understanding — layering rules, the data-only contract, errors-as-values, naming and interface conventions, and the specific contracts this stage must honour (including the contracts earlier stages have already established, so this stage does not reinvent them). Its entire reason to exist is that this information is *not* repeated in every task brief: it is stated once, up front, and every task in the stage executes under it.
- **Task brief — the instruction layer that follows.** The task-specific slice: the goal, the file surface, the task's own contracts, the minimum steps, the tests. It does not repeat stage-level context — the executor already has it. If a task needs the §7.6 type-generation recipe, the task brief inlines the recipe, not a "see §7.6" pointer — the executor will not open the spec.

Both briefs are written by the planner — the main agent on an agent-built project, the tech lead on a human-built one. The planning responsibility is to read the spec set and the project understanding, decide the decomposition, compress the shared slice into each stage brief, and then compress the task-specific slice into each task brief. Too little context and the executor invents (wrong) decisions; too much and the briefs become a spec rewrite. The spec is the planner's input, never the executor's.

### 16.5 Brief templates

**Stage brief** — appears once per stage, before the task list. **Mandatory reading for every task executed in the stage** (§16.4) — the system-prompt layer; task briefs follow it and do not repeat its content. Fields:

| Field | Required | Purpose |
|---|---|---|
| Stage ID | yes | `phase.stage` (e.g. `3.2`). Used by every task in the stage for cross-references. |
| Goal | yes | One sentence: what the stage accomplishes. |
| Delivers | yes | The artefacts the stage leaves behind (libs, interfaces, systems, tests). |
| Depends on | yes | Other stage IDs that must close first. |
| Stage context | yes | The key extracts from the spec set and project understanding that keep every task in the stage aligned with the project's philosophy and structure: layering rules, data-only contracts, naming scopes, error codes, public-surface locations, conventions, and this stage's own contracts. Inlined by the planner; no "see §X" pointers. This is the system-prompt content for the stage. |
| Stage gate | yes | The four-gate checklist (§16.8) with the stage's specific tests named. |

**Task brief** — one per task. Fields:

| Field | Required | Purpose |
|---|---|---|
| Task ID | yes | `phase.stage.task` (e.g. `3.2.1`). Used by dependents. |
| Goal | yes | One sentence: what the task accomplishes. |
| Context | yes | Task-specific slice only — stage-level context lives in the stage brief (mandatory reading, §16.4) and is not repeated here. Inlines anything unique to this task that the executor needs: interface recipes, type definitions, error codes, naming and layering rules. No "see §X" pointers; if §X matters, its text is inlined. |
| Inputs | yes | Other Task IDs whose outputs this task consumes, plus the file paths they leave behind. |
| Outputs | yes | File paths this task creates or modifies. Each path is relative to project root (`src/...`, `tests/...`, and the public-surface paths the plan names); no leading slash. |
| Files touched | yes | Explicit list of every file the task creates or modifies. The union of "Files touched" across all parallel tasks in a stage must be disjoint (§16.6). |
| Steps | yes | The **minimum** set of actions — the decisions already made (paths, names, contracts, wiring order, exclusions). A floor, not a script; see the paragraph below the table. |
| Tests | yes | Minimum verifications the sub-agent runs before claiming done; must pass before handoff. |
| Depends on | yes | Task IDs that must complete first. Used by the main agent to schedule; never causes the sub-agent to read another task. |
| Handoff note | yes | Planning-time note: what the main agent expects the next task will need to know. At execution time, the completed task writes the actual state to `tmp/handoff/<task-id>.md` (inside the app repository's `tmp/handoff/`) and returns only the filename; the main agent passes that filename to the dependent task's sub-agent (§16.10). |

*(No spec pointers in executor briefs: per `base_tech_spec.md` §9, executor briefs carry zero `§` pointers — every required rule is inlined into `Stage context`, `Context`, and `Steps`. Any spec traceability for planners lives in planning notes outside the executor brief.)*

**Steps are a floor, not a script.** The Steps field records the decisions the planner has already made — file paths, type and function names, contracts, wiring order, and exclusions. Each step states **what to do** (the action, in order), **what data** is supplied and produced, **which functions, types, and data are compulsory** — the named surface the implementation must use — and **how the result should work and feel** (the observable behavior). A step never states **how to do it**: no algorithms, no control flow, no function bodies. It is deliberately *not* an exhaustive instruction list: the sub-agent is chosen because it is a competent developer, and it is expected to fill in everything the brief does not dictate — error handling, edge cases, internal structure, test polish — to current industry standards, staying within the brief's scope, Tests, and Files-touched surface. In other words, the brief constrains *what* is built, *where* it lives, and *what is excluded*; beyond those boundaries the sub-agent works with its own judgement instead of following steps verbatim. The Steps are the minimum that must happen, not the maximum that may happen. Within that scope the sub-agent is not limited to the functions, types, and data the brief names — those are the compulsory surface, and additions that serve the task alone need no escalation. Two hard limits apply: the sub-agent never expands scope beyond the brief — a file outside the Files-touched surface, a contract another task consumes, or a new dependency requires escalation per §16.10 — and if it believes a planned step is *wrong* — contradicts the inlined contract or would not compile — it escalates rather than silently deviating.

**How fine is the floor?** Contract level, never code level. A step names the interactors and the data: which form or command supplies the input, which function validates it (`validate_credentials`), where a failure goes — this error payload, to that frontend component — which system or database holds the next datum, which interfaces and libs are wired in. A reader can trace every cross-boundary flow through the brief but never sees a function body. The pinning boundary is the system boundary: what crosses it — data, error payloads, destinations — is the planner's decision; everything inside it (control flow, internal structure, within-boundary error mechanics) is the implementer's judgement. Two tests keep the granularity honest: a step that can only be stated by writing code is specified too finely; a step an implementer could execute in two structurally different ways is specified too coarsely.

### 16.6 Task sizing: the conflict-avoidance principle

The plan is designed so that no two sub-agents that run in parallel touch the same file. The rule is mechanical: for every pair of tasks that may run in parallel, the **Files touched** lists must be disjoint. If they intersect, one of the tasks is split, merged, or rescheduled so the intersection goes away. This is the single most important sizing constraint — a sub-agent that modifies a file another sub-agent is also modifying will silently break work it has no awareness of.

Three sizing principles, in order of priority:

1. **Conflict avoidance (highest priority).** No two parallel tasks in the same stage touch the same file. Parallelism is permitted only when the file surfaces are provably disjoint. When in doubt, serialize: a task that depends on another task's file edits runs strictly after, never alongside.
2. **Tasks are additive, not growth.** A task should create new files or replace stub implementations with real ones — it should not be asked to "extend" an existing implementation. If a task's only sensible form is "edit an existing implementation file to add three more functions and modify two existing ones", the task is too small or the wrong shape: split it wider (combine with the next logical change to that file) or move the change into a new file (e.g. extract a helper, split a class). The sub-agent should not be modifying code it did not write and does not have full context for.
3. **Right-sized scope.** A task is too big if the sub-agent cannot state, at the end, "I changed files X, Y, Z, ran tests T1–T3, and they passed" without referring to anything outside its brief. A task is too small if its brief is dominated by "see §X" pointers or by lists of edits to existing code. The right size is a single file's worth of new code, or a small cluster of files that are being created together, with a self-contained test.

Sizing comparison:

| Task shape | Files touched | Brief length | Self-verify | Verdict |
|---|---|---|---|---|
| One new file + its test | 1–2 | Short | One unit test | Right-sized |
| One new lib (interface + implementation + test) | 3–4 | Medium | Lib unit tests | Right-sized |
| One new system (types + interface + impl + test) | 4–5 | Medium-long | System unit tests | Right-sized (one stage, not one task) |
| Modify three existing files to add a feature | 3 | Long | Existing tests still pass | Too risky — redesign as additive |
| One-line change to an existing file | 1 | Short | Build passes | Too small — fold into adjacent task |
| "Implement the whole transport system" | 10+ | Very long | Integration test | Too big — split into stages |

When a task as originally planned turns out to violate principle 1 or 2, the main agent redesigns the stage: split into multiple serial tasks (each creating distinct files), merge with adjacent work, or extract the modifying part into a new file. The brief is then re-written so the file-surface analysis is clean.

The **Files touched** field in every task brief (§16.5) is the mechanism that makes this rule enforceable. Before approving a stage, the main agent (or a reviewing human) computes the union of Files touched across the stage's parallel tasks and asserts the sets are disjoint. A stage whose parallel tasks share a file is rejected at plan review, not at execution time.

### 16.7 Libs are uniform to consumers

A sub-agent that consumes a library does not know — and does not need to know — whether the library is third-party or one we created (our event bus, config, ring-buffer, policy, graph, transport libs). From the consumer's perspective they are identical: a name, a public surface, a naming scope, a build target, and a contract. The brief never says "this is our own base lib" or "this was created by Task 2.1.1" — it says "consume `<the lib's public surface>`, link `<the lib's build target>`, use the API documented inline below" (the exact spellings are inlined per the language spec's convention). The provenance of the lib is invisible to the consumer — not merely hidden, but structurally identical:

- **Every lib the project uses, regardless of origin, is declared in its ecosystem's authoritative manifest and hydrated under `$WS_ROOT` (§13)** — `$WS_ROOT/ws-libs/` via `deps.json` + `$WS_ROOT/ws-tools/sync` for unmanaged/source-linked ecosystems, or `$WS_ROOT/ws-cache/` via the native lockfile-backed manifest for managed ecosystems. There is no "our libs" consumption path: no include-dir override, no in-tree build inclusion of a workshop, nothing.
- **Standalone workshop repos outside `<project-root>/` are where libs are created and modified (§14.3)** — never a consumption path, never in any manifest, never on a consumer's path. A consuming task's brief cannot reference a workshop directory.
- **Our own libs are promoted to the `ws-base-libs` organisation at first use (§14.3)** — after which they are, factually, third-party libs: a hosted repo, a pinned tag, an authoritative manifest entry, and a hydrated copy under `$WS_ROOT`.
- The consuming build target links any lib — ours or external — through the same dependency mechanism, and the brief inlines the lib's public API (surface, naming scope) and the link target name. The sub-agent uses the API as documented; it does not care where the lib came from.

The task that *creates* a base lib (e.g. Stage 2.1 creates a base lib after §14.1 Step 0 confirms no existing repo fits) is a normal task — it writes the lib's public surface, implementation, and tests in its standalone workshop repo outside `<project-root>/`, built and tested standalone. The stage then **promotes** the lib (a final task in the stage, or the creating task's closing steps): push to `ws-base-libs` via the version-control sub-agent (§17.3), tag, add the pinned entry to the authoritative manifest, and hydrate via `$WS_ROOT/ws-tools/sync` (or the native package manager). From the next task onward, the lib is consumed exactly like any third-party lib.

The things a lib-creating task must get right, because consumers will rely on them:

- The public surface and naming scope match the §14.3 canonical layout (the language spec's permanent convention).
- The build target / package name is fixed per the language spec and linkable when hydrated via the authoritative manifest.

These two facts are inlined into the creating task's brief so the sub-agent does not need to look them up.

### 16.8 Phase gates and stage gates

Every phase and every stage closes through a four-gate checklist. The gates are evaluated in order; a gate that fails stops the phase or stage. The fourth gate — user testing — is the final gate and requires the prior three gates to have already passed. The phase gate is the user's review checkpoint; the stage gate is the main agent's review checkpoint.

| # | Gate | What it checks | Who runs it |
|---|---|---|---|
| 1 | Build | The project's build succeeds under the language spec's warning policy, with no warnings | Sub-agent (self-verify) + main agent (review) |
| 2 | Unit tests | The task's minimum tests (named in the task brief) pass under the project's test runner (with bounded timeouts, §6.4) | Sub-agent (self-verify) |
| 3 | Integration test | The stage's integration test (named in the stage brief) passes against the running app | Main agent (or sub-agent designated by main) |
| 4 | User testing | The user runs the stage or phase's user-test commands and confirms behaviour | User — final gate, blocks everything until closed |

Gates 1–3 must all pass before gate 4 is invoked. Gate 4 is the only gate that is not automated; it exists because some properties (does the binary actually start? does the operator UI feel right? does the request flow actually answer a real call?) are not expressible as unit or integration tests within reasonable effort. The user-test commands are written into the stage or phase brief as a checklist file under `tests/` (e.g. `tests/phase3_user_test.md`). **Testing cadence is phase-scoped (`base_tech_spec.md` §13):** the gate-4 checklist accumulates across the phase so regressions surface where they occur; the user runs the checklist, ticks the boxes, and the gate closes only on explicit confirmation.

**Phase-gate pass criteria (`base_tech_spec.md` §9).** A phase gate passes when: (1) every constituent task has closed gates 1–2 and every constituent stage has closed its stage gate (gate 3, and gate 4 where stage-scoped), (2) the phase's lib lifecycle review has run (§14.4), (3) the phase's user-facing outcome has been demonstrated to and signed off by the lead, and (4) the closing commit is tagged (§17.1).

A stage gate follows the same shape but scoped to the stage's tasks: build of the stage's new files passes, the stage's unit tests pass, the stage's integration test (if any) passes, and — if the stage is a phase's last stage — the phase-level user test is run.

Stage gates are recorded in `docs/worklog.md` by the agent that closes them, with the gate checklist and pass/fail status per item.

### 16.9 Dependency notation

Dependencies between tasks are expressed as Task IDs, never as "after the previous task" or "once X is done". The plan is a graph, not a list — every task has an explicit `Depends on` field listing Task IDs.

Conventions:

- **Serial chain** — Task B depends on Task A. The main agent runs them in order; B starts only after A closes its stage gate.
- **Parallel fork** — Tasks B and C both depend on A, and B and C have disjoint Files touched. The main agent may run them in parallel; both start after A closes.
- **Cross-stage dependency** — Task 4.2.1 depends on Task 3.5.2. The dependency crosses a stage boundary; the main agent must close Stage 3.5 (its gate) before starting 4.2.1.
- **Cross-phase dependency** — Task 5.1.1 depends on Task 4.4.2. The phase boundary is a hard gate; 5.1.1 cannot start until Phase 4's user test passes.

The `Depends on` field is the main agent's scheduling input. The sub-agent never reads it — it does not need to know what came before, because the handoff files carry the relevant state forward (§16.10).

### 16.10 Execution model

On an agent-built project, the main agent manages and sub-agents execute; the roles do not overlap. (For the human-team mapping, see the end of this section.)

**Main agent** — reads the spec set and project understanding, writes the plan (stage and task briefs per §16.5), schedules tasks per their `Depends on` graph, and dispatches each task as a self-contained prompt: **the stage brief followed by the task brief, plus the dependency handoff filenames**. It reviews each sub-agent's self-verify results and decides whether to close the stage gate. It also decides when to invoke the version-control sub-agent and provides it with the commit context (§17.3). The main agent never writes project code itself — its only code-writing responsibility is editing the plan and the worklog. If the main agent notices a spec gap while reviewing a sub-agent's work, it edits the spec, updates the plan, and re-dispatches — it does not silently fix the sub-agent's output.

**Sub-agent** — receives the stage brief and its task brief (plus dependency handoff filenames) as its entire prompt. **Reads the stage brief first — it is mandatory reading (§16.4), the system-prompt layer for every task in the stage.** Then reads the handoff files for the brief's `Depends on` Task IDs — `tmp/handoff/<dep-task-id>.md`, named by convention, passed to it by the main agent — and the corresponding `docs/worklog.md` entries (and only those). Executes the brief, using the Steps as the minimum baseline and filling in the rest with its own judgement per §16.5. Runs the brief's Tests as self-verification. Writes its handoff file to `tmp/handoff/<task-id>.md` (inside the app repository's `tmp/handoff/`). Appends a `---`-separated entry to `docs/worklog.md` with its work log and stage summary, including the self-verify results. Returns to the main agent a short result containing the self-verify outcome and the handoff filename — nothing more. Does not edit any file outside its `Files touched` list. Does not edit the plan or the spec. Does not run `git` or `gh` commands (§17.3). Does not run other tasks "while it's at it" — if it notices work outside its brief, it flags it in the worklog entry and stops.

**Handoff files** — the mechanism that keeps agent contexts free of each other's pollution. When a task completes, its sub-agent writes `tmp/handoff/<task-id>.md`: what was actually built versus the brief, deviations and why, stubs left behind, gotchas the dependent tasks will hit, and the self-verify results. The sub-agent's return message to the main agent states only that the file exists and what it is called — the content never enters the conversation. When the main agent dispatches the next task, it passes the dependency's handoff filename (e.g. `tmp/handoff/3.2.3.md`) along with the brief; the new sub-agent reads the file at start, and that file is its only cross-task execution context. Context is therefore pulled by the reader when needed, never pushed into any agent's window. Handoff files are disposable: they live under gitignored `tmp/` (§16.3) and may be deleted once every task that reads them has closed.

**Self-verification** — the sub-agent runs gates 1 and 2 (build, unit tests) before claiming done. If either fails, the sub-agent either fixes within its brief's scope (re-running the steps it has authority over) or reports a blocker in the worklog and stops. The sub-agent does not run gate 3 (integration test) — that's the main agent's responsibility, because integration tests touch multiple tasks' outputs. The sub-agent does not run gate 4 (user test) — that's the user's responsibility.

**Escalation** — if a sub-agent's brief turns out to be incomplete (missing context, wrong file path, contradictory steps), the sub-agent stops, reports the gap in its worklog entry, and returns to the main agent. The main agent edits the brief and re-dispatches. The sub-agent exercises judgement *within* the brief's scope (§16.5) but never *around* it: anything outside the stated scope, Files-touched surface, or inlined contracts is escalated, not improvised — the sub-agent does not have the spec to consult, so any decision beyond its brief is ungrounded.

**Human-team mapping** — every artefact and role here has a direct human equivalent, which is why §16 applies to non-agent projects unchanged: the main agent's role is the tech lead's (planning, dispatch, review, gate decisions); a sub-agent is a contributor; the stage brief is the shared design doc every ticket in the stage operates under; the task brief is the ticket; handoff files are handoff notes between contributors picking up sequential work; the version-control sub-agent (§17.3) is a release engineer discipline — commits reference task IDs, gates precede commits, phases are tagged. A team can hand any single task to an agent (or any task to a human) without changing the plan's structure — the briefs are the interface.

### 16.11 Worked Example

A complete worked example of the §16.5 templates — one stage's briefs end to end, every field filled — lives in the language specs, not here: a brief must be concrete (paths, names, signatures, build steps), and concreteness is the language's job (C++23: `cpp23_tech_spec.md` §13). This spec fixes the templates and the rules; each language spec shows them applied to one stage of a real plan.

What any worked example shows — the rules working together:

- **Conflict avoidance**: a follow-up task modifies the same files as its predecessor, so it serialises after it, never in parallel; the Handoff note flags this, and the execution-time handoff file carries the detail.
- **Additive over growth**: a later task creates a new file rather than growing a shared one, so it can run in parallel with anything else (though it may still depend on its predecessor's content).
- **Stage brief as system prompt**: the stage brief carries the contract and the conventions once; every task brief below it executes under that without repetition.
- **Libs uniform to consumers**: after promotion, a lib is a repo + tag + authoritative manifest entry hydrated under `$WS_ROOT` — indistinguishable from a third-party lib to every later consumer.
- **Self-contained brief**: each task inlines the spec slices it needs and carries zero `§` pointers. The Steps list the decisions (paths, names, signatures); the sub-agent fills in implementation detail to industry standards.

## 17. Git & GitHub Workflow

Git is the version-control standard for every project built on this architecture, and GitHub is the hosting standard. This section defines the universal rules that hold for every such project. The project-specific decisions — branch model, commit cadence, PR and review policy, issue usage — are recorded per project in `docs/git_workflow.md`. When AI agents participate in building the project, `docs/git_workflow.md` is mandatory, not optional: it is authored as **Doc 4** in confirm-mode and accepted before Doc 5 (`docs/project_plan.md`) is drafted (§0.1, `base_tech_spec.md` §1–§2), and a dedicated version-control sub-agent owns all `git` and `gh` operations from then on (§17.3).

### 17.1 Universal rules

- All work lands in git. A change that exists only on disk does not exist; a task is not done until its Files-touched surface is committed.
- One commit per task, minimum. The commit message references the Task ID — e.g. `3.2.1: define Config wire-surface types` — so the repository history and the plan cross-reference each other mechanically (`git log --grep 3.2.1` finds the task's commits). Never mix two tasks' changes into one commit; that defeats the plan-to-history traceability.
- Commits are small and logical: one task's Files-touched surface per commit, imperative subject line under ~72 characters, body explaining anything non-obvious.
- Every long-lived branch is always buildable — the default branch and, where the project keeps one, its working branch: gates 1 and 2 (build, unit tests — §16.8) pass before a task's commit lands, wherever it lands. Gates 3 and 4 are stage- and phase-level and do not block individual commits.
- Never rewrite published history; never force-push a published branch.
- Every phase gate is tagged (e.g. `phase/3`), so any phase's end state can be diffed, recovered, or bisected to. Phase tags are created by the version-control sub-agent at gate-close time (§17.3).
- Dependency pins change only through deliberate commits to each dependency's authoritative manifest (`deps.json` or native lockfile-backed manifest, §13); a vendor drop that bypasses the manifest is a defect, not a shortcut.
- `tmp/` and `build/` are gitignored; handoff files (§16.10) are never committed.

### 17.2 GitHub usage

- Repositories live on GitHub, and `gh` (the GitHub CLI) is the standard interface. Agents use `gh` for issues, pull requests, and releases; they do not drive a browser.
- Pull requests are the human review surface: work lands on the default branch through a PR when a human reviews, or directly when the project is single-maintainer and the plan's gates substitute for review. The project's choice is recorded in `docs/git_workflow.md`.
- A failed user test (gate 4, §16.8) becomes a GitHub issue that references the stage and Task IDs involved; the issue closes when the user re-runs the test checklist and it passes. This makes gate-4 findings durable and searchable instead of conversation-local.
- Promoted base libs (§14.3) move to the `ws-base-libs` organisation and are consumed via pinned refs in the ecosystem's authoritative manifest (§13). The org is where base libs live once they outlive the project that created them.

**Repository topology — one home per repo type (`base_tech_spec.md` §3).** GitHub is organised so that a repository's type is visible from its location, never inferred from its contents:

- **Apps** live in the lead's own GitHub account — one repository per app, named for the project, beginning at the project root (§16.3).
- **Base libraries** live in the `ws-base-libs` organisation — one repository per lib (`ws-<name>-<language>` for capabilities that can exist across languages; legacy un-suffixed repos preserved, `base_tech_spec.md` §8), created at promotion (§14.3).
- **Sandboxes** live in the `ws-sandboxes` organisation — one repository per sandbox (§18).
- **Workspaces** live in the `ws-workspaces` organisation — one repository per containerized workspace (e.g. `cpp23`, `web-ts-vite`, `stm32`, `esp32`), cloned directly into `$WS_ROOT/ws-workspaces/<workspace>/`.

**One shared local root — `$WS_ROOT` (`base_tech_spec.md` §3).** Locally (`~/ws/` by convention), every repo type materialises under `$WS_ROOT`: `ws-libs/` (unmanaged/source-linked `deps.json` checkouts hydrated by `$WS_ROOT/ws-tools/sync`), `ws-cache/` (shared caches for managed-ecosystem lockfile manifests), `ws-sandboxes/`, `ws-workspaces/`, `ws-tools/`, and `ws-docs/` (shared component documents tracked by reference). `$WS_ROOT` is a local cache and consumption surface — never the authoring home and never the version source. On a fresh machine, Phase 0 bootstraps `$WS_ROOT`, `$WS_ROOT/ws-tools/sync`, and the GitHub organisations on first use.

The split exists for planning as much as for tidiness: when a planner looks for prior art — does this lib already exist, is there a workspace container or sandbox to point at, how did an earlier app solve this — it looks in dedicated places instead of searching the lead's repositories and guessing each repo's type. Repo types will keep appearing as projects grow (§14.1's decision tree grows with them); the standing rule is one namespace per type, so type and location never drift apart.

### 17.3 The version-control sub-agent

When a project uses AI agents, version control is centralised in a dedicated sub-agent. Code-writing sub-agents never run `git` or `gh` commands; they create and modify files, run their self-verify (gates 1–2), write their handoff file, and stop. The version-control sub-agent is the only agent that touches the repository history.

The reason is the same conflict-avoidance principle as §16.6, extended from files to the git index: parallel tasks committing independently produce index races, half-staged trees, interleaved diffs, and commit messages that describe work the committer does not understand. One writer to history, invoked serially by the main agent, keeps the history clean, attributable, and reviewable.

- **When it runs** — the main agent decides. The minimum cadence: once per task, after the task's gates 1–2 pass (commit the task's Files-touched surface); once per stage gate (verify a clean tree, tag if it is a phase gate, open issues or PRs as the workflow requires). The main agent may also invoke it ad hoc — to bisect, to inspect history, or to prepare a release.
- **What it receives** — the main agent provides the context: the Task ID and goal, the Files-touched list to stage, the gate status, and any GitHub actions required (open a PR, file an issue for a failed user test, create a phase tag). The version-control sub-agent runs the commands and reports back the commit SHA, tag name, PR URL, or issue number — nothing else.
- **What it must never do** — edit code files, expand a task's scope, or "fix" what it is committing. If the working tree is dirty outside the stated Files-touched surface, it stops and reports an anomaly to the main agent — that is a §16.10 escalation (some agent touched files outside its brief).

### 17.4 `docs/git_workflow.md` (per project, required with agents)

`docs/git_workflow.md` (Doc 4) owns and records the project-specific git decisions, drafted in confirm-mode on top of §17 and accepted before `docs/project_plan.md` is drafted (§0.1):

- Branch model: trunk-based with per-task branches, single-branch, or a two-branch `main` + `dev` pair — `main` the active live version receiving merges only, `dev` the stage currently being worked on receiving the working commits; PR-per-task or direct commits; who merges, and when `dev` merges to `main`.
- Commit message format: the Task-ID prefix convention plus any scope or subject rules beyond §17.1's minimums.
- Tag scheme for phase gates; release and naming conventions if the project ships artefacts.
- Issue workflow: how gate-4 failures are filed, labelled, and closed.
- `gh` conventions: which operations the version-control sub-agent may run unattended versus which require the human.
- The version-control sub-agent's invocation prompt template, so the main agent's handoff to it is itself standardised and context-free.

## 18. Sandbox — Planning & Validation Surface (optional)

A **sandbox** is a standalone local web application a project may adopt to make planned behaviour visible before the real system exists, and to support user validation once it does. It runs in the browser from its own dev server, has its own toolchain, and is never a build dependency of the project: it is never listed in any dependency manifest and is never on the project's build path. Planning documents and task briefs reference it as a clone-and-run tool.

**Engine + samples.** The sandbox is a small generic engine — a sample index page and one route per sample — plus one committed sample per demonstrated feature. A sample is a self-contained working mini-application running on mocked data: actually working, not a wireframe — the behaviour and its feel are exercised, with data replayed from fabricated event shapes matching the project's communication contracts. Samples may render an output panel — structured log lines and event traffic — so the workflow and its outputs are visible for debugging.

**Two modes, two moments of use.** *Mocked mode* is the only mode used while planning: when a document or brief needs to show how a feature works or feels, it points at the named sample rather than approximating it in prose. *Live mode* connects to the running system: it renders the system's observable event stream and can issue its administrative commands, giving the user a visual inspection surface at user-test gates (Section 16.8, gate 4) in phases where no real operator UI exists yet. At gates both modes apply — the sample shows the intended behaviour, the live view shows the actual; once the project's real UI exists, it becomes the actual side of that comparison.

**Lifecycle — built per the project's schedule, promoted to the `ws-sandboxes` org.** *When* a project builds its sandbox is a project decision recorded in `project_understanding.md` (`base_tech_spec.md` §12). When a project adopts a sandbox upfront so planning briefs can reference named samples, the default is a dedicated branch-off after `docs/git_workflow.md` is accepted and before `docs/project_plan.md` is authored (Section 0.1), executed under a miniature Section 16 plan for the sandbox alone; alternatively, a project may schedule sandbox creation in a designated phase of `project_plan.md`. In either case, the sandbox is developed in a standalone workshop working copy outside `<project-root>/` (the standalone-workshop rules of Section 14.3 apply unchanged regardless of language or toolchain: built and verified standalone, never committed to the app repo, never consumed by the project's build); on completion it is pushed to the `ws-sandboxes` organisation (§17.2) as its own repository and tagged (and materialized locally under `$WS_ROOT/ws-sandboxes/` when run). Thereafter documents and briefs reference samples by name and instruct the reader to clone and run the repository.

**Why.** Prose is a lossy medium for behaviour and feel: two readers picture two systems, and "it should feel immediate" is unverifiable until something runs. The sandbox closes that gap at the two moments it matters most — while planning (a brief points at a working example instead of approximating one in words) and at user-test gates (the user validates against something visual and interactive rather than against imagination). Adoption is a per-project decision recorded in `project_understanding.md`, which pins the repository location, the run commands, the sample catalogue, each mode's permitted use, and when the sandbox is built.

---

## Amendments

| What broke | Why | Rule | Where |
|---|---|---|---|
| *(None recorded yet — failure-mode-first entries land here per `base_tech_spec.md` §14.)* | — | — | — |

## Change Log

| Change | Where |
|---|---|
| Document Map added; project-dependent sections marked as planning discussion points | §0 |
| Check-before-creating rule added (Step 0) + Good/Bad examples + §12 row | §1, §14.1, §12 |
| Lifecycle exception carved out of bus-only rule | §2.2 |
| `Error<Code>` unified; `AppError`/`SystemError` added to the type list | §2.7 |
| `.h` extension everywhere; header note updated | §3, global |
| Physical-location note for base lib headers; `bus.h` | §4.1 |
| Threading & dispatch model (new) | §5.7 |
| Serialization constraints (new); static-storage rule for `type` fields; `ApplyUserOverrides` command name | §5.8, §5.3–5.4 |
| `ISystem` rewritten: path-based `initialize`, `SystemError`, `HealthStatus` | §6 |
| Error-code catalog policy (new); testing subsection (new) | §6.3, §6.4 |
| `user_api.h` rewritten with generated `user_types.h`; generation section with CMake example and fallback; enforcement updated; `stop()` → reverse initialization order; generic `AppStatus` | §7 |
| Three-tier config with user-override whitelist; `server` block removed; hot reload covers both tiers | §8 |
| Inference micro-DAG removed (→ project understanding); payment micro-graph retained as sole example | §9 |
| `deps.json` renamed, strict JSON, field table, `git`/`local` types, pin policy, `.gitmodules` cross-check, agent usage kept | §13 |
| Decision tree Step 0 + fixed step 2; canonical lib layout; "tools, not extensions"; measurable promotion criteria; bootstrap order | §14 |
| Agent workflow section (new, optional) | §15 |
| Field metadata (`requires_restart`) introduced as a schema convention | §8.1 (addition) |
| Hot reload rewritten: field-level diff, byte-XOR explicitly rejected, `config.requires_restart` escalation | §8.4 |
| `config.requires_restart` added to good event names | §5.3 |
| Two Configuration-table rows tightened to reflect the diff mechanism | §12 |
| §12 tables extended (9 new rows across categories) | §12 |
| Document Map rewritten; all planning artefacts relocated under `docs/`; `worklog.md` added to the set with its purpose defined; cross-references throughout the spec updated to `docs/`-prefixed paths | §0 |
| §13.3 agent usage updated to reference `docs/project_understanding.md` and the no-absolute-paths rule from §16.3 | §13.3 |
| §15 agent workflow updated: reading order uses `docs/`-prefixed paths; verification now references §16.8 four-gate model; sub-agent non-reading rule from §16.4 noted | §15 |
| §16 Project Plan & Task Decomposition added (new section): §16.1 why decompose, §16.2 Phase→Stage→Task hierarchy, §16.3 docs layout + no-absolute-paths rule, §16.4 briefs are self-contained (sub-agent does not read spec), §16.5 brief templates (stage brief + task brief with Files-touched field), §16.6 task sizing with conflict-avoidance principle (no parallel tasks touch same file; additive not growth), §16.7 libs uniform to consumers (base libs we create look identical to third-party from the consumer's perspective), §16.8 four-gate model (build→unit→integration→user-test, user-test is final gate), §16.9 dependency notation (Task IDs only), §16.10 sub-agent execution model (main agent manages, sub-agents execute + self-verify, append to docs/worklog.md), §16.11 worked example (Stage 2.1 ws-eventbus) | §16 |
| Conversion-artefact sweep: stray bare language markers (`text`/`cpp`/`cmake`/`json`) converted to proper fenced code blocks across §5–§14; unfenced Good/Bad code examples fenced; 11 broken table headers repaired (§4.2, §5.3, §5.4, §5.6, §7.4, §8.1, §10.1, §12 ×6, §13.1); §1 layer diagram and §2.5 deployment diagram re-padded to aligned borders; §9.1/§9.2 graph diagrams de-fragmented into single blocks; stale conversational preamble removed from the document head | global |
| Base-lib include convention unified to `ws/`: §14.3 layout now `libs/base/ws-<name>/include/ws/<name>/`, consumers include `<ws/<name>/<name>.h>`; §4.1 tree drops the `core/` subdivision in favour of the aggregated `ws/` root; §4.3/§4.4/§6/§7.2 examples updated — removes the contradiction with §16.7 | §4.1, §4.3, §4.4, §6, §7.2, §14.3 |
| "Steps are a floor, not a script" semantics added: Steps field defined as the minimum decision set (paths, names, contracts, exclusions); sub-agents fill in implementation detail to industry standards within scope; scope expansion and wrong-step handling escalate | §16.5, §16.10 |
| Handoff files added (`tmp/handoff/<task-id>.md`): completed tasks write execution state to disk and pass back only the filename; the main agent forwards the filename to the dependent task's sub-agent; context is pulled by the reader, never pushed into an agent's window; `tmp/` added to the layout, gitignored | §16.3, §16.5, §16.9, §16.10, §16.11 |
| §17 Git & GitHub Workflow added (new section): universal rules (task-referencing commits, buildable default branch, phase-gate tags), GitHub/`gh` usage (PRs, gate-4 failures become issues), the version-control sub-agent (only agent that runs git/gh; main agent decides when and provides context), `docs/git_workflow.md` mandate for agent-built projects | §17, §0, §15 |
| Base-lib model corrected to workshop/promote-at-first-use: `libs/base/` is a workshop for creating and modifying libs — never an include path, never in `deps.json`, never `add_subdirectory`'d; every lib is promoted to the org GitHub at first use (push, tag, `deps.json` entry, fetch into `third_party/`, workshop copy removed) and consumed identically to a third-party lib; `type: local` and `local_libs_dir` removed from `deps.json`; §14.4 reframed from "when to promote" to lifecycle reviews; modification flow (stage clone → branch → PR/branch-ref) formalized | §1, §4.1, §4.4, §12, §13.1, §13.2, §14.1, §14.3, §14.4, §14.5, §16.7, §16.11 |
| §3.1 Toolchain, Presets, and Automation added (new subsection): planning-time questions enforced for CMake presets, per-preset build directories under `build/`, task-automation scripts, Docker, and compiler pin — answers recorded in the project understanding and used verbatim by humans, agents, CI, and docs | §3.1, §14.5 |
| §16 generalized to all projects: applies to agent-built and human-built projects alike; §16.1 rewritten to lead with the general coordination justification (many hands, parallel work, handover, review, audit) with agent context-limits as the second reason; §16.10 retitled "Execution model" with an explicit human-team mapping (tech lead / contributor / ticket / handoff notes / release-engineer discipline) | §16 intro, §16.1, §16.2, §16.10 |
| Stage brief made mandatory: the stage brief is the system-prompt layer — required reading for every task in the stage, carrying the key tech-spec and project-understanding extracts (philosophy, structure, conventions, stage contracts); task briefs follow without repeating stage content; dispatch is stage brief + task brief + handoff filenames | §16.4, §16.5, §16.10, §16.11 |
| Doc-set creation order and process added (§0.1): numbered creation order (tech spec → project understanding → testing spec → git workflow → plan → agent workflow → worklog); per-doc creation loop (fresh context → targeted questioning rounds or confirm-mode draft → scratchpad → write → acceptance → reset at round end); per-doc scratchpads under `/tmp/scratchpad/planning/<doc>.md` (pre-repo, never committed, deliberately outside the in-repo path rule) distinguished from `tmp/handoff/`; self-sufficiency rule (docs carry what/which, never the why; recovery point and final check against context pollution); depth ladder — understanding fixes the WHAT (funnel: systems → whole → component key functions/data/structs; libs adopt/reuse/create; language, standards, frontend deps; UI/CLI behavior contracts), plan pins cross-task decisions (data, key functions, libs, headers, branch outcomes), implementer writes the code; §16.5 gains the contract-level floor rule with the two-tests granularity check; files renamed `02_tech_spec.md` → `tech_spec.md` and `01_project_understanding.md` → `project_understanding.md` with all cross-references swept; plan Task 1.1.4 (git doc authoring) removed as superseded by §0.1 doc 4 and Task 1.1.5 renumbered to 1.1.4; stale build-flag residue paragraph removed from the tail | §0, §0.1, §16.5, global |
| §16.3 layout tree gains `ui/` — the operator console SPA root (Vite + React + TypeScript, built in Phase 7, `ui/dist/` served by the transport system); references to project_understanding.md updated for its renumbered sections (catalog §9; external libs §9.1, base libs §9.3, constraints §9.2) | §16.3, §13.3, §14.1, §14.2, §14.3 |
| Scratchpad relocated inside the project: `tmp/scratchpad/planning/<doc>.md` (project-root-relative, gitignored with the rest of `tmp/`, replacing the earlier outside-the-project `/tmp/scratchpad/`); scratchpad-vs-handoff restated as planning-time vs execution-time under the same gitignored `tmp/`; §16.3 layout tree and `tmp/` paragraph name both occupants. Depth ladder gains a four-entry Good/Bad example (login form at every altitude: understanding names interactors/data/behavior; plan pins compulsory names and outcome routing; too-fine = the step becomes the code; too-coarse = a structural decision left open). Implementer-freedom rule added to the ladder's implementer rung and §16.5: the implementer is not limited to the named functions/structs/data (compulsory surface); additions serve the task alone; anything crossing tasks is worked out and implemented in the plan; where the plan didn't capture a detail, the implementer owns the judgement within scope. Steps semantics fixed in §16.5 and the plan intro: a step states what to do, what data is supplied/produced, which functions/structs/data are compulsory, and how the result should work and feel — never how to do it | §0.1, §16.3, §16.5 |
| Sandbox section added (§18, optional per project): a standalone local web app — engine plus actually-working samples on mocked data — used during planning (briefs point at named samples) and at gate 4 (live mode inspects the running system; sample = intended, live = actual); built in a branch-off after doc 4 under the `libs/` workshop, promoted to the organisation's GitHub and referenced clone-and-run; never a build dependency; §0.1 records the branch-off slot between docs 4 and 5 | §0.1, §18 |
| Branch-model vocabulary and safety rules generalized: §17.1's buildable rule now covers every long-lived branch (default and working alike) and the force-push ban covers every published branch; §17.4's branch-model decision point names the `main` + `dev` pair (active live version + working stage) alongside trunk-based and single-branch | §17.1, §17.4 |
| Stack acceptance added to the doc-2 questioning rounds: the lead's stack state (full / partial / none) is asked first; a full stack is reviewed with conflicts and weak fits named, a partial stack completed with recommendations, no stack proposed as options with trade-offs; the lead decides, the discussion is mandatory (an accepted stack, not an agreed one), and the accepted stack, its options, and any objections are recorded in the project understanding | §0.1 |
| Canonical project-understanding answer checklist added: every "recorded in the project understanding" deferral resolves to one list — idea and contracts, accepted stack, deployment stages, concurrency/serialization, error catalog, library decisions and branch-ref register, toolchain answers, bus specifics, sandbox adoption, UI answers, phase rows | §0 |
| Repository topology and root naming: the project root is the app — root directory = app name = repo name, and the app repository starts at that root; apps live in the lead's GitHub account, base libs in the `ws-base-libs` org, sandboxes in the `ws-sandboxes` org (one home per repo type, so planning consults dedicated places instead of guessing repo types); every "organisation's GitHub" mention resolved to a named org | §0.1, §1, §12, §14.1, §14.3, §14.5, §16.3, §16.7, §17.2, §18 |
| Shutdown contract single-sourced: lifecycle calls are the §2.2/§5.7 exception, and `App::stop()` lets the loop drain and then calls `system->stop()` directly in reverse initialization order — the `StopSystem` bus command is gone; §12's application-layer row rewritten to match | §2.2, §5.7, §7.2, §12 |
| Command addressing defined: commands gain an optional `target` field; a targeted command is handled only by the named system's handler, an untargeted one by the type's single registered handler; `ApplyUserOverrides` retired from the command vocabulary (startup overrides now flow through `initialize()`; hot changes flow as `config.changed` diffs) | §5.1, §5.3, §5.4, §8.3 |
| `Error<Code>` given a home: the `ws-error` base lib (`<ws/error/error.h>`, `ws::core::error::Error`, alias `ws::Error`) — first lib in the bootstrap, and the single deliberate exception to §7.6's type-header include rule; the `isystem.h` and `user_api.h` examples include it | §2.7, §6, §7.1, §7.6, §14.5 |
| Startup ordering fixed: each system's user-override section passes through `initialize(config_path, user_overrides_json)` synchronously — no pre-start bus command exists, because no message loop runs before `start()`; a rejection aborts startup via the returned `SystemError` | §5.7, §6, §7.2, §8.3 |
| Config validation ownership single-pointed: the system owns its config contract (fields, types, defaults, `user_override` whitelist, `requires_restart` markers) and is its only enforcer; the config system parses, extracts, diffs, and routes but never interprets; the whitelist applies at every application including hot reload, always fail-loud | §8.1, §8.3, §8.4 |
| Error taxonomy tidied: `initialize()` returns `SystemError` so `InitFailed` is reachable (config failures surface there with detail in message/source); `ConfigError`/`ConfigErrorCode` pinned to `ws-config` and aliased, never redefined; per-system error types are code enums plus their `Error<>` alias in one `*_types.h` | §2.7, §6, §6.3, §11.3 |
| Include model made self-consistent: each include tree is its own root and spellings carry no tree prefix (`<user_api.h>`, `<user_types.h>`, `<isystem.h>`, `<systems/...>`, `<ws/...>`) — a shared `<user/…>`/`<system/…>` spelling would require a shared root and make the split unenforceable; §4.2's base-lib row corrected to NO; §4.3's stale `include/system/<libname>/` line and §1's "everything under `include/system/`" corrected; `isystem.h` unified at `include/system/isystem.h`; generated root pinned to `<build>/generated/include/user/` | §1, §4.2, §4.3, §6, §7.5, global |
| `user_types.h` generation made build-correct and guard-safe: `add_custom_target(user_types)` + `add_dependencies` so nothing compiles against a missing header, `VERBATIM`, semicolon-split `-DHEADERS`, build-time regeneration on type-header change; named `#ifndef` guards are preserved — never stripped, which collides with the original header; type headers may include `<ws/error/error.h>` and nothing else beyond the stdlib | §7.6 |
| Graph declarativeness scoped to micro pipelines: only a system's internal pipeline lives in config; the macro shape emerges from subscriptions and is never configured | §9.2 |
| §16.11 worked example repaired to obey its own rules: Files-touched and Outputs now include the test file the Steps and Tests require, §-pointers removed from the briefs' context and steps (the optional Refs field keeps them — planner's audit trail), Depends-on made consistent (a scaffold task, not a user test), and 2.1.4 re-scoped to writing the gate-3 test asset — gate execution belongs to the main agent | §16.11 |
| Companion-doc references de-numbered: `project_understanding.md` is cited by heading name (third-party library catalog, library constraints register, base library catalog), not by section numbers that renumber whenever the companion is edited | §13.3, §14.1, §14.2, §14.3 |
| UI companion joined the document map (row 1b) and `api_projection.md` added to the `docs/` listing as the UI spec's D10(b) exception — both from the web/UI companion spec's adoption checklist | §0, §16.3 |
| Language split: all C++23/CMake mechanics moved to `cpp23_tech_spec.md` (its §6 error values ← this spec's §2.7/§11 error shape; its §§2–4 language/toolchain/naming ← §3; its §5 include mechanics ← §4; its §7 system contract ← §6; its §8 app layer ← §7; its §9 payload types ← §5.8; its §10 manifest consumption ← §13.2; its §11 base-lib layout ← §14.3; its §12 layout build entries ← §16.3; its §13 worked example ← §16.11; plus all C++ Good/Bad examples); this spec restated stack-free; section numbers unchanged | §2.7, §3, §4, §5.2, §5.7, §5.8, §6, §7, §10.2, §11, §12, §13, §14, §15, §16.3, §16.7, §16.8, §16.11, global |
| File renamed `system-architecture-spec.md` → `system_architecture_spec.md` (naming convention); §0 document map restructured to the layered set (1a base / 1b language spec(s) / 1c this + companions) | global, §0 |
| §0.1 stack acceptance aligned with `base_tech_spec.md` §2's dual-entry rule (normally doc 2's first round; during doc-1 assembly whenever the language layer cannot close without it; accepted at assembly time is ratified at doc 2 instead of re-opened) | §0.1 |
| Spec-audit cleanup (B1): added explicit Applicability statement to opening summary so spec-scanning matches process-based projects and excludes firmware-only sets unambiguously | preamble |
| Reconciled with `base_tech_spec.md` and `cpp23_tech_spec.md` (all section numbers §0–§18 preserved): replaced in-repo `libs/base/` workshops, in-tree `third_party/` dirs, and git submodules with standalone out-of-repo workshops, `$WS_ROOT/ws-libs/` + `$WS_ROOT/ws-tools/sync`, `$WS_ROOT/ws-cache/`, and `$WS_ROOT/ws-docs/` (§1, §4, §12–§14, §16.3, §16.7, §17.2, §18); adopted one-authoritative-manifest-per-dependency and top-level `native_manifests` in `deps.json` (§13, §17.1); added `ws-workspaces` org (§17.2), `ws-<name>-<language>` naming, two-checkpoint live GitHub org scans with mid-project lead sign-off (§14.1, §14.3), and every-phase-gate lifecycle review cadence (§14.4); added `docs/spec_selection.md`, fixed `docs/` ordering, and removed project-specific `ui/` leakage from §16.3; aligned §0.1 (`doc cycle` reset + stack-acceptance `why-we-decided` carve-out); fixed §17/§17.4 contradiction so `docs/git_workflow.md` is Doc 4 (not Phase 1 scaffold); declared §7.6 no-codegen fallback an explicit deviation from `base_tech_spec.md` §6 and aligned §6.3/§7.5–§7.6 on isolated error-value primitive + internal-only aliased error types; removed `Refs` `§` row from §16.5 Task brief, added phase-gate pass criteria and phase-scoped gate-4 cadence (§16.8), and added timeouts/budgets to §6.4; updated §15 reading order to the full spec set, fixed §10.2 `cpp23_tech_spec.md` ref, aligned §11.2 severity field, updated §12 config row, and added `## Amendments` lane per `base_tech_spec.md` §14 | §0, §0.1, §1, §2.7, §3, §4, §6.3, §6.4, §7, §10.2, §11.2, §11.3, §12–§18, Amendments |
| Review-pass tightening: fixed §16.2 task-brief ref (`§16.6` → `§16.5`); reconciled sandbox scheduling across §0, §0.1, and §18 with `base_tech_spec.md` §12 (project decision in `project_understanding.md`, pre-plan branch-off as default when adopted upfront); removed stale `project_understanding.md` decision-ownership line in §17.4 so `docs/git_workflow.md` owns its decisions directly; aligned §16.8 phase-gate pass criterion (1) with §16.10/§17.1 (tasks close gates 1–2, stages close stage gates); added `target` and `expects_response` (for commands) to §5.8's always-serializable universal header fields; replaced remaining C/C++-isms (`some_system->load`, `Internal headers`, `one include`, `shared-type headers`/`error header`, `third-party header`) with stack-free wording | §0, §0.1, §2.3, §5.8, §6.1, §6.3, §7.6, §12, §14.3, §16.2, §16.8, §17.4, §18 |
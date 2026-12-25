# web_ui_tech_spec.md — Technical Specification (Web/UI Guidelines)

This document specifies how browser-based user interfaces are built for any project in this family that exposes a browser transport surface — primarily paired with `system_architecture_spec.md` (for host-side services, operator consoles, and networked backends), or as a companion to `embedded_system_spec.md` (e.g. device/host web UIs and the Web Debug & Observability Tool in `embedded_system_spec.md` §15.1). It is a **companion document**: it applies only when a project includes a browser-based UI, and it is designed to be read alongside `base_tech_spec.md`, the matched language spec(s) (such as `typescript_tech_spec.md`), and its sibling architecture spec, never instead of them. When a project has no browser UI, this document is ignored in its entirety.

This document is **domain-free and stack-free**. It describes layers, contracts, communication, and workflow for browser UIs. It mandates capabilities and contracts, never a specific programming language, framework, or tool. Where a concrete technology matters to a decision, the section lists the candidate options with selection criteria and a **recommended default** — the default is a starting position for the planning conversation, not a mandate.

This document follows the same pattern as the architecture spec: universal defaults stated here, project-specific decision points marked explicitly, and all project-specific answers recorded in `docs/project_understanding.md`. The full catalog of planning-time questions — the questions an agent asks the project lead when a browser UI is in scope — is consolidated in Section 16. Every question carries its options and a recommendation, so the questioning rounds can be short: accept the default, or override with a reason.

The boundary between the specs is one line: **the backend or bridge architecture spec (`system_architecture_spec.md` or `embedded_system_spec.md`) governs everything behind the transport surface; this spec governs everything in the browser; the API projection (Section 6) is the seam.** A concern that moves across that seam is a planning-time decision recorded in the project understanding — never improvised on either side.

## 0. Document Map — How This Doc Joins the Set

This spec is a **universal companion**: like `system_architecture_spec.md` and `embedded_system_spec.md`, it is written once and reused across projects whenever a project exposes a browser transport surface (paired with `system_architecture_spec.md` for process-based backends, or with `embedded_system_spec.md` for device/host web UIs and the Web Debug & Observability Tool). It does not add a per-project deliverable to the set; it adds a *decision surface* to the per-project docs that already exist. The set assembles in layers — base (`base_tech_spec.md`) → language spec(s) (e.g. `typescript_tech_spec.md`) → architecture specs + companions (this doc) — per `base_tech_spec.md` §1, leaving a **selection record** at `docs/spec_selection.md` (which specs were matched and why, what was rejected, plus the planning reuse/extend/create library inventory per `base_tech_spec.md` §8) that seeds doc 2. Row `1c` in the layered family map:

| # | Document | Path | Scope | Created |
|---|---|---|---|---|
| 1c | web_ui_tech_spec.md (this doc) | `docs/web_ui_tech_spec.md` | Universal web/UI guidelines — browser UI layers, transport binding, contract, config, multi-display & workflow (paired with `system_architecture_spec.md` or `embedded_system_spec.md`) | Once, reused across projects — applies only when a browser UI is in scope |

**How per-project answers flow.** When a project's scope includes a browser UI, doc 2 (`project_understanding.md`) reads the assembled spec set and `docs/spec_selection.md`, and its questioning rounds work through this spec's Section 16 catalog (inheriting concrete toolchain defaults from `typescript_tech_spec.md` when that language spec is in the set, §16.1–§16.2). The answers — stack choices, binding rules, UX systems, multi-display classes, serving model — are recorded in a dedicated `## UI` section of the project understanding (suggested skeleton in §16.3). From there, `project_plan.md` treats UI work like any other work: phased, staged, task-briefed under `system_architecture_spec.md` §16's (and `base_tech_spec.md` §9's) discipline.

**What this spec does NOT create.** No new per-project doc, no new log, no parallel plan — with one named exception: when D10(b) applies, the API projection is maintained as `docs/api_projection.md`, a contract artifact owned by the transport surface's plan stages and listed in the architecture spec's `docs/` layout (its §16.3) like any other planning artefact. Nothing else new appears. The UI is built by the same phases, gates, and task templates as the rest of the system. Where the architecture spec's four-gate model (§16.8) applies to a UI stage, the gates apply unchanged — Section 12 of this spec defines what "build" and "unit tests" mean for a UI artifact, and gate 4 (user testing) is, for a UI, the most natural gate in the model: the user clicks through the app across its approved display classes.

**Self-sufficiency.** The same rule as the architecture spec applies: every accepted doc carries everything needed to use it. This spec never says "see the conversation"; every decision point names its options, its recommendation, and where the answer is recorded.

**Scratchpad.** If UI planning warrants its own questioning rounds (large UI scope, multiple UIs, or a UI-heavy project), the same scratchpad discipline applies: `tmp/scratchpad/planning/` with include / exclude / open questions, gitignored with the rest of `tmp/`.

---

## 1. Architectural Overview

The browser UI is **a client of the app, not a system in it**. It is never linked into the app's process, never shares memory with it, and never knows how its systems are wired. It consumes the app exactly the way the architecture spec intends outsiders to consume it: through the transport system's public surface — the HTTP endpoints, stream connections, and static files that surface exposes.

This mirrors the architecture spec's own consumer rule. User code sees only the public contract (in C++23, `app/main.cpp` includes only `user_api.h`); the browser UI sees only the API projection (Section 6) — the documented browser-visible surface. Everything behind that surface may refactor freely without the UI ever knowing.

```
┌────────────────────────────────────────────────┐
│ BROWSER UI  (static artifact; code lives in ui/)│
│  ┌──────────────────────────────────────────┐  │
│  │ VIEWS — components, routes, shell        │  │
│  │ Knows: state layer's API, contract types │  │
│  │ Does NOT know: how data arrives          │  │
│  ├──────────────────────────────────────────┤  │
│  │ STATE — projections of server state +    │  │
│  │ view state; pending-command tracking     │  │
│  │ Knows: transport client, contract types  │  │
│  ├──────────────────────────────────────────┤  │
│  │ TRANSPORT CLIENT — the ONLY network code │  │
│  │ Knows: contract types, envelope rules    │  │
│  │ Does NOT know: views, state consumers    │  │
│  ├──────────────────────────────────────────┤  │
│  │ CONTRACT TYPES — payload/envelope types  │  │
│  │ Knows: nothing — pure data definitions   │  │
│  └──────────────────────────────────────────┘  │
└───────────────┬────────────────────────────────┘
                │  HTTP      → commands, one-shot reads, runtime config
                │  WS/SSE    → event streams (or polling — D7)
┌───────────────┴────────────────────────────────┐
│ TRANSPORT SYSTEM (architecture spec §5 surface) │
│ The ONLY touchpoint between the UI and backend  │
│ Serves: API projection surface + ui/ artifacts  │
└─────────────────────────────────────────────────┘
```

**Three invariants** — the load-bearing rules of this entire document:

1. **Single touchpoint.** All UI-to-backend traffic flows through the transport system's public surface. No second port, no side channel, no "just this once" direct socket, no scraping a debug endpoint. If the UI needs something the surface doesn't expose, the surface grows — by contract (Section 6) — and the UI follows.
2. **Contract-first.** The UI never assumes a capability it cannot point to in the API projection. A view that needs data the projection doesn't list is either wrong or the projection is incomplete; in both cases the fix is a contract change, decided at planning time, never a UI-side workaround.
3. **The backend owns domain state.** The UI's copy of server data is a **projection**: always reconstructible from a snapshot plus the event stream, never authoritative, never the source of truth for anything the backend owns (§2.2).

**Layer rules.** Imports flow strictly downward; nothing ever imports from `views/`:

| Code location | May import from |
|---|---|
| `views/` (components, routes) | `state/` public API, `types/`, `ui-kit/`, shared UI primitives |
| `shell/` (bootstrap, layout regions, error boundaries) | `state/`, `client/`, `types/`, `ui-kit/` — wiring only, at composition time |
| `state/` (projections, pending table) | `client/`, `types/` |
| `client/` (transport client) | `types/` only (plus the platform's network APIs) |
| `ui-kit/` (shared presentational primitives) | `types/` only — pure presentation, no state, no network |
| `types/` (contract types) | nothing — pure data definitions |
| `details/` (private helpers, any layer) | only within its own owning layer; never imported across a layer boundary |

> **Good** — a view triggers an intent through the state layer and renders what the projection says:
> ```text
> on_submit(form):
>     state.orders.submit(form)          // state layer → client → command
> render:
>     status = state.orders.status_for(form.id)   // pending | confirmed | failed
> ```
>
> **Bad** — a view talks to the backend itself:
> ```text
> on_submit(form):
>     response = http_post("/orders", form)   // network code inside a view
>     this.orders.append(response)            // view owns server state now
> ```
> The second version cannot be tested without a network, cannot survive a transport change (HTTP → WS, port change, auth addition), and duplicates state the state layer should own.

**Physical layout.** When matched, this spec owns the top-level `ui/` directory at the project root (per `system_architecture_spec.md` §16.3's rule that matched companion specs own their own top-level directories) — the UI codebase lives under `ui/` and builds to `ui/dist/`, the deployable static artifact (Section 13). That project root is the app: root directory = app name = repo name, and the app repository lives in the lead's GitHub account (`base_tech_spec.md` §3; `system_architecture_spec.md` §17.2 repository topology). The canonical internal layout is fixed in Section 4.

## 2. Core Principles

### 2.1 The UI Is a Client of the Contract

The UI consumes a documented surface and knows nothing else. It does not know which system behind the transport fulfills a request, whether a value came from a cache, or whether the backend is one process or five. That ignorance is the feature: it is what allows systems to be added, promoted (Stage 3/4 moves), and refactored without touching the UI.

> **Good** — the UI asks the surface for what it needs, by contract:
> ```text
> client.command("LoadModel", payload)          // a documented command type
> subscribe("model.loaded", projection.apply)   // a documented event topic
> ```
>
> **Bad** — the UI reaches around the surface:
> ```text
> fetch("http://host:8080/debug/internal-state")   // not in the projection
> ws_url = "ws://" + location.hostname + ":9091"   // a second, undeclared port
> ```
> Anything the UI uses must exist in the API projection with a name, a shape, and an error list. If it isn't in the projection, it isn't part of the product's UI contract — it's an accident waiting for a refactor.

The mirror rule holds too: **the backend never special-cases the browser**. No header that only the UI sends to change system behavior, no event emitted *only because a UI is listening* when no other consumer would care about the same fact, and no viewport- or device-specific branching behind the transport surface (display adaptation is strictly a browser-layer concern, §10.6). If a fact matters, it matters on the bus; the transport surface projects it.

### 2.2 The Backend Owns Domain State; the UI Owns View State

Server data in the browser is a **projection** — a local, reconstructible copy kept only to make rendering immediate. The test of ownership: if the browser tab closed right now, what would be lost? If the answer includes anything the backend owns (orders, sessions, model state, configuration), the boundary is wrong.

| State kind | Examples | Owner | Lifetime |
|---|---|---|---|
| Server state (projection) | orders list, model status, stream tails | state layer | reconstructible from snapshot + stream — losing it loses nothing |
| View state | open dropdown, unsent form draft, selected tab | the component | dies with the view, by design |
| Session state | theme, density, column layout | UI config Tier 2 (§14) | browser storage, whitelisted keys only |

> **Good** — the projection is disposable: disconnect → stale indicator → reconnect → re-snapshot → identical view.
> **Bad** — the UI is the only place a fact exists: the backend never persists what the UI holds, so a refresh destroys data, or worse, the backend *reads back* UI-held state to do its work.

### 2.3 Events and Commands Shape the UI

The bus vocabulary of the architecture spec (§5.3–5.4) maps one-to-one onto UI interaction:

- **User intent → command.** A button click, a form submit, a menu action becomes a *command* — directed, imperative, one handler behind the transport surface. Command names in the UI read exactly as the contract spells them (`SubmitOrder`, not `submitOrderButtonClicked`).
- **View update → event.** What the view renders changes when an *event* says something happened — past tense, broadcast, carrying a correlation id when it answers a command.

The UI never invents second names for contract concepts. If the backend calls the event `order.created`, the UI does not call it `newOrderArrived` in its state layer — one concept, one name, everywhere from wire to component. Renames happen in the contract, in one place, in the same change.

> **Good** — `SubmitOrder` command with correlation id; `order.created` event updates the projection; the pending entry resolves.
> **Bad** — the UI polls an endpoint for "the latest orders" after clicking submit because no event was projected for order creation. If the UI needs to know, the bus already knows — project the event; don't teach the UI to poll as a workaround for a missing contract.

### 2.4 Errors Are Values in the UI Too

Every fallible UI operation — command submission, stream connection, config load, contract parse — produces a typed, displayable error value. Nothing throws past a layer boundary; nothing fails silently; no view is ever left in a state with no explanation.

The wire error shape mirrors the architecture spec's `Error<Code>` (§2.7, §11.2–§11.3): a stable `code` the UI can branch on, an optional `severity` (`"recoverable" | "degraded" | "fatal"`) carrying the backend's three-level classification, optional human-readable `message` and `source`, and the `correlation_id` that ties the failure to the attempt. Section 11 defines how these become pixels: the display map, severity mapping, and the never-blank-screen rule.

### 2.5 The UI Is Deployment-Agnostic and Display-Agnostic

One build artifact serves every environment and every approved display class (§10.6). Development, an on-prem operator console, and an internet-facing deployment — whether opened on an ultrawide monitor, a laptop, a vertical split, or a phone — run the **same files**; they differ only in runtime configuration (Section 14), the backend they point at, and browser-side responsive layout. Nothing about the target environment or screen type is compiled in — no per-environment builds, no separate mobile/desktop bundles, no baked-in hostnames, no rebuild-to-repoint.

This is the UI-side echo of the architecture spec's deployment-stage principle (§2.5): there is no forced end stage. A local tool may serve `ui/dist/` from the transport system forever; a public dashboard may grow a CDN. That choice is per-project (D20), declared at planning time, and changing it later touches config and serving — not UI code.

### 2.6 The UI Has a Minimal Public Surface Too

The UI's public surface is small and documented: **its routes** (deep-linkable, §7.2), **its config keys** (Tier 1 schema and the Tier 2 whitelist, §14), and **the projection it consumes** (§6). Anything not in that list is private and may refactor freely. A new view never requires touching the backend; a backend change never requires rewriting views — only regenerating the contract types and honoring the same-change rules.

---

## 3. Stack & Toolchain — Planning-Time Decisions

This spec mandates **nothing** about language, framework, or tooling. It mandates that the stack, once chosen, provides these **capabilities** (the what, never the which):

1. **A typecheckable contract layer.** The UI must be able to express payload and envelope types so that contract drift is caught by a check, not by a user. An untyped codebase can comply only by generating checkable definitions from the projection.
2. **A component model with declarative rendering.** Views are functions of state, not manual DOM surgery.
3. **A reactive state mechanism.** State changes reach the views without hand-wired refresh calls (§8.2's unidirectional flow must be expressible naturally).
4. **A build that emits static artifacts** with content-hashed filenames (§13.1).
5. **A lockfile-backed authoritative manifest** — dependency pins are committed in the UI's native manifest + lockfile (e.g. `ui/package.json` + `pnpm-lock.yaml`), following `base_tech_spec.md` §8's one-authoritative-manifest-per-dependency rule with shared machine caches under `$WS_ROOT/ws-cache/`. "It worked with the versions I had" is not a build.

### D1 — UI language

| Option | Trade-offs |
|---|---|
| Statically typed language compiling to browser JS (e.g. TypeScript, or a typed compile-to-JS language) | Contract types become real, checked types; refactors are safe; codegen from the projection lands as first-class types. Costs: a build step, occasional type gymnastics at the wire boundary. |
| Untyped browser-native script (JavaScript) | Zero build ceremony, fastest start. Costs: contract drift caught at runtime only; §5.5's rules become conventions; scales poorly with contract size. |

**Recommended default:** a statically typed language. The entire value of the contract layer (§6) is mechanical drift detection; an untyped UI converts that into runtime testing burden. Deviate when the UI is genuinely tiny (a single status page) and the team opts into the discipline manually.

### D2 — Component model / view framework

Decision criteria, in order: (1) the team's existing fluency — a stack the team knows beats a theoretically better one; (2) ecosystem maturity for the *app kind* (tables, forms, charts — operator UIs live on mature ecosystems); (3) streaming-update ergonomics — how naturally high-frequency events reach the view (matters for §9's coalescing); (4) bundle discipline and startup cost; (5) hiring/community depth.

| Option family | Notes |
|---|---|
| Established vdom libraries (React, Vue) | Largest ecosystems, most prebuilt table/form/chart tooling, easiest hiring. Conservative defaults for UIs with heavy forms and grids. |
| Fine-grained reactivity frameworks (Solid, Svelte) | Smaller bundles, very fast fine-grained updates — attractive for dense, high-frequency consoles. Smaller ecosystems. |
| Framework-free (Web Components / lit-style) | Maximum longevity, no framework churn; more hand-rolling of app-shaped concerns (routing, state). |

**Recommended default:** the team's existing expertise; absent a constraint, an established vdom library for form-heavy products, a fine-grained framework for stream-dense consoles. The architecture is framework-independent by construction (§4's layers), so this choice is revisable at the cost of `views/` only.

### D3 — State approach

The requirement is §8's separation: server-state projections, view state, session state — three kinds, three owners. Options: a dedicated server-state/cache layer (projections keyed by resource, with invalidation) plus a thin store for view state; a single unidirectional store holding both (simple, but keep the kinds distinguishable); component-local state only (viable only for UIs with no shared server state — rare).

**Recommended default:** server state in a purpose-built projection layer with resource-keyed entries; view state stays component-local until two components provably need it shared. Avoid one global store that mixes server and view state — it recreates the coupling this spec exists to prevent.

### D4 — Build tooling

Options: a dev-server + bundler toolchain (instant HMR, static output — the default shape of modern tooling); the framework's own batteries-included toolchain; no-build native ES modules (viable only for dependency-free micro-consoles).

**Recommended default:** dev-server + bundler. The dev proxy to the backend (§13.2) and the content-hashed static output (§13.1) are non-negotiable deliverables; pick whichever tool provides both with the least ceremony.

**Workspace containerization (`ws-workspaces`).** Projects decide at planning time whether the UI build and dev toolchain runs inside a shared containerized workspace from the `ws-workspaces` GitHub organisation (e.g. `ws-workspaces/web-ts-vite`, cloned directly into `$WS_ROOT/ws-workspaces/<workspace>/` and mounting `$WS_ROOT/ws-cache/`) or on a pinned host toolchain. During planning, scan both `$WS_ROOT/ws-workspaces/` and `gh repo list ws-workspaces` before authoring any new workspace container (`base_tech_spec.md` §3, §8), and record the container-vs-host decision in `project_understanding.md`.

### D5 — Package manager & pin policy

One package manager for the project, lockfile committed, registry pinned. Under `base_tech_spec.md` §3 & §8's **one-authoritative-manifest-per-dependency** rule:

- **Sole authoritative manifest for UI packages:** the UI's native lockfile-backed manifest (`ui/package.json` + lockfile, e.g. `pnpm-lock.yaml`, or root `package.json` in a UI-only project) is the single authoritative manifest for every UI dependency — both third-party packages and promoted reusable UI base libraries. Shared machine caches live under `$WS_ROOT/ws-cache/` (e.g. `$WS_ROOT/ws-cache/pnpm`), never copied into the project's source tree.
- **Multi-language `deps.json` index:** in multi-language repositories, root `deps.json` indexes the UI manifest via its top-level `native_manifests` map (e.g. `"ui": "ui/package.json"`) without duplicating any UI package pins, so `$WS_ROOT/ws-tools/sync` stays the single hydration entry point and phase-gate lifecycle reviews have one starting point.
- **Deliberate additions & CI audits:** dependencies are added deliberately in manifest commits; every new dependency is justified in the task brief that adds it, the same way `deps.json` entries are justified (`system_architecture_spec.md` §13.3). Transitive security audits run in CI alongside the linter (D6).
- **Reusable UI base libraries (`base_tech_spec.md` §8):** any reusable UI primitive or shell library (e.g. `ws-ui-shell-typescript`, `ws-ui-*-typescript`) follows `base_tech_spec.md` §8 end to end: developed in a standalone out-of-tree workshop repository outside `<project-root>/` (never linked from the workshop into the project build), promoted to `ws-base-libs` at first use with a pinned tag, and consumed through the UI's native lockfile-backed manifest identically to third-party packages. Before creating any UI base lib, run the **two mandatory live GitHub org inventory checkpoints** — checking both `$WS_ROOT/{ws-libs,ws-cache,ws-workspaces,ws-sandboxes}` and `gh repo list ws-base-libs`, `ws-workspaces`, `ws-sandboxes` by capability and language across both `<language>`-suffixed and legacy un-suffixed repos: (1) once during planning (recorded in `docs/spec_selection.md` and ratified in `docs/project_understanding.md`), and (2) before creating any base lib mid-project (with explicit lead sign-off). Phase-gate library lifecycle reviews (`base_tech_spec.md` §8) verify pin hygiene, unmerged extension branches, continued justification, and workshop cleanliness at every phase gate.

### D6 — Code quality tooling

Formatter + linter + typecheck exist as **one canonical command**. There is one way to format, one place to fix, zero style debates in review.

**Canonical command set (mirrors architecture spec §3.1).** Every surface — README, task briefs, user-test checklists, CI — invokes the same scripts; no surface invents its own invocation. In multi-language repositories where another language owns top-level `scripts/build.sh`, browser UI scripts are scoped to `scripts/{generate,build,test,lint,dev}_ui.sh` so they never collide with backend or firmware scripts; standalone UI-only projects may use `scripts/{generate,build,test,lint,dev}.sh`:

> **Good (multi-language repo; UI-only repos may drop the `_ui` suffix):**
> ```text
> scripts/generate_ui.sh       # projection/schemas → contract types (when D11 generates them)
> scripts/build_ui.sh          # clean static build into ui/dist/
> scripts/test_ui.sh           # unit + contract tests (with finite timeouts)
> scripts/lint_ui.sh           # format check + lint + typecheck
> scripts/dev_ui.sh            # dev server, proxied to the backend
> ```
>
> **Bad:**
> ```text
> README:   npm run build
> brief:    yarn build --mode staging      # three tools, three flag sets
> CI:       npx vite build                 # nobody can reproduce anyone else's artifact
> ```

## 4. UI Layer Structure

The UI codebase has four layers with the same discipline the architecture spec applies to its include tree (§4): a small public surface per layer, private internals, and physically-enforceable boundaries.

```
ui/
├── src/
│   ├── shell/          # bootstrap, layout regions, error boundaries
│   ├── views/          # components + routes — rendering only
│   ├── state/          # projections of server state + view-state stores
│   │   └── details/    # private state helpers — never imported outside state/
│   ├── client/         # THE transport client — the only network code
│   │   └── details/    # private client internals (reconnect logic, etc.)
│   ├── types/          # contract types — generated or maintained (D11)
│   └── ui-kit/         # shared presentational primitives (buttons, tables, badges)
├── public/             # static assets copied verbatim into the artifact
├── dist/               # build output — the deployable artifact (gitignored, §13.1)
├── tests/              # contract, view, and e2e tests (§12)
├── package manifest + lockfile
└── README.md
```

**Boundary rules** (enforced by the toolchain where possible — lint rules on import paths are the UI's equivalent of build-enforced public/internal scoping):

1. `views/` never imports `client/` — a component that opens a socket is a layering defect (§1's Good/Bad).
2. `client/` never imports `state/` or `views/` — the client is a library: give it envelopes, get back results and callbacks.
3. `types/` imports nothing — it is data definitions only, no logic, mirroring the architecture spec's rule for shared-type surfaces (§7.6: "types and compile-time helpers only").
4. Each layer's `details/` is private to that layer.
5. Third-party UI dependencies are imported where they are used — except any dependency that *talks to the backend* (HTTP client, WS wrapper, auth helper): those are wrapped by exactly one module inside `client/`, mirroring the architecture spec's "any third-party lib that crosses system boundaries is wrapped by exactly one system" (§1).
6. `shell/` is the composition root — the one place that wires `state/`, `client/`, `types/`, and `ui-kit/` together at bootstrap (the UI's user entry point, `system_architecture_spec.md` §7.3; §7.1). It contains no business rendering: that is `views/`' job.
7. `ui-kit/` is presentational only — it imports `types/` and nothing else, never `client/`, `state/`, or `views/`.
8. `shell/` owns viewport-class macro layout, structural transitions across display classes (e.g. persistent side panel ↔ overlay drawer ↔ bottom sheet), and state preservation across resizes or orientation changes (§7.3, §10.6). `views/` and `ui-kit/` adapt to their allocated container via container queries (`@container`) and design tokens — never via scattered raw viewport media queries or user-agent sniffing.

> **Good** — the pending-command lifecycle lives once, in `state/`:
> ```text
> state/orders.submit(form):
>     id = client.command("SubmitOrder", payload)     // client returns correlation id
>     pending.track(id, on_response, on_timeout)
> views/OrderForm reads state.orders.status_for(id)   // pending | confirmed | failed
> ```
>
> **Bad** — every component reinvents the lifecycle:
> ```text
> // In OrderForm: own fetch, own loading flag, own error state.
> // In RefundForm: a slightly different copy.
> // In BulkImport: a third copy with a bug the other two fixed.
> ```
> The second version is three untestable copies of one concern. If two views need the same server interaction, the interaction belongs in the state layer, tested once (§12).

---

## 5. Communicating with the Backend

The transport surface is the UI's only view of the app (§1, invariant 1). This section fixes how the UI binds to it: channels, envelopes, correlation, streams, reconnection. The wire examples are illustrative JSON — the shapes are normative, the encoding (JSON today, something else tomorrow) is whatever the projection says.

### 5.1 Channels and Their Split

| Channel | Carries | Why |
|---|---|---|
| HTTP request/response | commands, one-shot reads, runtime config, uploads | Maps 1:1 onto the bus's command/response semantics; trivially debuggable; caches and status codes come free. |
| WebSocket (or SSE) | event streams — bus events projected to subscribed topics | Push, ordered per connection, low overhead for continuous data. |
| Polling | only where push is impossible (restricted networks, exotic proxies) | Fallback, chosen knowingly — a polling UI must still honor every rule below. |

**D7 — event delivery channel** (this choice is only about the event stream — commands always travel over HTTP per the split above). Options: WebSocket (push, ordered, one persistent connection used for subscriptions — recommended default for operator consoles); SSE (read-only streams over plain HTTP, simpler infrastructure, half-duplex); polling (last resort). **Recommended default:** WebSocket for interactive consoles; SSE when the UI only ever receives streams and the backend prefers plain-HTTP infrastructure; polling only when the deployment environment forbids persistent connections. A project that deliberately moves commands onto the WebSocket as well (fewer connections, one proxy rule) makes that a recorded decision in the project understanding — the command rules below (§5.2) are identical on either transport. The choice is per-project, recorded in the project understanding.

The dev-server proxies all of it (§13.2) so development and production use identical relative paths — no environment-specific URL logic in UI code.

### 5.2 Sending Commands — the Correlation Lifecycle

Every command the UI sends carries the bus envelope from the architecture spec (§5.4), projected to the wire:

```json
{
  "type": "SubmitOrder",
  "source": "ui",
  "timestamp": "2026-09-10T12:00:00Z",
  "correlation_id": "ui-20260910T120000Z-0042",
  "expects_response": true,
  "payload": { "customer_id": "acme", "lines": [{ "sku": "w-1", "qty": 2 }] }
}
```

The envelope carries the architecture spec's full command header (§5.4) — `type`, `source`, `timestamp`, `correlation_id`, `expects_response`, and the optional `target` (absent here: UI commands are addressed through the transport surface, which routes them). By default across this family, wire envelope and payload fields use `snake_case`, timestamps use ISO-8601 UTC strings, and command types use imperative `PascalCase`; the project's API projection/schema (§6) is the project-level tiebreaker if a project overrides any wire encoding or casing.

Normative rules:

1. **The transport client generates every correlation id.** Monotonic per session plus a timestamp or UUID — unique enough to correlate, never meaningful to parse.
2. **The state layer tracks every in-flight command** in a pending table: `{correlation_id, command_type, sent_at, timeout_at}`. Views read pending state from there — never from their own promise bookkeeping.
3. **Timeouts are terminal.** When an entry's deadline passes, it is removed and the view is notified with a timeout error (`§11`). A late response arriving after removal is logged and dropped — **never applied** — because the view has already moved on; applying stale responses is how double-submits and ghost rows happen.
4. **`expects_response: false`** is reserved for intents whose outcome arrives as a subscribed event anyway. Anything the user waits on with visible feedback is a response-expecting command.
5. **No fire-and-forget for user-visible actions.** If the user clicked it, the UI either tracks it to a terminal state or explains why it can't (offline, timeout) — §11's rules apply to every click.
6. **Re-sends are never blind.** A retry — the user's retry affordance or a reconnect (§5.6) — never reuses a correlation id and never re-sends an ambiguous command outright: if the connection dropped before the response, the outcome is genuinely unknown (the command may have landed). The client first reconciles — asks the projection whether the original correlation id already produced its outcome event (§6.1) — and re-sends only when nothing landed or the command type is declared idempotent; otherwise the view gets an explicit *outcome unknown* state and the user decides. Idempotency ownership lives in the projection: it lists which command types are safe to re-send.

```text
UI: client.command("SubmitOrder", payload)  → correlation_id "…-0042"
    pending["…-0042"] = { type: SubmitOrder, timeout: 30s }
Transport → bus: Command{SubmitOrder, correlation_id="…-0042"}
Bus event: order.created (correlation_id="…-0042") → projected to the stream
UI: projection applies order.created; pending entry resolves; view renders confirmed
```

### 5.3 Receiving Events — the Projection Registry

Events arrive on the subscribed topics the projection declares, in the wire envelope below — the architecture spec's event structure (§5.3) projected per §5.5's wire rules. Both envelopes (§5.2's commands and these events) carry the universal `snake_case` header fields — `type`, `source`, `timestamp` (ISO-8601 UTC by default), `correlation_id` — with lowercase dot-case past-tense event names (e.g. `"order.created"`) and `payload` as plain owning data (with the API projection/schema as the project-level tiebreaker):

```json
{
  "type": "order.created",
  "source": "orders",
  "timestamp": "2026-09-10T12:00:01Z",
  "correlation_id": "ui-20260910T120000Z-0042",
  "payload": { "order_id": "o-1001", "total": "42.00" }
}
```

**Subscribing is projection-owned.** The client opens the event channel (§5.1) and subscribes to exactly the topic set the projection declares — over WebSocket, a subscribe frame naming the topics; over SSE, one request per topic group; over polling, a topic parameter per request. The frame/request shape is project-specific and lives in the projection (§6); what this spec fixes is that subscription changes go through the projection and the client — never ad-hoc per component.

The mapping from topic to state change lives in **one place** — the projection registry — never scattered across components:

```text
registry:
    "order.created"        → OrdersProjection.apply_created
    "order.updated"        → OrdersProjection.apply_update
    "model.loaded"         → ModelProjection.set_loaded
    "config.changed"       → UiConfig.apply_diff        (§14)
    "config.requires_restart" → UiConfig.flag_reload    (§14.3)
```

> **Good** — one registry, testable in isolation: publish a synthetic `order.updated` at the registry, assert the projection's resulting shape (§12).
> **Bad** — three components each subscribe to `order.updated` with their own handler and their own idea of what the payload means. When the payload evolves, three bugs ship instead of one fix.

High-frequency topics (logs, metrics) do not hit the projection per event: the client batches them to the render cadence with a bounded buffer — drop-oldest — exactly mirroring the architecture spec's queue-overflow policies (§5.7). A UI that renders 500 log lines per second is not fast; it is unthrottled. Section 9 sets the budgets.

### 5.4 Staying in Sync — Snapshot, Then Stream

**D8 — state sync pattern.**

| Option | How it works | Trade-offs |
|---|---|---|
| **Snapshot-then-stream** (recommended default) | On load and on reconnect: fetch a snapshot per resource, then apply stream deltas on top. | Self-healing by construction — any gap ends at the next snapshot. Slightly more server work per connect. |
| Refetch-on-event | Events act as invalidation signals; views refetch the resource. | Simple; but chatty, laggy under bursts, and every event needs a matching endpoint. |
| Delta patches only | Events carry diffs; client applies them forever. | Most efficient on the wire; requires replay/gap machinery to stay correct — the UI becomes an event-sourcing consumer. Use only when payload volume genuinely demands it. |

**Recommended default:** snapshot-then-stream. It is the client-side twin of the architecture spec's own recovery posture (systems re-snapshot rather than replay history), and it makes reconnection (§5.6) trivially correct: reconnect = re-snapshot, resume stream.

### 5.5 Wire Rules — Serialization Constraints

The UI-side echo of the architecture spec's §5.8: everything crossing the wire is plain, owning data.

- **Payloads are plain structures**: no functions, no class instances, no circular references. If a type cannot be round-tripped through the wire unchanged, it is not a wire type — it belongs in `details/`.
- **Nulls are explicit**: omit the field or use `null` — never an undefined/absent ambiguity for consumers to guess at.
- **Wire JSON field casing is `snake_case` by default** across envelopes and payloads (`correlation_id`, `expects_response`, `order_id`), matching `system_architecture_spec.md` §5.3–§5.4; the API projection/schema (§6) is the project-level tiebreaker if a project opts into another convention.
- **Timestamps are ISO-8601 UTC strings** by default (the API projection/schema is the project-level tiebreaker if a numeric epoch format is chosen); the UI formats to the user's locale at render time, never before.
- **Enums and error codes are stable string literals** matching the backend's names (`"CardDeclined"`, not `3` — `PascalCase` by default to match the family's language specs, with the API projection fixing the exact wire spelling per project) — greppable, diffable, self-documenting in logs.
- **Error payloads** mirror `Error<Code>` and `system_architecture_spec.md` §11.2–§11.3: `{ code, severity?, message?, source?, correlation_id? }` where `severity` is `"recoverable" | "degraded" | "fatal"` (on wire failure events, `correlation_id` may sit on the outer event envelope alongside `error: { code, severity, message?, source? }`, as fixed by the projection). The `code` is the stable key the UI branches on; `message` is display text, **never parsed** — the moment logic depends on the text of a message, the backend can no longer fix a typo.

### 5.6 Reconnection and Resilience

- Streams reconnect with exponential backoff and jitter; the UI shows a **stale-data indicator** the entire time (§11.2's Degraded presentation) — the user must never read a frozen view as live truth.
- On reconnect: **re-snapshot, then resume the stream** (D8's default makes this automatic). Events missed during the gap are not replayed client-side; the snapshot is the recovery. If the deployment needs gapless delivery, that is a backend requirement (a replay-capable stream) — a contract decision, not a UI trick.
- Commands that fail at the transport level (offline, disconnect) surface as recoverable errors at the action site; the user retries with a fresh correlation id. Nothing silently re-queues user intent — the user decides, and sees what they decided.

### 5.7 Sessions and Auth (conditional)

Applies only if the transport surface requires authentication. Defaults, overridable at planning time (**D9**): tokens live in memory for the session with a renewal flow against the auth surface; browser storage holds tokens only when the project's threat model explicitly accepts it — and that acceptance is recorded in the project understanding, not assumed. Expired-session handling follows §11: a recoverable, explainable state with a re-authentication affordance — never a blank screen, never an infinite redirect. Local operator consoles with no auth skip this section entirely.

## 6. The Contract Layer — the API Projection

The architecture spec gives user code one public contract (§7.1 — a single user-facing surface; in C++23, the single header `user_api.h`, `cpp23_tech_spec.md` §8). The browser world's equivalent is the **API projection**: the single, complete description of what the app exposes to browsers.

### 6.1 What the Projection Contains

- Every **endpoint**: method, path, purpose, request and response schema, and the error codes it can return.
- Every **stream topic**: name, payload schema, and the bus event(s) it projects.
- Every **command type**: name, payload schema, expected response event(s), timeout guidance, and whether the type is idempotent (safe to re-send — §5.2's reconcile rule), plus the outcome lookup by correlation id that makes reconcile possible.
- Every **error code** the UI may receive, with its severity class (§11.2) and recovery hint — the same catalog discipline as the architecture spec's §6.3: every code carries its meaning and typical recovery, never "an error occurred."
- **Auth requirements** per surface element (or the explicit statement that none exist).
- A **contract version**.

If a view needs something not in the projection, the projection grows first — planned, versioned, recorded — and the view follows. The projection is owned by the backend side, changes with the backend, and is the artifact both sides review when the surface changes.

**D10 — where the projection lives.** Options: (a) generated from the backend's own route/type definitions, so doc and code cannot drift [recommended wherever the backend can emit it]; (b) a hand-maintained `docs/api_projection.md` under the same-change rule — surface change and projection update land in the same commit, exactly like the architecture spec's error-catalog rule (§6.3); (c) a machine-readable schema file as source of truth, with the human-readable doc generated from it. **Recommended default:** (c) when the tooling exists, (b) otherwise. What is never acceptable: a surface described only in code comments or chat history.

### 6.2 Contract Types and Client Generation

**D11 — how the UI consumes the projection.** Options: (a) generate the typed client and payload types from the projection (recommended when the projection is machine-readable — drift becomes a build error, which is the entire point of the contract layer); (b) hand-write types with contract tests guarding the drift (§12.1) — acceptable for small or fast-moving surfaces where codegen tooling for the chosen UI language doesn't exist. Criteria: projection stability, surface size, availability of a generator for the language chosen in D1.

### 6.3 The Error Display Map

The UI maintains one table mapping every projected error code to its presentation: a user-safe message key and a severity route (`"recoverable" | "degraded" | "fatal"`, aligned with §11.2). Unknown codes hit the fallback: generic message + detail disclosure (§11.3), honoring the wire payload's `severity` when present. The map is UI code, but its keys come from the projection — when the projection adds a code, the map is updated in the same change that regenerates the client. This is the same discipline as the architecture spec's catalog policy: two places, one change, no drift.

### 6.4 Contract Versioning and the Change Checklist

Within a version, surface changes are **additive**: new topics, new optional fields, new codes. Renames, removals, and semantic changes are breaking — they bump the contract version. The UI and backend expose their versions (§13.5), and the shell warns on an incompatible pairing.

**Every contract change walks the same checklist** (part of the task brief for any task that touches the surface):

1. Projection updated (and regenerated doc, if D10 chose generation).
2. Contract types regenerated (D11) — build breaks where the surface truly changed.
3. Error display map checked — new codes get entries, dead codes removed.
4. Reconnect/snapshot behavior verified for the changed resource.
5. Contract version bumped if any change was breaking.

---

## 7. App Shell and Navigation

### 7.1 The Bootstrap — the UI's User Entry Point

The shell bootstrap is the UI's user entry point (`system_architecture_spec.md` §7.3) — a thin ~15-line composition root that starts the world and does nothing else. Roughly:

```text
bootstrap():
    config = await load_runtime_config()        // Tier 1 (§14) — fail → fatal screen (§11)
    session = restore_session(config)           // auth only if in scope (§5.7)
    mount_shell(config)                         // layout regions, error boundaries
    start_router()                              // route = views, per D12
    start_streams(config)                       // client connects, snapshot-then-stream
    // from here: the shell reacts — it does not fetch, compute, or orchestrate
```

> **Good** — the bootstrap wires; every concern lives in its layer. Adding a view changes no bootstrap code.
> **Bad** — the bootstrap prefetches business data, owns theme logic, or duplicates the pending table. A bootstrap that "just this once" fetches orders is the first domino of a hidden app layer.

### 7.2 Routes — the UI's Public Surface

**D12 — routing style.** Options: path-based routes (recommended default — clean URLs, standard tooling, shareable links); hash-based routes (only when served from static hosts without rewrite rules); in-memory navigation (kiosk/embedded only — no deep links). Whichever is chosen: **routes are part of the UI's public surface** (§2.6) — documented, deep-linkable, and restorable. Reloading any route lands the user back in that view with its server state re-projected (snapshot-then-stream makes this free); anything view-only (draft forms, open panels) may reset on reload.

The shell owns the routes the app must always have: **not-found** (with a way back), **fatal-error** (§11.2), and — when auth is in scope — the session-expired route. Every content route renders inside the shell's error boundary, so a broken view is a contained message, not a white page.

### 7.3 Shell Regions and States

The shell defines the layout regions (navigation, content, status/banners) and the app-level states that overlay them: loading (first load only — streams take over after), offline/stale banner (§5.6), fatal state. Navigation between views never blocks on a backend round-trip: the view renders from projections that are already warm or renders its own loading state; the shell does not gate navigation on "is the data here yet."

**Multi-display shell transitions (single- and multi-screen).** When a user resizes the browser window, drags a split-screen boundary, rotates a device, or moves the window between monitors, the shell transitions dynamically between approved display classes (§10.6) without discarding route context, unsaved form drafts, active selection, open overlay content, or keyboard focus. In multi-screen applications, every route inherits the same shell transition contract so secondary views never degrade differently from the primary screen.

---

## 8. State and Data Flow

### 8.1 Three Kinds, Three Owners

Section 2.2's table is the ownership law; this section is how it stays true day-to-day.

### 8.2 Unidirectional Flow

Two inputs change UI state, and only two:

```text
   user intent                      backend event
        │                                 │
        ▼                                 ▼
   state layer  ──► client ──► transport   projection registry (§5.3)
        │        (command,                     │
        │         correlation)                 ▼
        ▼                              state layer updates
   render ◄──────────── views read projections ◄────┘
```

No component writes a projection directly; no event handler lives in a view; no render path mutates server state. When this holds, every bug is reproducible from the two inputs alone — which is exactly what makes the contract tests of §12.1 possible.

> **Good** — `OrderForm` dispatches `state.orders.submit(form)` and renders whatever the projection says.
> **Bad** — `OrderForm` appends the submitted order to a shared list on success: now the projection and the view disagree about the truth, and the next event double-applies.

### 8.3 Bounded History — the Client-Side Ring Buffer

The architecture spec's ring-buffer guidance (§5.2) applies verbatim in the browser:

- **Streams with order that matters** — log consoles, metric charts, event inspectors — keep a **bounded client-side buffer** (drop-oldest, size from config, §14). New subscribers to a view see the window; older data ages out by design.
- **Latest-value views** — status badges, health, progress — keep the latest value only. Buffering 256 "session active" events is the same waste the architecture spec calls out, in a smaller memory budget.

> **Good** — `log_tail` = bounded 1000-entry buffer, drop-oldest, batched to render cadence.
> **Bad** — an unbounded array appended per event, trimmed "when someone notices lag." Browsers do not have overflow policies; the UI must choose one deliberately.

### 8.4 Optimistic Updates

**D13 — optimistic update policy.** Options: (a) **pessimistic by default** (recommended for operator consoles): click → pending indicator → event confirms → view updates. Slower-feeling, never wrong; (b) optimistic for designated low-risk actions: view updates immediately, reconciled by correlation id, rolled back on the matching failure event or timeout. Criteria: how often commands actually fail, how latency-sensitive the interaction is, whether multiple users act on the same resources concurrently (concurrency makes optimism a lie told to other users). Whichever policy: **every optimistic write names its rollback path in the same task brief that adds it.**

### 8.5 Derived Data and Single Caching

Data the view computes from projections (totals, filters, sortings) is computed at render time or in a memo — never stored as new state that can drift from its source. Each server resource has exactly one projection entry; no shadow copies of "orders, but sorted" — a second copy of the same server state is a second state to keep truthful.

## 9. Rendering and Performance

Performance is specified the same way the architecture spec specifies queue depths: universal rules, project-tuned budgets.

**D14 — performance budget tier.** The project picks one tier at planning time; the tier's numbers appear in CI checks and user-test checklists:

| Tier | Fits | Interaction latency | First meaningful render | Stream handling |
|---|---|---|---|---|
| Relaxed | LAN operator console, internal tool | < 200 ms | < 3 s | batch 4–10 Hz |
| Standard | typical web app | < 100 ms | < 2 s | batch to frame cadence |
| Strict | public/high-traffic | < 50 ms | < 1 s | batch + virtualization enforced in CI |

Normative rules, independent of tier:

1. **Coalesce high-frequency updates to render cadence.** Five hundred events per second render as one view update per frame with a bounded buffer — the UI-side mirror of §5.7's overflow policies. Unthrottled reactivity is a bug, not a feature.
2. **Virtualize long lists.** Any list that can exceed a few hundred rows (logs, orders, events) renders a window, not the whole dataset.
3. **Lazy-load heavy views.** Routes beyond the first screen load on navigation; chart/map/editor bundles do not ride along with the login page.
4. **No synchronous layout work in event handlers** — batch reads and writes; never interleave DOM measurement with mutation in a loop, especially during continuous window resizes, orientation changes, or virtual-keyboard viewport shifts.
5. **Measure before optimizing** — the budgets above are what make "slow" an observable fact instead of a feeling. A performance check that compares against D14's numbers runs in CI (§12) alongside lint.

## 10. UX Systems — Styling, Theming, Accessibility, i18n, Multi-Display

### 10.1 Styling

**D15 — styling approach.** Options, described by capability so the choice survives tool churn: (a) utility-class system (fast, consistent, tokens-as-classes; verbose markup); (b) scoped component styles / CSS modules (co-located, collision-free, framework-agnostic); (c) a prebuilt design-system package (fastest to a polished operator UI; less bespoke); (d) plain global CSS with a naming convention (zero tooling; discipline-intensive). Criteria: token support (§10.2), bundle discipline, debuggability, team fluency. **Recommended default:** (a) or (b), both token-first. Whichever is chosen: no runtime-injected styles that cannot be inspected in dev tools, and no styling approach that requires the backend to know anything.

### 10.2 Design Tokens and Theming

Colors, spacing, typography, and density are defined **once** as tokens; views consume tokens, never raw values. Theming is a token set swap: light/dark/high-contrast are data, not stylesheets.

**D16 — theming scope.** Options: light only; light + dark (recommended default for operator consoles — consoles live in dark rooms); light + dark + density variants (compact/comfortable — worth it for data-dense tables). A user-chosen theme is a Tier 2 preference (§14); the default comes from Tier 1 config. When coarse-pointer or mobile display classes are in scope (D22), density variants never override the minimum touch-target floors in §10.6.

### 10.3 Accessibility

Universal minimums — these are **not** decision points; they hold at every budget tier:

- Full keyboard operability; visible focus everywhere; no keyboard traps.
- Every control has an accessible name; state changes are announced to assistive technology.
- Text contrast meets 4.5:1 (3:1 for large text and UI furniture).
- Motion honors the user's reduced-motion preference; nothing essential is conveyed by animation alone.

**D17 — target level.** Recommended default: WCAG 2.2 AA as the acceptance bar, checked in the user-test checklist (gate 4) for new views. Projects may target A (explicitly looser) or AAA on specific flows; the choice is recorded, not assumed.

### 10.4 Internationalization

**D18 — i18n scope.** Default: out of scope (single-locale). If in scope: all strings externalized into a catalog (no string literals in views), no sentence concatenation (full-sentence keys with placeholders), locale-aware date/number formatting at render time, locale-aware collation for sorted lists. Pseudo-localization runs in CI to catch hardcoded strings before they ship.

### 10.5 View State Conventions

Every asynchronous view implements the **four-state contract** (§11.1) with consistent presentation: loading (skeleton when > ~300 ms, spinner when shorter), empty (what this view shows, and the action that fills it), error (§11), data. Consistency is the requirement: one dictionary of states, reused — not a bespoke loading experience per component.

### 10.6 Multi-Display Contract, Boundary Fidelity & Dynamic Transitions

One build artifact serves every approved screen class (§2.5), and display adaptation stays strictly inside the browser — the backend and API projection never special-case viewport size or device type (§2.1).

**D22 — Supported display classes & input posture.** At planning time, every project explicitly tags all six orientation-aware display bands as `Primary`, `Supported`, or `Out-of-Scope` (never left silently inferred), and records any intentional narrow/mobile capability limits (e.g. full parity vs. observe/triage-only):

| Display Class | Viewport Rule (Width + Orientation) | Min–Max Span to Hold | Structural Reflow Contract |
|---|---|---|---|
| **1. Ultrawide / Large Desktop** | `width >= 1600px` | `1600px` → target ultrawide cap (e.g. `2560px` / `3440px`) | Workspace `max-width` bounds and `45–75ch` reading measures so panes and labels never stretch into unreadable strips. |
| **2. Standard Desktop Landscape** | `1280px–1599px` AND `orientation: landscape` (`W >= H`) | `1280px` ↔ `1599px` | Full multi-pane App Shell without clipped headers, crushed sidebars, or orphaned whitespace at either edge. |
| **3a. Split-Screen / Tablet Landscape** | `900px–1279px` AND `orientation: landscape` (`W >= H`) | `900px` ↔ `1279px` | Horizontal-first: collapse secondary chrome, keep the primary canvas wide, convert persistent side panels to overlay drawers. |
| **3b. Tight Split / Portrait Tablet / Vertical Monitor** | `640px–899px` (any) **OR** `900px–1440px` AND `orientation: portrait` (`H > W`) | `640px` ↔ `899px` (any) and `900px` ↔ `1440px` (portrait) | Vertical-first stack (captures 50% 1080p splits `960×1080`, portrait tablets, and `1080×1920` / `1440×2560` vertical monitors) with zero horizontal scroll. |
| **4. Mobile Web Portrait** | `360px–639px` | `360px` ↔ `639px` | Single-column flow, stacked summary cards for wide tables, touch-safe bottom sheets/drawers, safe-area padding. |
| **5. Short-Height Landscape** | `max-height: 500px` | `<= 500px` height | Unstick secondary toolbars, filter bars, and footers so scrollable content retains usable vertical height. |

**Normative multi-display rules** (apply to single-screen consoles and to **every route** of multi-screen applications):

1. **Intra-class min-to-max visual fidelity.** Every approved display class must stay visually faithful to its design reference across its **full min-to-max span** — not only at a single midpoint viewport. Tight minima (`360px`, `640px`, `900px`, `1280px`, `1600px`) must never wrap controls off-screen, clip text, or create unintended horizontal scroll; wide maxima (`639px`, `899px`, `1279px`, `1599px`, ultrawide) must never leave distorted aspect ratios, stretched inputs, or broken visual hierarchy.
2. **Natural, dynamic transitions across classes.** Moving across adjacent approved display boundaries (continuous window resize, split-pane dragging, portrait ↔ landscape rotation) must feel progressive and intentional rather than abrupt:
   - Use fluid intermediate sizing (`minmax()`, `clamp()`, flex-wrap, `@container`) so layouts scale smoothly up to each boundary before stepping cleanly into the next class structure.
   - Keep orientation-aware boundaries gap-free and overlap-free so resizing by `1px` never triggers layout oscillation or unstyled dead zones.
   - Preserve active route, scroll anchor, unsaved drafts, open inspector/modal content, and keyboard focus across class crossings (e.g. an open desktop drawer morphs cleanly into a bottom sheet or stacked pane without closing or losing edits).
3. **Viewport & scroll hygiene.** Use dynamic viewport units (`100dvh`, never rigid `100vh`), `env(safe-area-inset-*)` on sticky mobile chrome, `overscroll-behavior: contain` on overlays/sheets, `scrollbar-gutter: stable` on scrolling regions, and `scroll-padding` matching sticky headers/bars so keyboard focus is never obscured (WCAG 2.4.11).
4. **Coarse-pointer & input parity.** Whenever Classes `3a`, `3b`, or `4` are `Primary` or `Supported`: enforce `>=44×44px` minimum tap targets (`>=8px` spacing) and `>=16px` form inputs; ban hover-only actions or tooltips; provide single-pointer tap and keyboard alternatives for every drag, pan, zoom, or splitter-resize gesture (WCAG 2.5.7); never lock orientation unless strictly essential (WCAG 1.3.4); support reflow without 2D scrolling down to `320px` CSS width when mobile is in scope (WCAG 1.4.10).
5. **Relationship to visual blueprints / design references.** Design references (e.g. `docs/ui-blueprints/<screen-slug>/` concepts, wireframes, or HTML reality checks) serve as conceptual and visual guides steering the implementer; this section turns those references into verifiable engineering, planning (`project_plan.md`), and testing (`testing_spec.md`) requirements.

## 11. Errors and UX States

### 11.1 The Four-State Contract

Every async view implements `loading | empty | error | data`. **No blank screens, ever** — a view that renders nothing because "the data wasn't there yet" has chosen the wrong state. The four-state contract is the UI-side form of the architecture spec's rule that every fallible operation returns a value the caller can act on: a view is always in exactly one of the four states, and each state's presentation is defined up front, in the view's plan brief.

### 11.2 Severity Mapping

Backend error categories (`system_architecture_spec.md` §11.2–§11.3) — carried on the wire as `severity: "recoverable" | "degraded" | "fatal"` — map directly to UI presentations:

| Situation / wire `severity` | Presentation | Recovery affordance |
|---|---|---|
| `"recoverable"` — a command failed, a timeout fired | Inline, at the action site: message + what to do | **Retry** re-sends with a fresh correlation id |
| `"degraded"` — stream disconnected, stale data, partial capability | Persistent banner at shell level | Reconnect / refresh snapshot; the rest of the UI stays usable |
| `"fatal"` — config failed to load, boot contract violated | Full-screen state; the app cannot proceed | Reload; detail disclosure for support (§11.3) |

### 11.3 Presenting Backend Errors

The display map (§6.3) turns `{ code, severity?, message?, source?, correlation_id? }` (where `severity` is `"recoverable" | "degraded" | "fatal"`) into pixels:

1. Look up `code` in the display map → user-safe message + severity route.
2. **Unknown code** → generic message ("Something went wrong") + a **detail disclosure** containing the raw `message`, `source`, `correlation_id`, and timestamp. The disclosure exists so a user pasting its contents to support is instantly actionable — the correlation id is copyable.
3. **Never** show raw JSON/stack traces as the primary message; **never** swallow an error into silence; **never** blame the user ("invalid input" without saying which input, or why).
4. Timeouts and offline are recoverable errors with the same dignity as backend failures — §5.6's stale indicator and §11.2's inline retry are their presentations.
5. **Narrow & short-viewport resilience:** Shell-level degraded banners must wrap cleanly without pushing primary workspace content off-screen on narrow (`360px`) or short-height (`<=500px`) viewports, and error detail disclosures must scroll within their container without clipping the copyable `correlation_id`.

> **Good** — "Payment failed — the card was declined (issuer code 51). Try another card." Details ▸ `code=CardDeclined · corr=ui-…-0042 · src=PaymentSystem::charge_card`
> **Bad** — a red toast reading `Error 500` that vanishes in three seconds, or a console-only `console.log(err)` while the view sits on stale data. The first hides the recovery; the second hides the failure from the one person it happened to.

## 12. Testing the UI

The UI joins the family's testing discipline (`base_tech_spec.md` §13; `system_architecture_spec.md` §6.4) and its four-gate model (`base_tech_spec.md` §9; `system_architecture_spec.md` §16.8) — it does not invent its own. Time is a test dimension (`base_tech_spec.md` §13): every test that can hang carries an explicit finite timeout, and performance budgets (D14) are verified with explicit headroom. The universal rules below say **what must be testable**; the project's `testing_spec.md` (doc 3) says when, how, and on which gates, exactly as it does for backend or firmware code.

### 12.1 Three Levels

1. **Contract tests** — the transport client and projection registry against a scripted mock transport: envelope shapes (§5.2), correlation lifecycle (send → resolve; timeout → terminal; late response → dropped and logged), reconnection → re-snapshot (§5.6), registry topic → projection updates (§5.3). This level is the UI's equivalent of testing a system standalone against an in-process bus — no real backend, no network, deterministic, running under explicit finite per-test and hook timeouts (with deterministic fake timers wherever command timeouts, reconnect backoff, or render-cadence batching are exercised).
2. **View tests** — a view renders all four states (§11.1) from given projection inputs; the error display map resolves known codes and the fallback handles unknown ones (§11.3); keyboard paths work; a11y names exist; and reusable views and `ui-kit/` components hold their layout cleanly at their tightest and widest container bounds. No network — state comes from fixtures shaped by the contract types, running under the same explicit finite per-test and hook timeouts so no dangling promise or open handle can stall CI.
3. **End-to-end smoke (including min/max boundary & transition sweep)** — the real backend, real transport: the happy path and one failure path of each critical flow, deliberately shallow to catch integration drift (auth, proxying, serving, contract pairing). In addition, for **every screen/route in scope** (single-screen and multi-screen apps alike), L3 runs against a **Viewport Min/Max & Transition Matrix** derived from D22 and recorded in `testing_spec.md`:
   - **Min & Max Edge Verification:** Visit each screen at both the **minimum** and **maximum** viewport dimensions of every `Primary` and `Supported` display class (e.g. `360×800` and `639×900` for Class 4; `640×900`, `899×900`, and `1080×1920` for Class 3b; `900×640` and `1279×800` for Class 3a; `1280×720` and `1599×900` for Class 2; `1600×900` and target ultrawide cap for Class 1). Assert zero unintended horizontal overflow (`scrollWidth <= clientWidth`), no clipped or occluded primary controls, and visual alignment against the screen's design reference (via visual regression baselines or structured layout assertions defined in `testing_spec.md`).
   - **Cross-Class Dynamic Transitions:** Programmatically resize and rotate across adjacent approved class boundaries (`1 ↔ 2 ↔ 3a ↔ 3b ↔ 4` and landscape ↔ portrait) while a view is active (including with an open overlay or unsaved draft). Assert zero boundary dead-zone errors, no lost route/draft state, and intact focus management.
   - Every e2e test, navigation, and action runs under explicit finite timeouts so stalled backends or missing elements fail loudly instead of hanging.

### 12.2 Tooling and Targets

**D19 — test tooling, browser targets & viewport matrix.** Runner and e2e tool are free choices; the recommendation is: the same runner for levels 1–2 (configured with explicit finite per-test and hook timeouts), one e2e tool for level 3 (configured with explicit finite per-test and action timeouts), an **evergreen browser policy** — current and previous major versions of the evergreen browsers (plus any explicit customer requirement, recorded) — and the project's **Viewport Min/Max & Transition Matrix** (exact min/max W×H pairs per approved D22 class, target ultrawide cap, and visual-reference comparison method, e.g. screenshot diffing vs. structured bounding-box/overflow assertions + Gate-4 visual audit). Explicit timeout budgets, CI performance-budget thresholds (D14), and the viewport matrix are recorded in `project_understanding.md` and `testing_spec.md`. CI runs levels 1–2 on every change and level 3 on stage/phase gates, mirroring how the architecture spec scopes integration tests to gates 3–4.

### 12.3 Always-Tested List

Whatever the tooling, these behaviors are pinned by tests in every project:

- Unknown error code → fallback presentation (the map's default arm).
- Disconnect → stale indicator; reconnect → re-snapshot → consistent view (verified within finite test timeouts).
- Every view's four states render (even if only via fixtures).
- Config fail-loud behavior (§14.2) — an invalid Tier 1 key is visible in dev.
- Command timeout → terminal state → retry affordance (verified deterministically within finite test timeouts).
- **Min & max edge fidelity per screen and display class:** Every route/screen renders without unintended horizontal overflow, clipped controls, or visual-reference regressions at both the minimum and maximum bounds of every `Primary` and `Supported` display class (D22).
- **Dynamic cross-class transitions:** Resizing or rotating across adjacent approved display classes preserves route context, unsaved input drafts, open overlay content, and focus with zero dead-zone flicker.
- **Narrow-viewport overlay & touch reachability:** Drawers, bottom sheets, and modals remain reachable, focus-trapped, scrollable, and dismissible at the narrowest supported width (`360px` when Class 4 is in scope).

### 12.4 The Four Gates on a UI Artifact

The architecture spec's gates (§16.8) map onto UI checkpoints as follows; a UI stage's gate checklist names its concrete tests on top of these:

| Gate | For a UI artifact |
|---|---|
| 1 — Build | Clean static build into `ui/dist/` **plus** the lint/format/typecheck pass — the canonical `scripts/*_ui.sh` set (or `scripts/*.sh` in UI-only repos; §3, D6), one invocation everywhere |
| 2 — Unit tests | Levels 1–2 (contract tests + view tests, including container-extreme layout checks) passing within explicit finite per-test and hook timeouts |
| 3 — Integration | Level 3 (end-to-end smoke + Viewport Min/Max & Transition Matrix for every screen introduced or modified in that stage) passing against the real backend within explicit finite e2e timeouts |
| 4 — User test | The user clicks through the real app against the real backend from the user-test checklist across all `Primary` and `Supported` display classes — explicitly spot-checking each screen's **min and max** bounds against the design reference and sweeping live **continuous resize & orientation-flip transitions** to confirm they feel natural and dynamic. The gate-4 checklist grows per §16.8's phase-scoped cadence (`base_tech_spec.md` §13) |

**Project plan (`project_plan.md`) integration.** Every single-screen or multi-screen UI stage and screen task brief in `project_plan.md` lists its active D22 display classes, links its visual reference/blueprint (if present), and schedules per-screen min/max edge verification and continuous cross-class transition checks explicitly in its Gate 2–4 acceptance checklist — preventing responsive verification from being deferred to a late polish phase.

**Phase-gate pass criteria (`base_tech_spec.md` §9; `system_architecture_spec.md` §16.8).** A phase containing UI work closes its phase gate only when: (1) every constituent task has closed gates 1–2 and every constituent stage has closed its stage gate (including gate 3 e2e smoke and min/max + transition matrix sweeps where applicable), (2) the phase's library lifecycle review has run across the UI's native lockfile-backed manifest and any reusable UI base libraries (pin hygiene, branch-ref register, continued justification, and workshop cleanliness — `base_tech_spec.md` §8), (3) the lead has executed and signed off on the accumulated phase-scoped gate-4 user-test checklist against the running app (including min/max visual fidelity and dynamic transition feel), and (4) the closing commit is tagged.

## 13. Build, Serving, and Deployment

### 13.1 The Artifact

The build emits **static files with content-hashed filenames** into `ui/dist/` — gitignored, rebuilt by `scripts/build_ui.sh` (or `scripts/build.sh` in UI-only repos; D6), never hand-edited. One build serves all environments and all approved display classes (§2.5): the artifact contains no environment names, no baked API URLs, no per-deployment branches.

### 13.2 Serving

**D20 — serving model.** Options:

| Option | Fits | Notes |
|---|---|---|
| **Transport system serves `ui/dist/`** (recommended default) | Operator consoles, internal tools, single-deployment products | Zero extra infrastructure — the transport surface ships the UI the way it ships the API, serving the `ui/dist/` artifact owned by this spec (§1, §4). |
| Separate static host / CDN | Public traffic, many concurrent users, geographic spread | The artifact is still environment-agnostic; only config (§13.3) and cache headers change. |
| Dev server with proxy | Development only | Proxies API + streams to the backend, so dev paths equal prod paths. |

### 13.3 Runtime Configuration Endpoint

The backend serves the UI's Tier 1 config (§14.1) at a documented path at runtime. This is what makes one-build-serves-all true: the same artifact points at whichever backend serves it config. Build-time environment injection is allowed only for values that genuinely cannot vary at runtime — and each one is a recorded exception in the project understanding.

### 13.4 Source Maps

**D21 — source maps policy.** Options: hidden-but-uploaded (maps built, uploaded to the error tracker, never served — recommended default: real stack traces for support, nothing exposed to users); public (small internal tools where the trade-off is accepted); disabled (smallest artifact, hardest debugging). Recorded, not assumed.

### 13.5 Versions

The UI and the backend both expose their versions (UI: build metadata; backend: the projection's contract version, §6.4). The shell surfaces both (e.g., an about affordance) and warns visibly on an incompatible contract pairing. "Works against which backend?" must always have a one-glance answer.

## 14. UI Configuration — Three Tiers

The architecture spec's three-tier config (§8.1) maps directly onto the browser:

| Tier | Source | Owner | Can set |
|---|---|---|---|
| 0 — Code defaults | in UI source | UI developers | baseline value for every key |
| 1 — Runtime config | `config/ui.json` served by the backend (§13.3) | developers | any key in the UI's config schema |
| 2 — User preferences | browser storage | the app user | only keys the UI whitelists as user preferences |

**Resolution order: code default → runtime config → user preference.** Same shape, same discipline as the architecture spec's §8.

Examples of each tier's shape: Tier 1 — default refresh intervals, feature toggles, default theme, stream buffer sizes, performance-budget overrides; Tier 2 — chosen theme, density, table column layouts, reduced-stream-rate preference.

**Viewport-safe Tier-2 clamping.** User preferences that affect geometry or density (e.g. compact density, sidebar collapse state, splitter widths, visible table columns) must clamp safely or scope per display class so a saved desktop preference never breaks layout proportions or drops touch targets below `44×44px` when opened in a tight split or on mobile (§10.6).

### 14.1 The UI Config Schema

The UI declares its config schema: every key, its type, its default, and whether it is `user_preference` (Tier 2-eligible) and/or `requires_reload`. The schema lives with the UI code and is the contract between the UI and whoever edits `config/ui.json` — usually the same person deploying the app, which is why Tier 1 stays developer-owned. The marker is named `requires_reload` here and `requires_restart` in the architecture spec's schemas — one concept, two names at the two ends of the seam: the wire keeps the architecture's spelling (the `config.requires_restart` topic, §5.3), the UI schema keeps `requires_reload` (a view reload, not a process restart). §17's concept map records the pairing.

**Where `config/ui.json` lives.** It is a UI-owned Tier-1 file: it ships with the UI artifact and is served by the transport surface (§13.3); the UI's config module is its sole reader and validator (this section). If hot changes are in scope, the project decides at planning time which watcher emits `config.changed` for it — the transport surface or the architecture's config system — and records that in the project understanding's UI section (§16.3); the UI consumes the diff the same way either way (§5.3).

### 14.2 Fail Loud (mirrors architecture spec §8.3, with one declared browser deviation)

`base_tech_spec.md` §7 (and `system_architecture_spec.md` §8.3) fixes the family's fail-loud rule: a non-whitelisted or invalid value is rejected and named — never silently ignored. The UI applies that rule without softening to everything the user controls, and records one **explicit deliberate browser deviation from `base_tech_spec.md` §7** (per `base_tech_spec.md`'s preamble) for Tier 1 runtime config where aborting backend startup is impossible:

- **Tier 2 (user preferences) — strict `base_tech_spec.md` §7 semantics, no deviation.** Writes go only to whitelisted keys; an unknown key is **rejected and surfaced** (a visible error, never a swallowed log) — the whitelist is never a silent filter. This is the direct analogue of the architecture spec's user-override whitelist (its §8.3 fail-loud clause, which is aimed at the user tier — and this spec follows that placement).
- **Unknown Tier 1 key *(deliberate browser deviation from `base_tech_spec.md` §7)*** → development: console error + visible indicator; production: a mandatory visible degraded-config indicator + structured log, then continue with the Tier 0 default. **Rationale:** a browser tab cannot abort backend startup the way a backend process aborts `initialize()` on a rejected config, and turning one stray Tier 1 key into a blank fatal screen is a worse operator failure than a degraded banner — but the degradation is **always shown**, never logged-only. Silently ignoring it would convince the operator a setting took effect when it didn't — the exact failure `base_tech_spec.md` §7 forbids.
- **Invalid Tier 1 value** → fall back to the Tier 0 default + structured log + the same mandatory visible degraded-config indicator; never accept-and-guess.

### 14.3 Reload Semantics (mirrors §8.4's `requires_restart`)

Most config keys hot-apply (theme, intervals, buffer sizes — the config.changed diff reaches the projection registry, §5.3). Keys marked `requires_reload` show a persistent "reload to apply" affordance instead of applying — the honest UI for values that cannot change mid-session.

> **Good** — operator edits `config/ui.json`, sets `"stream_rate": "low"`; the diff arrives as `config.changed`; the projection applies it; the log view's cadence changes without a reload.
> **Bad** — the UI re-reads the whole config on every event, or accepts `{"theme": "midnight"}` when its schema says light/dark — silently rendering a broken token set and telling no one.

## 15. Good vs Bad — Comprehensive Reference

**Architecture & Layers**

| Good | Bad |
|---|---|
| All backend traffic flows through `client/`, the single transport module | Views open sockets / call fetch directly |
| Layers import downward: views → state → client → types | `client/` imports `state/`, or anything imports `views/` |
| A third-party backend-talking lib is wrapped by exactly one `client/` module | Two layers each import the same HTTP library their own way |
| Adding a view never changes the bootstrap | The bootstrap prefetches business data |
| UI code under `ui/`, artifact `ui/dist/` gitignored | Build output committed; hand-edited bundles |

**Communication**

| Good | Bad |
|---|---|
| User intent → `SubmitOrder` command with correlation id | Click → fire-and-forget POST with no tracking |
| Every in-flight command in the pending table, timeouts terminal | Promise chains per component; late responses applied to moved-on views |
| Events consumed via the projection registry, one place | Five components subscribe separately with five payload interpretations |
| Snapshot-then-stream; reconnect = re-snapshot | Client-side event replay or "gap = hope" |
| `order.created` named identically on wire, state, docs | UI renames contract concepts ("newOrderArrived") |

**Contract**

| Good | Bad |
|---|---|
| The API projection is the source of truth, versioned | Surface documented in code comments or chat |
| Contract drift is a build error (generated types) | Contract drift is a user finding it |
| Error codes branchable; `message` never parsed | UI string-matches on message text |
| Additive changes within a version; breaking = new version | A field rename shipped as "minor" |
| Projection + client + error map updated in one change | Three commits, a window of drift |

**State**

| Good | Bad |
|---|---|
| Server state is a disposable projection | Refresh destroys data the backend never had |
| Bounded buffers (drop-oldest) for log/metric streams | Unbounded arrays trimmed when lag is noticed |
| Latest-value views keep the latest value only | 256 buffered "session active" events |
| Derived data computed at render/memo | "Sorted orders" stored as second state |
| One projection entry per server resource | Shadow copies in components |

**Errors & UX States**

| Good | Bad |
|---|---|
| Four states per async view; no blank screens | Blank page while "loading" |
| Unknown code → generic + detail disclosure with correlation id | Raw JSON dump as the user message |
| Recoverable → inline retry; Degraded → banner; Fatal → full screen | Every error is a 3-second toast |
| Offline shows a stale-data banner | Frozen view reads as live truth |
| Timeouts are terminal and retried with a fresh id | Silent re-queue of user intent |

**Performance & UX Systems**

| Good | Bad |
|---|---|
| Streams coalesced to render cadence | One render per event at 500 events/s |
| Lists beyond a few hundred rows virtualized | 10,000 DOM rows "because users scroll" |
| Tokens for color/spacing/typography; themes are data | Hard-coded hex values across views |
| Keyboard paths and a11y names in every view | "We'll add a11y before launch" |
| Strings externalized when i18n in scope | Concatenated sentences ("5 " + noun + "s found") |

**Responsive & Multi-Display**

| Good | Bad |
|---|---|
| Orientation-aware D22 classes (`3a` landscape vs. `3b` portrait) with zero gaps | Width-only breakpoints that squash `1080×1920` vertical monitors or `960×1080` splits into side-by-side desktop panes |
| `shell/` owns class transitions; `views/` & `ui-kit/` use `@container` + tokens | Scattered viewport media queries or `navigator.userAgent` checks inside components |
| `100dvh`, safe-area insets, `>=44px` touch parity, zero hover-only actions | Rigid `100vh`, hidden hover-only row icons, `<16px` mobile inputs |
| Min & max bounds of every approved class + live cross-class resize transitions tested on every screen (L3 + Gate 4) | Testing only one desktop midpoint (`1440px`) on the home screen and leaving edges, transitions, and secondary routes unverified |
| Tier-2 layout/density prefs clamp safely per viewport class | Restoring a `480px` desktop sidebar width onto a `390px` phone viewport |

**Configuration & Testing**

| Good | Bad |
|---|---|
| Code default → runtime config → user preference | One config blob; per-environment rebuilds |
| Unknown Tier 1 key fails loud in dev | Setting silently ignored, operator misled |
| `requires_reload` shows a reload affordance | Config applied halfway mid-session |
| Contract/view tests with a mock transport | "Testing = click around on Friday" |
| UI joins the four-gate model; user clicks the checklist | A separate, weaker UI gate nobody records |

## 16. Planning-Time Question Catalog

This section is the document's ask-the-user centerpiece: every decision point marked **D1–D22** above, consolidated. It is used during the questioning rounds for `project_understanding.md` (doc 2) whenever a browser UI is in scope.

### 16.1 How to Run the Rounds

- **Targeted, not exhaustive** — the same rule the architecture spec sets for questioning rounds (§0.1). Two to four rounds: round one covers scope and stack (Group A + the serving model D20, which shapes everything); round two covers contract binding and state (Groups B–C); round three covers UX systems, multi-display classes, and testing (Groups D–E); leftovers close in a final pass.
- **Stack acceptance comes first (`base_tech_spec.md` §2; `system_architecture_spec.md` §0.1 — dual-entry rule).** Stack acceptance is settled at the first point it is needed: normally doc 2's first round, or during doc 1's assembly whenever the language layer cannot close without it (because language specs follow the project's languages). In either case, the lead's stack state — full, partial, or none — is established and the stack is reviewed with options, a recommendation, and stated concerns; the lead decides, the discussion is mandatory (an *accepted* stack, not an *agreed* one), and the decision, options considered, and any stated objections are recorded in `project_understanding.md`. When stack acceptance happened during doc 1's assembly, doc 2's first round **ratifies** it (re-stating the decision and its recorded objections) rather than re-opening it, unless the lead explicitly revisits. Group A's answers fill in the UI slice of that accepted stack, and any place where the UI stack sits badly against the accepted backend stack (contract generation, shared languages, serving model) is exactly the kind of concern the acceptance discussion must surface.
- **Language-spec defaults handoff (`typescript_tech_spec.md`).** When `typescript_tech_spec.md` is also in the assembled spec set, it supplies the concrete defaults for **D1** (TypeScript 5.x strict ESM), **D4** (Vite + `tsc --noEmit`), **D5** (`pnpm` + committed `pnpm-lock.yaml` + `$WS_ROOT/ws-cache/pnpm`), **D6** (Biome + `tsc --noEmit` via canonical scripts), and **D19** (Vitest + one e2e tool with finite timeouts, evergreen browser policy) — doc-2 questioning rounds inherit those defaults rather than re-asking them unless the lead overrides.
- **Every question arrives with its options and a recommendation** — the lead accepts a default or overrides with a reason. This spec's recommended defaults are chosen so that accepting all of them yields a coherent, conservative product.
- **Every answer is recorded in the project understanding before doc 2 is accepted** — the self-sufficiency rule (§0): no later work depends on conversation history.
- **Unanswered items default to the recommendation and are flagged** as `assumed default` in the project understanding — visible assumptions, never silent ones.

### 16.2 The Catalog

**Group A — Stack & Toolchain** (§3)

| ID | Question | Options (condensed) | Recommended default |
|---|---|---|---|
| D1 | UI language *(concrete default supplied by `typescript_tech_spec.md` when in set)* | Typed-to-JS language / untyped JS | Typed |
| D2 | Component model / framework | vdom libs / fine-grained reactivity / framework-free | Team's existing expertise; else vdom for forms-heavy, fine-grained for stream-dense |
| D3 | State approach | Server-state projection layer + local view state / single store / component-local only | Dedicated projection layer |
| D4 | Build tooling & workspace container *(concrete default supplied by `typescript_tech_spec.md` when in set)* | Dev-server + bundler / framework toolchain / no-build ESM; `ws-workspaces` container (e.g. `web-ts-vite`) vs. pinned host | Dev-server + bundler; scan `$WS_ROOT/ws-workspaces/` and `gh repo list ws-workspaces` during planning |
| D5 | Package manager, pins & UI base libs *(concrete default supplied by `typescript_tech_spec.md` when in set)* | npm / pnpm / yarn — sole authoritative native manifest + committed lockfile (`$WS_ROOT/ws-cache/`); root `deps.json` `native_manifests` index in multi-language repos | One manager + committed lockfile; UI base libs via `ws-base-libs` after two-checkpoint inventory |
| D6 | Quality tooling & canonical scripts *(concrete default supplied by `typescript_tech_spec.md` when in set)* | Formatter + linter + typecheck as one command | Canonical `scripts/*_ui.sh` set (or `scripts/*.sh` in UI-only repos) |

**Group B — Contract & Communication** (§5, §6)

| ID | Question | Options (condensed) | Recommended default |
|---|---|---|---|
| D7 | Event delivery channel | WebSocket / SSE / polling | WebSocket for consoles; SSE for read-only streams |
| D8 | State sync pattern | Snapshot-then-stream / refetch-on-event / delta patches | Snapshot-then-stream |
| D9 | Auth & token storage (if auth in scope) | Memory + renewal / browser storage | Memory + renewal; storage only with recorded threat-model acceptance |
| D10 | Projection location & format | Generated doc / hand-maintained markdown / schema + generated doc | Schema + generated doc; else hand-maintained under same-change rule |
| D11 | Client & type consumption | Generated typed client / hand-written types + contract tests | Generated when machine-readable projection exists |

**Group C — Structure, State & Performance** (§7, §8, §9)

| ID | Question | Options (condensed) | Recommended default |
|---|---|---|---|
| D12 | Routing style | Path / hash / memory | Path-based |
| D13 | Optimistic update policy | Pessimistic default / optimistic for designated low-risk actions | Pessimistic for operator consoles |
| D14 | Performance budget tier | Relaxed / Standard / Strict | Relaxed (internal), Standard (public) |

**Group D — UX Systems & Multi-Display** (§10)

| ID | Question | Options (condensed) | Recommended default |
|---|---|---|---|
| D15 | Styling approach | Utility classes / scoped styles / design-system package / plain CSS | Token-first utility or scoped styles |
| D16 | Theming scope | Light only / light+dark / + density | Light + dark |
| D17 | Accessibility target | WCAG 2.2 A / AA / AAA on named flows | AA |
| D18 | i18n scope | Out of scope / in scope (catalog, locale formatting) | Out of scope unless required |
| D22 | Supported display classes & input posture (§10.6) | Explicit `Primary` / `Supported` / `Out-of-Scope` tags across Classes `1, 2, 3a, 3b, 4, 5` + ultrawide max-width cap + narrow/mobile capability scope | Desktop (`2`) Primary; `1, 3a, 3b` Supported; `4, 5` decided per user context (never silently inferred) |

**Group E — Testing & Quality** (§12)

| ID | Question | Options (condensed) | Recommended default |
|---|---|---|---|
| D19 | Test tooling, finite timeouts, browser targets & viewport matrix *(concrete default supplied by `typescript_tech_spec.md` when in set)* | Runner choice + finite timeouts / e2e tool + finite timeouts / evergreen vs explicit browser list / Viewport Min/Max & Transition Matrix derived from D22 + visual-reference check method | One runner for L1–2, one e2e tool, explicit finite timeouts on all tiers, evergreen + recorded extras, and full D22 min/max + cross-class transition matrix |

**Group F — Build, Serving & Config** (§13, §14)

| ID | Question | Options (condensed) | Recommended default |
|---|---|---|---|
| D20 | Serving model | Transport system serves ui/dist / static host / CDN | Transport system serves |
| D21 | Source maps | Hidden-but-uploaded / public / disabled | Hidden-but-uploaded |

### 16.3 Where the Answers Land — the Project Understanding's UI Section

```text
## UI (browser) — only when a browser UI is in scope
- Scope & users: who uses the UI, from where, on what networks
- Stack (D1–D6): the chosen answers (plus workspace container decision, native manifest / `$WS_ROOT/ws-cache/` setup, and ratified UI base-lib reuse/extend/create inventory from `docs/spec_selection.md`) + any overrides with reasons
- Contract binding (D7–D11): channel split, sync pattern, projection location,
  generation choice — plus a pointer to the projection itself
- Views & routes (D12 + behavior contracts): per-view behavior contracts at
  understanding altitude — what each control does, which commands it sends,
  which events it renders (this is doc 2's depth ladder, not this spec's)
- State & performance (D13, D14): update policy, budget tier
- UX systems (D15–D18): styling, theming, a11y target, i18n
- Display classes & transitions (D22): explicit Primary / Supported / Out-of-Scope
  tags across Classes 1, 2, 3a, 3b, 4, 5, ultrawide cap, narrow/mobile capability
  scope, and expected cross-class transition posture
- Visual reference / blueprint pointer (optional): path(s) to conceptual design
  guides (e.g. `docs/ui-blueprints/<screen-slug>/`) used as visual references for
  `project_plan.md` and `testing_spec.md`
- Testing (D19): tooling, targets, Viewport Min/Max & Transition Matrix, gate mapping
- Serving & config (D20, D21): serving model, source maps
- Config home: who serves and watches `config/ui.json` when hot changes are in scope (§14.1)
- Assumed defaults: any D-item the lead did not answer, flagged
```

### 16.4 The Depth Ladder Still Applies

This spec stops at the architecture altitude, exactly where the architecture spec does. A view's **behavior contract** — "the Submit button sends `SubmitOrder` with the form's fields; `order.created` opens the confirmation; `order.failed` shows the error line with the reason" — is `project_understanding.md` material (doc 2), per the architecture spec's §0.1. Which components realize it, how the projection is structured internally, and what the tests assert are `project_plan.md` (doc 5) and implementer material.

> **Good — understanding altitude:** *The orders view lists orders and refreshes live; the Approve button sends `ApproveOrder` for that order; success re-renders the row from `order.updated`; failure shows an inline error with retry.*
> **Bad — too fine:** *The Approve button dispatches a thunk that sets `approving=true`, then calls `client.post` with a JSON body of…* — that is the code with extra steps.
> **Bad — too coarse:** *The orders view manages orders.* — no commands, no events, no failure routing; two implementers would build two different views.

## 17. Relationship to system_architecture_spec.md — the Concept Map

Every mechanism in this document exists because the architecture spec has a counterpart behind the transport surface. The mapping is the quickest way to check that a UI design decision stays consistent with the system it browses:

| system_architecture_spec.md concept | This spec's counterpart |
|---|---|
| The public contract — the single user-facing surface (§7.1; C++23: `user_api.h`) | The API projection — the single documented browser surface (§6) |
| Transport system's HTTP/WebSocket servers | The UI's only touchpoint (§1, §5.1) |
| Events: past-tense, broadcast, correlation ids (§5.3, §5.5) | Projection registry — event → state update in one place (§5.3) |
| Commands: imperative, one handler, `expects_response` (§5.4) | User intent → command; pending table; terminal timeouts (§5.2) |
| `Error<Code>` values with code/message/source (§2.7, §11) | Wire error shape `{ code, severity?, message?, source?, correlation_id? }` → display map + severity mapping (§5.5, §6.3, §11) |
| Error severity: Recoverable / Degraded / Fatal (§11.2–§11.3) | Wire `severity: "recoverable" \| "degraded" \| "fatal"` → inline retry / shell banner / full-screen state (§11.2) |
| Three-tier config + user-override whitelist (§8.1, §8.3) | UI config tiers + fail-loud rules, with §14.2's declared Tier 1 browser deviation (§14) |
| `requires_restart` escalation (§8.4) | `requires_reload` affordance (§14.3) |
| Hot reload via field-level diff (§8.4) | `config.changed` diff applied through the registry (§5.3, §14.3) |
| Ring buffers with overflow policies (§5.2, §5.7) | Bounded client history; coalescing to render cadence (§8.3, §9) |
| Serialization constraints for Stage 3+ (§5.8) | Wire rules: plain owning data, `snake_case` envelopes, ISO-8601 UTC timestamps, stable `PascalCase` error codes — projection is tiebreaker (§5.5) |
| Deployment stages, no forced end stage (§2.5) | Serving options, no forced CDN (§13.2) |
| One-authoritative-manifest discipline: `deps.json` + `$WS_ROOT/ws-libs/` for unmanaged ecosystems, `native_manifests` index (§13; `base_tech_spec.md` §8) | Native lockfile-backed UI manifest (`ui/package.json` + lockfile) with `$WS_ROOT/ws-cache/` as sole authoritative manifest for UI packages (indexed in root `deps.json` `native_manifests` without duplicating pins); reusable UI base libs follow `ws-base-libs` standalone workshop → promote → manifest flow (§3) |
| Four-gate model & phase-gate pass criteria: build / unit / integration / user test (`base_tech_spec.md` §9, §13; §16.8) | UI joins the same gates (with explicit finite test timeouts, D22 min/max & dynamic transition verification, and phase-gate library lifecycle reviews) — the user test is the user clicking the app across approved display classes (§12) |
| Canonical command set, one vocabulary (§3.1) | `scripts/*_ui.sh` (or `scripts/*.sh` in UI-only repos) — one invocation everywhere (§3) |
| Companion top-level directories in the §16.3 layout tree | This spec owns the top-level `ui/` root and its internal layers when matched (§1, §4) |

**Precedence and conflicts.** `base_tech_spec.md` is the root authority for the entire family: where any layer appears to conflict with `base_tech_spec.md`, `base_tech_spec.md`'s rule stands until the lead deliberately amends it (`base_tech_spec.md` preamble & §14), unless a spec states and justifies an explicit deviation (such as §14.2's Tier 1 browser fallback). Across the browser/backend seam, the sibling architecture spec (`system_architecture_spec.md` or `embedded_system_spec.md`) governs everything behind the transport surface; this spec governs everything in the browser; the API projection (§6) is the seam. When a change moves a concern across the seam — "the UI computes the total" becomes "the backend emits the total" — that is a planning decision, recorded in the project understanding, made once, never improvised mid-task on either side. If this spec and its sibling architecture spec ever appear to conflict at the seam (without contradicting `base_tech_spec.md`), the more restrictive contract applies until planning resolves it — the same posture the architecture spec takes toward its own accepted docs (§0.1): a statement that contradicts an accepted doc is wrong until the doc is changed.

**Adoption checklist for a new project.** (1) Record `web_ui_tech_spec.md` (with evidence of the browser transport surface) in `docs/spec_selection.md` when assembling doc 1 (row `1c` already appears in `system_architecture_spec.md` §0's family map). (2) If a browser UI is in scope, run §16.1's rounds during doc 2 planning (inheriting concrete D1, D4, D5, D6, and D19 defaults when `typescript_tech_spec.md` is in the set); record answers per §16.3, including explicit **D22** display-class tags and any visual reference/blueprint pointers so `testing_spec.md` immediately inherits the Viewport Min/Max & Transition Matrix. (3) Treat the projection (§6) as a first-class deliverable of the transport surface's plan stages. (4) Let the UI's plan stages (views, state, client, contract types) flow through the same Phase → Stage → Task discipline as everything else, ensuring every single-screen or multi-screen UI stage in `project_plan.md` carries per-screen min/max edge verification and continuous cross-class transition checks in Gates 3–4 alongside §12's test levels, finite timeouts, and phase-gate pass criteria.

---

## Amendments

| What broke | Why | Rule | Where |
|---|---|---|---|
| *(None recorded yet — failure-mode-first entries land here per `base_tech_spec.md` §14.)* | — | — | — |

## Change Log

| Change | Where |
|---|---|
| Initial version: universal companion spec for browser-based UIs — layers and boundaries, transport binding with correlation lifecycle, API projection as the UI-side `user_api.h`, three-tier UI config, four-state error UX, planning-time decision catalog D1–D21 with recommended defaults, concept map to the architecture spec | All |
| Wire contract settled: commands confirmed on HTTP, with WebSocket-carried commands as an explicit recorded variant (D7 scoped to the event stream); the command envelope gains `timestamp` and the full architecture-spec header; a normative event envelope added (universal header fields + plain-owning payload); the subscription protocol named and left projection-owned | §5.1, §5.2, §5.3 |
| Fail-loud semantics made honest: Tier 2 rejects-and-surfaces exactly like the architecture spec's user-override whitelist (its §8.3 clause is aimed at the user tier — mapping fixed); Tier 1's single softening is now stated as a softening with a visible degraded-config indicator, never logged-only | §14.2 |
| Re-send safety added: no blind re-sends of ambiguous commands; reconcile by correlation id through the projection before retrying; idempotency declared per command type in the projection | §5.2, §6.1 |
| `requires_reload`/`requires_restart` declared one concept across the seam (wire keeps the architecture's spelling); `config/ui.json` given a named home — UI-owned Tier 1 served by the transport surface, hot-change watcher chosen at planning time | §14.1, §16.3 |
| `shell/` and `ui-kit/` folded into the layer model: import table rows plus boundary rules 6–7 (shell = composition root; ui-kit = pure presentation) | §1, §4 |
| Four-gate mapping table added for UI artifacts (gate 1 = build + lint/typecheck, 2 = contract + view tests, 3 = e2e smoke, 4 = user clicks the app) | §12 |
| `docs/api_projection.md` carved out of the "no new per-project doc" rule as D10(b)'s named exception | §0 |
| Stack-acceptance cross-reference (architecture spec §0.1) added to the planning rounds; project-root-is-the-app and repository-topology cross-references added | §16.1, §1 |
| Broken internal pointers repaired (`flag_reload` §14.4 → §14.3; fail-loud §14.3 → §14.2) | §5.3, §12.3 |
| Language-split cross-references: the architecture spec is now `system_architecture_spec.md` (language-agnostic) and C++23 mechanics live in `cpp23_tech_spec.md`; §0's suggested map row joins the layered set as a 1c architecture-layer row; §1 concept map restated language-neutral where it named C++ artifacts | §0, §1, §6, §17 |
| Reconciled with `base_tech_spec.md`, `system_architecture_spec.md`, `embedded_system_spec.md`, and `typescript_tech_spec.md`: broadened pairing beyond `system_architecture_spec.md` to cover any browser transport surface including `embedded_system_spec.md` device/host UIs and Web Debug & Observability Tool (Preamble, §0); fixed stale `ui/` pointers so this spec owns `ui/` when matched (§1, §13.2, §17); aligned manifest authority to one-authoritative-manifest-per-dependency (`ui/package.json` + lockfile + `$WS_ROOT/ws-cache/`, indexed via root `deps.json` `native_manifests`), added `ws-workspaces` planning scan, and aligned reusable UI base libs to `ws-base-libs` standalone workshops, two-checkpoint live GitHub org scans, and phase-gate lifecycle reviews (§3, §12.4, §16, §17); added `docs/spec_selection.md`, dual-entry stack acceptance, multi-language vs. UI-only script naming, `typescript_tech_spec.md` D1/D4/D5/D6/D19 defaults handoff, and updated Adoption Checklist item 1 (§0, §3, §16.1–§16.2, §17); replaced wire `recoverable?` with 3-level `severity?: "recoverable" \| "degraded" \| "fatal"`, standardized error-code casing to `PascalCase` (`"CardDeclined"`), and confirmed wire defaults with API projection as tiebreaker (§2.4, §5.2–§5.3, §5.5, §6.3, §11.2–§11.3, §17); formalized §14.2 Tier-1 softening as a deliberate browser deviation from `base_tech_spec.md` §7 and restored `base_tech_spec.md` as root authority in §17 precedence; added explicit finite test timeouts and phase-gate pass criteria (§12.1–§12.4); removed residual C++ phrasing (§4, §7.1, §12); added `## Amendments` lane (`base_tech_spec.md` §14) | Preamble, §0–§7, §11–§14, §16–§17, Amendments |
| Added orientation-aware Multi-Display Contract (`§10.6`, `D22`) covering Classes `1, 2, 3a, 3b, 4, 5` with `shell/` vs. `@container` reflow ownership (`§4` rule 8, `§7.3`), viewport/touch/a11y hygiene, narrow-viewport error resilience (`§11.3`), and viewport-safe Tier-2 config clamping (`§14`); extended `§12` (L2, L3, `D19`, Always-Tested, Gates 3–4, and `project_plan.md` hooks), `§15`, `§16`, and `§17` to require single- and multi-screen min/max edge visual fidelity against design references and dynamic cross-class transition verification | §0, §2.1, §2.5, §4, §7.3, §9, §10.2, §10.6, §11.3, §12, §13.1, §14, §15, §16, §17 |
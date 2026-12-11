# typescript_tech_spec.md — Language Specification (TypeScript)

This document specifies how a project built on this family of specs is realized in **TypeScript** — strict-mode, ESM: language standards and compiler flags, toolchain, naming, module and import mechanics, error-value form, interface signatures, code generation, dependency-manifest mechanics, and concrete build and layout mechanics. It is a **language spec** of the layered set and is read **alongside** `base_tech_spec.md` and the architecture spec(s) it pairs with — `web_ui_tech_spec.md` for browser code, `system_architecture_spec.md` for process-based software — never instead of either. The base and the architecture specs state the rules; this spec states how TypeScript realizes them.

This document is **language-bound on purpose and domain-free**. It fixes TypeScript mechanics — the strictness flag set, the module model, the import roots, the package and build targets, the `deps.json` consumption and type-generation path — and never a product or a domain: no system responsibility, no business type, no user-facing feature appears here. Every name a code block or tree contains (paths, type names, package names) is normative for the mechanics it illustrates; the domain names a project fills in beside them come from `project_understanding.md`.

It applies to every project written in TypeScript — browser-side and Node-side code alike. When a project contains no TypeScript code, this document is ignored in its entirety. (A product with C firmware carries `embedded_c_tech_spec.md` for that side — one language spec per language, never bundled.)

Per-project answers flow in one direction: the universal mechanics are fixed here, and the toolchain decision points this spec defers (UI framework choice, type-generator pin, task scripts, browser support matrix — §14) are answered once at planning time and recorded in `project_understanding.md`, from which they become the project's canonical command set. Nothing downstream re-opens them.

One boundary sentence closes the set: the base and architecture specs state the rules; this spec states how TypeScript realizes them.

## 0. Document Map — How This Spec Joins the Set

Realizes base_tech_spec.md §1. The set assembles per project in three layers — **base** (always), one **language spec** per language the project is written in, then the **architecture specs** the project matches. This file is the language layer (1b) for TypeScript:

| # | Document | Path | Scope | Created |
|---|---|---|---|---|
| 1a | base_tech_spec.md | `docs/base_tech_spec.md` | Language-agnostic shared ideas — process, principles, contracts, planning | Once, reused; mandated in every set |
| 1b | typescript_tech_spec.md (this doc) | `docs/typescript_tech_spec.md` | TypeScript realization of the base — standards, toolchain, naming, module mechanics, build mechanics | Once, reused; in the set for every TypeScript project |
| 1c | architecture specs + companions (e.g. `system_architecture_spec.md`, `web_ui_tech_spec.md`) | `docs/…` | Architecture layers, contracts, deployment, workflow | Once, reused |

A project written in several languages carries several language specs — one per language, never bundled. A multi-language project closes the language layer only when every project language has a spec.

**What this spec does NOT create.** No new per-project doc, no new log, no parallel plan. Its only per-project trace is the toolchain answers it defers, recorded in `project_understanding.md` (§14) exactly like every other planning answer. Everything else here is written once and reused.

**Self-sufficiency.** Every accepted doc carries everything needed to use it; this spec never says "see the conversation". Cross-references of the form `system_architecture_spec.md §N` use that document's stable section numbers, `web_ui_tech_spec.md §N` the UI companion's, and `base_tech_spec.md §N` the base's; internal `§N` references are to this document. A statement that contradicts an accepted doc is context pollution and is wrong.

---

## 1. Scope & Boundaries

This spec owns the **TypeScript mechanics** of the family — the concrete realization of every rule the base and architecture specs state:

| Owned here | Realization |
|---|---|
| Language & standards | TypeScript 5.x, the strictness flag set, ESM modules, one file extension (§2) |
| Toolchain | pnpm, `tsc`, Vite, Vitest, Biome — scripts, canonical commands, pins (§3, §14) |
| Naming | `ws-<name>` packages, `@user`/`@system` roots, PascalCase types, `<Name>ErrorCode` sets (§4) |
| Module mechanics | The two authored roots, import spellings, the import-rules table, internal modules (§5) |
| Error-value form | `WsError<Code>`, `Result<T, E>`, aliases, where the type lives (§6) |
| Interface signatures | `ISystem`, `App` — the exact TypeScript surfaces (§7, §8) |
| Code generation | `user_types.ts` assembly, wire-type generation, build dependency wiring (§8, §9) |
| Manifest mechanics | `deps.json` fields and how the pnpm/`tsc` tooling consumes them (§10) |
| Build/test mechanics | Vite build targets, Vitest suites, standalone lib builds (§3, §11) |
| Concrete layout | The TypeScript entries of the project tree (§12) |

This spec **never** decides: which systems exist, what their contracts are, what a deployment stage is, or how messages flow — that is architecture shape, fixed by `system_architecture_spec.md` (and `web_ui_tech_spec.md` for browser surfaces) and per project in `project_understanding.md`; and never how work is organised — doc creation, planning, briefs, gates, git, agents are `base_tech_spec.md`'s rules (realized here only where TypeScript mechanics attach to them, e.g. §10, §13). What building a real project teaches lands in this document's Change Log in failure-mode-first form — base_tech_spec.md §14's amendment rule, applied to the language layer.

> **Good** — this spec fixes the shape of the lifecycle call: `initialize(configPath: string, userOverridesJson: string | undefined): Result<void, SystemError>` (§7). **Bad** — this spec decides which systems implement it, or what `initialize()` means for a storage system: that is architecture and domain, and lives one layer up.

## 2. Language & Standards

Realizes system_architecture_spec.md §3. The project targets **TypeScript 5.x in strict mode, as ESM**. The compiler-flag baseline is fixed here and is never relaxed; a project's `tsconfig` files extend it:

```jsonc
// tsconfig.base.json — the strictness baseline. Projects extend it; no flag below
// is ever switched off. Extra flags may be added (D11) — relaxation is not an option.
{
  "compilerOptions": {
    "target": "ES2022",                  // modern target; never a downlevel target
    "module": "ESNext",
    "moduleResolution": "bundler",
    "lib": ["ES2022"],                   // browser packages add "DOM", "DOM.Iterable"

    "strict": true,
    "noUncheckedIndexedAccess": true,    // index access yields T | undefined
    "exactOptionalPropertyTypes": true,  // optional means absent, never explicit undefined
    "noImplicitOverride": true,          // overriding members say `override`
    "noFallthroughCasesInSwitch": true,
    "noImplicitReturns": true,

    "verbatimModuleSyntax": true,        // `import type` is the only type-only edge
    "isolatedModules": true,
    "forceConsistentCasingInFileNames": true
  }
}
```

The project's modules are ESM: `"type": "module"` in every `package.json`. The feature discipline:

- **Discriminated unions** — the result/error form (§6), message payloads (§9), and state shapes. A union with a literal tag beats a class hierarchy for anything that crosses a boundary.
- **`unknown` + narrowing type guards** — every untyped input (`JSON.parse`, wire decode, user input, config files) lands as `unknown` and is narrowed before use. `any` is forbidden without a recorded justification comment naming the reason; unchecked downcasts (`x as T` on `unknown`, `as unknown as T`) are forbidden entirely — the one permitted cast is one that sits immediately behind a runtime guard (§15.7).
- **`readonly` fields** on every shared and wire type (§9); mutable state lives inside system implementations, not in data that crosses them.
- **`satisfies`** — config tables, route maps, and error-display maps are checked against their type without widening (§15.7).
- **`as const` registries** — message-type names and code sets are frozen literal tables, never mutable strings (§9).
- **String-literal unions instead of `enum`.** TypeScript `enum`s are non-erasable syntax, fight `verbatimModuleSyntax`/`isolatedModules`, and serialize badly; `<Name>ErrorCode` is a union of string literals (§4, §6).
- **ES private fields (`#impl`)** for hidden implementation state (§8).
- **`async`/`await` + `AbortSignal`** for cancellable work; long work offloads per system_architecture_spec.md §5.7 and announces completion as an event.
- **Named exports only.** No default exports anywhere — they make generated re-exports (§8.5) and codegen ambiguous.
- **One file extension.** `.ts` everywhere. `.tsx` is permitted only for the UI framework's component files when D9 chooses a JSX-based framework (§14) — never both spellings for the same kind of module.

> **Good** — one module system, one extension, typed at the boundaries. **Bad** — loose typing and mixed module styles:
> ```ts
> import { loadConfig } from "@system/systems/config/config_system";   // Good: ESM, named, typed
> import type { ConfigSnapshot } from "@system/systems/config/config_types";  // Good: type-only edge
> const cfg = JSON.parse(raw) as any;                                  // Bad: unchecked downcast (§2)
> import legacy from "./legacy";                                       // Bad: default export (§2)
> import "./legacy.js";                                                 // Bad: .js authoring style under bundler resolution
> ```

## 3. Toolchain & Automation

Realizes system_architecture_spec.md §3 and §3.1. The universal toolchain is **`pnpm` + `tsc` + Vite + Vitest + Biome**:

| Role | Tool | Fixed here |
|---|---|---|
| Package manager | `pnpm` | Lockfile-pinned installs; `pnpm-lock.yaml` committed; CI installs with `--frozen-lockfile` |
| Type check / lib build | `tsc` | `tsc --noEmit` is the type gate; lib packages emit declarations + ESM into `dist/` |
| Build / dev server | Vite | Static, content-hashed output (`web_ui_tech_spec.md` §13.1); dev server with the backend proxy (`web_ui_tech_spec.md` §13.2) |
| Tests | Vitest | Unit, contract, and view levels 1–2 (`web_ui_tech_spec.md` §12.1); e2e is one separate tool (D5) |
| Lint + format | Biome | One canonical check: format + lint + import restrictions (§5, §8.6); `tsc --noEmit` runs beside it |

This spec deliberately does **not** mandate a UI framework, a wire-type generator, a task-script shape, or a browser support matrix — those are project decisions with project-scale consequences, answered at planning time (§14) and recorded in `project_understanding.md`. The answers become the project's **canonical command set**, used verbatim by humans, agents, CI, and docs. The decision points:

- **Package manager & pins (D1)** — `pnpm` with a committed lockfile is the default; a deviation changes every documented invocation and is recorded.
- **Task automation scripts (D2)** — are common tasks (generate, build, test, lint, format, dev) wrapped in scripts under `scripts/` at the project root? Every command that appears in a brief, a user-test checklist, or CI invokes the script, never the raw underlying command.
- **Toolchain pins (D3)** — the exact TypeScript 5.x minor and the Node LTS major are pinned and changed deliberately, never by whatever a developer has installed.
- **Build & dev tooling (D4)** — Vite is the default (dev server + static content-hashed build); the content-hashed artifact and the dev proxy (`web_ui_tech_spec.md` §13.1–§13.2) are non-negotiable deliverables.
- **Test tooling (D5)** — Vitest for levels 1–2; one e2e tool for level 3 (`web_ui_tech_spec.md` §12.2, D19).
- **Quality tooling (D6)** — Biome (default) or ESLint + Prettier; either way exactly one canonical check.
- **Type generator pin (D8)** — which pinned generator turns schemas/projections into TypeScript types (§9).
- **README surface (D12)** — `README.md` presents the canonical command set and never invents its own invocations.

Good — one canonical command set everywhere:

```text
README, task briefs, user-test checklists, and CI all say:
  pnpm install --frozen-lockfile
  scripts/generate.sh     # deps.json + schemas → generated types (§8.5, §9) — never hand-edited
  scripts/build.sh        # tsc --noEmit + Vite build (ui/dist/ when a browser UI is in scope)
  scripts/test.sh         # Vitest — unit + contract + view tests
  scripts/lint.sh         # Biome check (format, lint, import restrictions) + tsc --noEmit
```

Bad — every surface invents its own invocation:

```text
README:      npm run build
a task brief: yarn build --mode staging
CI:          npx vite build
# Three tools, three lockfiles, three flag sets — nobody can reproduce anyone else's artifact.
```

## 4. Naming & Conventions

Realizes system_architecture_spec.md §14.3 and §16.7 (lib naming, uniform consumption) in TypeScript. The package root is `ws-` (workspace): base-lib packages are named `ws-<name>`, exactly as their repositories, so a consumer's import statement is identical before and after promotion and across version bumps. A different root is a global find-and-replace. The naming surface is fixed:

| Artefact | Name | Example |
|---|---|---|
| Base lib package (repo name) | `ws-<name>` | `ws-error`, `ws-eventbus`, `ws-config` |
| Base lib import | package specifier, subpaths `ws-<name>/<sub>` | `import { ok } from "ws-error"` |
| Public root specifier | `@user/<module>` (§5) | `@user/api`, `@user/types` |
| Internal root specifier | `@system/<path>` (§5) | `@system/isystem`, `@system/systems/model/model_types` |
| Type / interface | PascalCase | `ModelSystem`, `HealthStatus`, `AppStatus` |
| Contract interface | `I<Pascal>` | `ISystem`, `IApp` |
| Function / method / field | camelCase | `onRunQuery`, `publish`, `correlationId` |
| Module-level const | camelCase | `defaultPolicy`, `fallbackPresentation` |
| Error code set | `<Name>ErrorCode` (string-literal union) | `ModelErrorCode`, `SystemErrorCode`, `AppErrorCode`, `ConfigErrorCode` |
| Error alias | `<Name>Error = WsError<<Name>ErrorCode>` | `ModelError`, `SystemError`, `AppError`, `ConfigError` |
| Result form | `Result<T, E>` with `ok()` / `err()` | `Result<ModelHandle, ModelError>` |
| System shared types | `<name>_types.ts` | `src/systems/model/model_types.ts` |
| System behavior | `<name>_system.ts` | `src/systems/model/model_system.ts` |
| Contract module | `isystem.ts` | `src/system/isystem.ts` |
| Test file | `<name>.test.ts` under `tests/` | `tests/eventbus.test.ts` |
| Internal modules | under `src/details/` | `src/details/systems/model/` |
| Generated file banner | `// GENERATED — do not edit; source: …` | `build/generated/user/user_types.ts` |

> **Good** — project-independent root, conventional names. **Bad** — project-pinned names, ad-hoc spellings:
> ```ts
> export class ModelSystem implements ISystem { /* … */ }        // Good: conventional names
> export type ModelError = WsError<ModelErrorCode>;              // Good: alias, one code set
> import { ok } from "@acme/error";                              // Bad: project-pinned root breaks the find-and-replace escape hatch
> export type modelerror = Error<any>;                           // Bad: wrong case, untyped code set
> ```

## 5. Module & Import Mechanics

Realizes system_architecture_spec.md §4. The project enforces a clean two-way split at the top of the module graph. This split is physical: it is enforced by specifier scoping (package `exports` + per-target `tsconfig` paths) plus the gate-1 import restrictions (§8.6), never by convention. The split makes the user contract unambiguous — `app/main.ts` literally cannot resolve anything outside `@user/` and `ws-error`.

### 5.1 The two import roots

```
src/
├── user/                           ★ USER CONTRACT — only app/main.ts imports this
│   └── user_api.ts                 ★ The only authored module app/main.ts may import
│
└── system/                         ★ INTERNAL — used by systems + app impl
    ├── isystem.ts                  — base ISystem interface (§7)
    └── systems/                    — system public modules
        ├── model/
        │   ├── model_types.ts      — shared types (other systems may import)
        │   └── model_system.ts     — behavioral interface (only app impl imports)
        ├── cache/
        │   ├── cache_types.ts
        │   └── cache_system.ts
        └── ...
```

Physical location note: the `ws-` package root is never authored under `src/`. Base libs — ours and external alike — are fetched by `deps.json` into `third_party/<name>/` (§10) and consumed as ordinary packages (`ws-<name>`), exactly as a third-party lib is. A lib under development in the workshop (`libs/base/ws-<name>/`, §11) is never in the workspace's dependency set — it is built and tested standalone in its own tree. The fetched repos preserve the identical internal layout, so no consumer import statement ever changes across version bumps.

### 5.2 Import rules

Each root is its own specifier prefix — no shared parent alias is ever defined, so a spelling carries no tree prefix: `@user/` yields `@user/api` and `@user/types`, `@system/` yields `@system/isystem` and `@system/systems/<name>/...`, and each fetched base lib is its own package specifier (`ws-error`). A single alias like `@src/*` or `@app/*` covering both roots never exists — it would put every module on every importer's map and make the split unenforceable.

| Code location | May import `@user/*` + `@user/types` | May import `@system/*` | May import `ws-<name>` packages |
|---|---|---|---|
| app/main.ts (user entry) | YES — `@user/api` only | NO — enforced (§8.6) | NO — `ws-error` types arrive through `@user/api` |
| src/app/app_api.ts (app impl) | YES (it implements `@user/api`) | YES | YES |
| src/systems/<name>/*.ts (system impl) | NO | YES — base libs + other systems' `*_types.ts` only | YES |
| libs/base/ws-<name>/src/*.ts (base lib impl, workshop) | NO | NO — only its own exports and composed base libs' packages (§11) | composed `ws-` packages only |

Import style rules (Biome enforces them at gate 1): type-only edges use `import type` / `export type` (§2); named exports only; relative specifiers are extensionless under the baseline `moduleResolution: "bundler"` — a package that emits ESM for direct Node execution records the `NodeNext` + `.js`-suffix switch as a toolchain answer (D3); no side-effect imports outside the entry; no dynamic `import()` that crosses a root boundary.

Good — a system consumes another system's shared types:

```ts
// src/systems/cache/cache_system.ts
import type { ModelHandle, ModelMetadata } from "@system/systems/model/model_types";  // data only
import { ok, err } from "ws-error";
```

Bad — a system reaches across behavior or past its root:

```ts
// src/systems/cache/cache_system.ts
import { ModelSystem } from "@system/systems/model/model_system";  // behavior surface — forbidden
import "../../../src/app/app_api.js";                              // relative escape — lint failure (§8.6)
```

### 5.3 Internal modules

For every library (base lib or system), internal modules live in `src/details/`. They hold implementation details, helper types, and internal APIs, and are never imported from outside the library's own `src/` tree. Public modules live where §5.1 places them, and those are the only modules consumers may import. The build enforces this through the package `exports` map (nothing under `src/details/` is exported) plus the gate-1 import restrictions.

### 5.4 Why two roots instead of three

The project effectively has three surfaces in play, but only two are authored here. `@user/` and `@system/` are authored in this repository; the `ws-` package root is materialized at install time from each fetched lib under `third_party/` (§10). The two authored roots were chosen because:

- It encodes the only contract that matters: user code may only import `@user/`; everything else is internal.
- Base libs and systems are both "internal" — both are consumed by `src/app/app_api.ts` and by system implementations. But base libs are consumed exactly like third-party libs: a package specifier (`ws-<name>`) and its exported entry points, nothing more. Keeping them out of `@system/` makes that uniformity physical rather than conventional (system_architecture_spec.md §16.7).
- If a future refactor finds the aggregation confusing, the `ws-` root can be materialized under `src/` mechanically (vendor copy or workspace alias); the import statements inside the codebase don't change.

## 6. Error Values in TypeScript

Realizes base_tech_spec.md §4 (errors are values) and system_architecture_spec.md §2.7, §11. Fallible operations return `Result<T, E>`; absence is `T | undefined` (or an absent optional property), never an error. Expected failures are **typed error values**, not exceptions — each error carries a code set plus optional message and source, so any failure traces to its origin:

```ts
// ws-error base library — package `ws-error` (first lib in the bootstrap: base_tech_spec.md §8)
export interface WsError<Code extends string = string> {
  readonly code: Code;         // strongly-typed code set (e.g. ModelErrorCode)
  readonly message?: string;   // pins down where/why — present or absent, never ""
  readonly source?: string;    // "ModelSystem.initialize" or "model_types.ts:12"
}

export type Result<T, E extends WsError = WsError> =
  | { readonly ok: true; readonly value: T }
  | { readonly ok: false; readonly error: E };

export function ok<T>(value: T): Result<T, never>;
export function ok(): Result<void, never>;          // lifecycle calls: Result<void, SystemError>
export function err<E extends WsError>(error: E): Result<never, E>;

// Concrete error types — one alias per code set (rules below)
export type AppError    = WsError<AppErrorCode>;     // app contract (§8)
export type SystemError = WsError<SystemErrorCode>;  // universal lifecycle codes (§7)
export type BusError    = WsError<BusErrorCode>;
export type ConfigError = WsError<ConfigErrorCode>;  // owned by ws-config — aliased, never redefined
// Domain error types (ModelError, CacheError, StorageError, ...) live in each
// system's <name>_types.ts — see below.
```

The `message` and `source` fields exist precisely so that a single error code — which may be produced from several call sites — can always be traced to its origin. With `exactOptionalPropertyTypes`, absence is real absence: `message` is never assignable a bare `undefined`.

**Where `WsError` lives.** The type is not authored per project: it is the **`ws-error` base library** (package `ws-error`) — one shape shared by base libs, systems, and the app contract. It is the first lib created in the bootstrap (base_tech_spec.md §8), and it is the single deliberate exception to §8.5's type-module rule: a `<name>_types.ts` may import from `ws-error` and nothing else, because the error alias (`type ModelError = WsError<ModelErrorCode>`) belongs in the same module as its code set.

**Code sets and aliases live in one place.** Realizes system_architecture_spec.md §6.3 and §11.3. Each system's error code set (`ModelErrorCode`, `CacheErrorCode`, …) is defined in that system's `<name>_types.ts`, together with its `WsError<>` alias — one module, one import, never split. Library error sets belong to their lib: `ConfigErrorCode` lives in `ws-config`; a system's config types may alias it, never redefine it. The full catalog — every code, its meaning, its typical recovery — is maintained in `project_understanding.md`; adding a code updates both places in the same change.

```ts
// src/systems/model/model_types.ts — codes and alias in one module (system_architecture_spec.md §6.3)
import type { WsError } from "ws-error";   // the single permitted import (§6)

export type ModelErrorCode = "FileNotFound" | "ContextOverflow" | "BadConfig";
export type ModelError = WsError<ModelErrorCode>;
```

**`throw` discipline.** Realizes base_tech_spec.md §4's "exceptions never cross boundaries":

- **Expected failures are values.** Anything that can fail for environmental reasons — missing files, invalid config, refused connections — returns `Result<T, E>`.
- **`throw` is for programmer errors and broken invariants** — unreachable states, violated internal assumptions, out-of-contract arguments. A throw is a bug report, never a control-flow path.
- **Exceptions never cross system boundaries.** A handler's unexpected throw is caught at the bus boundary (system_architecture_spec.md §5.7) and reported as a fatal health failure — never swallowed, never quietly converted into a domain error value.

> **Good** — the error pinpoints the failure; the caller decides:
> ```ts
> const r = loadModel(config);
> if (!r.ok) {
>   logError(r.error);                        // code + message + source
>   bus.publish({ type: "ModelFailed", error: r.error, correlationId: cmd.correlationId });
>   return err(r.error);
> }
> ```
>
> **Bad** — bare codes, exceptions for expected failures, unchecked typing:
> ```ts
> return err({ code: "FileNotFound" });                   // Bad: which file? no message/source
> function loadModel(config: ModelConfig): LoadedModel {  // Bad: throws on an expected failure
>   throw new Error("nope");
> }
> const cfg = JSON.parse(raw) as any;                     // Bad: unchecked downcast at a boundary (§2)
> ```

## 7. System Contract in TypeScript

Realizes base_tech_spec.md §6 and system_architecture_spec.md §6. Every system implements the same contract at `@system/isystem`:

```ts
// src/system/isystem.ts
import type { Result, WsError } from "ws-error";

/** Universal lifecycle errors. Domain code sets are per system and defined
 *  in each system's <name>_types.ts (§6). A config failure inside
 *  initialize() surfaces as InitFailed with the detail in message/source. */
export type SystemErrorCode = "InitFailed" | "StartFailed" | "StopFailed" | "InvalidState";
export type SystemError = WsError<SystemErrorCode>;

export type Health = "Healthy" | "Degraded" | "Stopped" | "Failed";

export interface HealthStatus {
  readonly state: Health;
  readonly detail?: string;   // e.g. "queue overflow: dropping oldest since 12:04"
}

export interface ISystem {
  // The system reads, validates, and applies defaults to its own config file,
  // and applies the whitelisted fields of its user-override section
  // (system_architecture_spec.md §8). The app knows only paths and opaque
  // JSON strings — never the fields. User overrides arrive through
  // initialize(), never as a pre-start bus command: startup is synchronous.
  initialize(configPath: string, userOverridesJson: string | undefined): Result<void, SystemError>;
  start(): Result<void, SystemError>;
  stop(): Result<void, SystemError>;

  // Identity
  name(): string;
  version(): string;

  // Health
  health(): HealthStatus;
}
```

**System internal structure** (realizes system_architecture_spec.md §6.1). Every system follows the same layout:

```
System (e.g. Model System, or Cache System, or Storage System)
├── Public API        → src/systems/<name>/<name>_system.ts
│   ├── Types (shared) → src/systems/<name>/<name>_types.ts   (other systems may import)
│   └── Interface      → src/systems/<name>/<name>_system.ts  (only app impl imports)
├── Internal modules  → src/details/systems/<name>/
│   ├── <domain>_manager.ts     (wraps whatever third-party deps this system owns)
│   ├── <domain>_registry.ts
│   └── <helper>.ts
├── Implementation    → src/systems/<name>/<name>_system.ts   (the class implementing ISystem)
└── Config schema     → config/systems/<name>.json
```

**System communication** (realizes system_architecture_spec.md §6.2). A system subscribes to commands and events it cares about, emits events when state changes or work completes, and never calls another system — in TypeScript that surface is `bus.subscribe<StoreRecord>(...)` and `bus.publish({ type: "RecordStored", ... } satisfies RecordStored)` on the `ws-eventbus` handle every system receives at construction. The TypeScript Good/Bad pair is collected in §15.3.

**Configuration** (realizes base_tech_spec.md §7). The three tiers reach a system exactly as `initialize(configPath, userOverridesJson)`: the system reads its own config file, validates it against its own typed contract, applies defaults, and applies only the whitelisted fields of its user-override section — the config machinery (`ws-config`) parses, extracts, diffs, and routes, and never interprets values or decides validity. The contract (fields, types, defaults, whitelist, restart markers) is typed and owned by the system; an invalid or non-whitelisted value is rejected and named — a `ConfigError` value whose `message` names the offending field (fail loud: system_architecture_spec.md §8.3). Hot reload is a typed field-level diff routed to owners; a field marked restart-required escalates visibly (system_architecture_spec.md §8.4).

**Error catalog placement** (realizes system_architecture_spec.md §6.3). The code set and its `WsError<>` alias live in the system's `<name>_types.ts` — exactly one module, per §6; library error sets (`ConfigErrorCode`) are aliased from their base lib, never redefined.

**Testing** (realizes base_tech_spec.md §13 and system_architecture_spec.md §6.4). The standalone-testability rule is language-neutral and is not restated here; its only TypeScript consequence is mechanical: a system's Vitest suite constructs the system with an in-process `ws-eventbus` and simulated peers — fixtures publish events, emitted commands are asserted — never another system's implementation. Every base lib is tested standalone with zero project dependencies before anything consumes it. Time is a test dimension: every async boundary carries a timeout, and suites use fake timers where time is under test (base_tech_spec.md §13).

## 8. App Layer in TypeScript

Realizes base_tech_spec.md §6 and system_architecture_spec.md §7. The app layer has four artifacts, each with a clear role.

### 8.1 src/user/user_api.ts — the public contract

The only authored module that user-facing code may import. It declares `App` with a minimal high-level interface and re-exports the generated `@user/types` (§8.5), which surfaces the type modules from each system so user code can refer to types like `ModelHandle`, `CacheStats` without any `@system/*` specifier being its to spell.

```ts
// src/user/user_api.ts — the only authored module app/main.ts may import
import type { Result, WsError } from "ws-error";   // ws-error is on the user path (§8.6)

// All system types, assembled from the systems' *_types.ts modules
// at build time (§8.5). app/main.ts never sees @system/*.
export type * from "@user/types";

/** App-level lifecycle failures. Domain code sets are per system (§6). */
export type AppErrorCode =
  | "ConfigNotFound" | "ConfigInvalid" | "SystemInitFailed"
  | "AlreadyRunning" | "NotRunning";
export type AppError = WsError<AppErrorCode>;

export interface AppStatus {
  readonly running: boolean;
  readonly healthySystems: number;
  readonly degradedSystems: number;
  readonly degradedDetail?: string;   // first degraded system's detail, if any
}

export interface IApp {
  // One-shot lifecycle
  start(configPath: string): Result<void, AppError>;
  stop(): Result<void, AppError>;
  // Status
  status(): AppStatus;
}

// The hidden implementation (§8.2), re-exported under the public name.
// Only this module can spell its path; app/main.ts cannot.
export { AppImpl as App } from "../app/app_api.js";
```

Project-specific status detail is surfaced through events observed by the app implementation and mapped into `degradedDetail`-style generic fields, or defined as project-specific extensions in `project_understanding.md`. `AppStatus` stays domain-free.

### 8.2 src/app/app_api.ts — the implementation (hidden from user)

Implements `IApp` as `AppImpl`. This module is not on any public import path; it is bundled into the final artifact but its name is not spellable by user code. It does the wiring once at startup, then orchestrates only through the bus:

```ts
// src/app/app_api.ts (internal — named only by src/user/user_api.ts)
import type { AppError, AppStatus, IApp } from "@user/api";
import type { ISystem } from "@system/isystem";
import { createBus, type Bus } from "ws-eventbus";
// ... system behavior modules as they are added:
import { ModelSystem } from "@system/systems/model/model_system";
import { CacheSystem } from "@system/systems/cache/cache_system";

export class AppImpl implements IApp {
  readonly #bus: Bus = createBus();
  readonly #systems: ISystem[] = [new ModelSystem(this.#bus), new CacheSystem(this.#bus)];
  #running = false;

  start(configPath: string): Result<void, AppError> {
    // 1. Load top-level config (config/app.config.json) — via the config system
    // 2. Create the bus (in-process by default; transport selected per-system from config)
    // 3. Wire systems to the bus (each system's constructor takes the bus handle)
    // 4. initialize() each system with its own config PATH plus that system's
    //    section of user.config.json (extracted and passed as opaque JSON text) —
    //    the system reads, validates, applies defaults + whitelisted overrides
    //    (system_architecture_spec.md §8.3). Startup is synchronous: any
    //    rejection aborts startup here.
    // 5. start() all systems
    // 6. Send initial commands via the bus
    // FROM HERE: observe and orchestrate ONLY via the bus. No direct
    //            system method calls (the lifecycle is the only
    //            exception — base_tech_spec.md §4).
    this.#running = true;
    return ok();
  }

  stop(): Result<void, AppError> {
    // 1. Let the message loop drain (lifecycle calls run after it drains)
    // 2. stop() each system directly, in reverse initialization order —
    //    the lifecycle exception (base_tech_spec.md §4). There is no Stop
    //    command: shutdown is not bus-mediated.
    // 3. Destroy systems in reverse initialization order
    this.#running = false;
    return ok();
  }

  status(): AppStatus {
    // Subscribes to health/monitoring events on the bus and aggregates them.
    // Returns a high-level summary — never reaches into systems.
    return { running: this.#running, healthySystems: 0, degradedSystems: 0 };
  }
}
```

### 8.3 app/main.ts — the user-written entry point

Lives at the top-level `app/` directory (not under `src/`). This is the user's file — they own it. It imports only `@user/api` and does nothing but create the `App` and call `start()`. (The browser UI's entry point is the shell bootstrap instead — `web_ui_tech_spec.md` §7.1 — which consumes the API projection, not `@user/api`.)

```ts
// app/main.ts — the user's file (Node-side)
import { App } from "@user/api";

const app = new App();
const configPath = process.argv[2] ?? "config/app.config.json";

const started = app.start(configPath);
if (!started.ok) {
  console.error("Failed to start:", started.error.message ?? "(no detail)");
  process.exit(1);
}

console.log("Running. Press Enter to stop.");
process.stdin.once("data", () => { app.stop(); });
```

That is the entire user-facing application. Everything else is internal.

### 8.4 Why this split

| Artifact | Owned by | Imports | Purpose |
|---|---|---|---|
| src/user/user_api.ts | The architecture (the contract) | `ws-error` + generated `@user/types` + the hidden impl re-export | Declares the user-facing API. Stable across refactors. |
| build/generated/user/user_types.ts | The build (from systems' `*_types.ts`) | `ws-error` only (enforced) | Surfaces system types to user code without exposing `@system/*`. |
| src/app/app_api.ts | The architecture team (internal) | `@user/api` + system behavior modules + base lib packages | Implements the API. Refactors freely without affecting user code. |
| app/main.ts | The user | only `@user/api` | The user's entry point. Adding a system never requires changing it. |

Good — adding a new system is contained:

- Add the system's `*_types.ts` to the generation list (§8.5).
- Add the system's wiring to `src/app/app_api.ts`.
- `app/main.ts` does not change.

Bad — adding a system requires editing user code:

```ts
// app/main.ts — user shouldn't have to touch this when a system is added
const agentSystem = new AgentSystem(bus);
app.addSystem("agents", agentSystem);
// This couples user code to the existence of a specific system.
```

### 8.5 Generating user_types.ts

Realizes base_tech_spec.md §6 (generated artifacts are build-owned: regenerated when their sources change, dependency-wired so nothing compiles against a missing artifact, coexisting safely with their sources). `@user/api` must surface system types without exposing `@system/*` to user code. This is solved with a build-time generated module: a list names the type modules; `scripts/generate.sh` (D2) assembles `build/generated/user/user_types.ts`, which is the only generated module the user path resolves, via the `@user/types` alias. The module is regenerated whenever a listed type module changes, and the build runs generation before typecheck — `tsc` fails loudly against a missing artifact.

```ts
// build/generated/user/user_types.ts — GENERATED — do not edit.
// Source of truth: the list in tools/user_types.config.json (one line per system).
// Assembled by scripts/generate.sh; regenerated when a listed module changes.
export type * from "@system/systems/config/config_types";
export type * from "@system/systems/model/model_types";
export type * from "@system/systems/cache/cache_types";
```

The generated module **re-exports; it never copies.** Unlike the C++ specs' concatenated header, there is no copy to guard: type identity is preserved (the user's `ModelHandle` *is* the system's `ModelHandle`), modules coexist trivially, and the named-guard rule has no analog. The generation step instead fails loudly on a listed module that violates the type-module rules:

- Self-contained: imports what it uses — and per §6 that is `ws-error` and nothing else. Never another system's module; never another base lib's package.
- Types and `as const` data only — no functions, no classes, no state, no side effects.
- If the owning system targets Stage 3+, its payload types must satisfy §9.

### 8.6 Enforcement

Realizes base_tech_spec.md §6 (the split is enforced by construction) and system_architecture_spec.md §7.5. The enforcement stack:

1. **Specifier scoping.** `@user/*` and `@system/*` are separate specifier roots (package `exports` + `tsconfig` paths); `app/`'s `tsconfig.json` maps `@user/*` and nothing else. An `@system/*` or `ws-eventbus` import from `app/` fails typecheck with "cannot find module".
2. **Exports map.** The public surface exposes exactly `./api` and `./types`; nothing under `src/system/` or `src/details/` is exported or aliased into the user path.
3. **Import restrictions at gate 1.** Biome bans relative escapes (`../`, `../../`) from `app/` and `src/user/`, and bans runtime (non-type) `@system/*` imports outside `src/`. `scripts/lint.sh` runs these with `tsc --noEmit`; both are gate 1's definition of "build passes".
4. **Erased type edges.** `export type *` (§8.5) is the only sanctioned `@system` reachability from the public surface, and it erases to nothing at runtime (`verbatimModuleSyntax`) — the entry's runtime graph contains `@user/api` and `ws-error` only.
5. **Contract test.** A test asserts the entry point's import set is exactly `@user/api` — the base's "checked by tests" fallback for what a build cannot express.

**Recorded deviation (base_tech_spec.md §6, "internals are hidden and physically unreachable").** A module resolver can always be escaped by a hand-written relative path; TypeScript cannot make `src/system/` unnameable the way include-path scoping makes a header unfindable. The stack above reduces the escape to a lint-suppressed relative import — checked at gate 1 and by the contract test, per base_tech_spec.md §6's own fallback ("rules that cannot be [enforced by the build] are stated as rules and checked by tests"). Any task that suppresses the import-restriction rule records the suppression in `project_understanding.md`; silent suppressions are a spec violation.

**Fallback (no codegen).** A project may skip generation by having `@user/api` re-export the type modules directly (`export type * from "@system/systems/model/model_types"`), with the `@system/*` reachability allowed for type-only edges and banned for runtime edges by the same lint rules. This is acceptable for small projects (D7) — with the explicit understanding that the "user code cannot name `@system/*`" guarantee becomes convention, not check. The generated module is the default.

## 9. Wire Types & Serialization in TypeScript

Realizes base_tech_spec.md §5 (serialization by stage) and system_architecture_spec.md §5.8; the contract types it generates realize web_ui_tech_spec.md §6.2. Whether a system's payloads must be serializable follows from its target deployment stage, declared at planning time and recorded in `project_understanding.md`:

- **Target Stage 1–2 (in-process): no constraint.** Payloads may use rich in-memory types (`Map`, `Set`, class instances, `ArrayBuffer` views) freely.
- **Target Stage 3+ (IPC/network): every event and command payload that system sends or receives must be JSON-safe.** `string`, finite `number`, `boolean`, `null`, and `readonly` arrays and records of those — nothing else. `Date` becomes epoch milliseconds; `Map`/`Set`, class instances, functions, `bigint`, `symbol`, and bare `undefined` values are forbidden in fields. Structural interfaces, `readonly` fields, no methods.
- The universal header fields (`type`, `source`, `timestamp`, `correlationId`) are always serializable, in every system, regardless of stage.
- **Promotion triggers an audit.** Moving a Stage-1 system to Stage 3+ requires a payload audit before the transport switch. This cost is the trade-off for keeping Stage-1 systems simple — accept it knowingly.

**The `type` field carries the registry rule.** It is a literal from the message-type registry (`as const` frozen table, §2), never a free-form runtime string — in TypeScript the C++ static-storage rule is satisfied by construction: strings are immutable values and the registry is the single spelling of every type name. It applies to event and command `type` fields alike.

**Event structure (TypeScript):**

| Field | Type | Notes |
|---|---|---|
| type | registry literal | e.g. `"ModelLoaded"`, `"CacheEvicted"` — one frozen spelling per message type |
| source | `string` | system name |
| timestamp | `number` | epoch milliseconds — JSON-safe at every stage |
| payload | typed interface | event-specific data (serialization rules above) |
| correlationId | `string \| undefined` | matches a command's correlation id (absent ⇒ none) |

**Command structure (TypeScript):**

| Field | Type | Notes |
|---|---|---|
| type | registry literal | e.g. `"LoadModel"`, `"StoreRecord"` — same registry rule as events |
| source | `string` | system or app name |
| target | `string \| undefined` | addressing: the name of the system that must handle this command. Absent ⇒ the type's single registered handler |
| timestamp | `number` | when the command was sent |
| payload | typed interface | command-specific data (serialization rules above) |
| correlationId | `string` | for response tracking |
| expectsResponse | `boolean` | if true, the handler emits an event with matching correlation id |

The architecture's `correlation_id` / `expects_response` spellings (system_architecture_spec.md §5.3–§5.4) are its pseudocode spelling; TypeScript wire interfaces spell fields camelCase (§4), and the pinned generator (D8) owns any wire-name mapping so schema and code never drift.

**Code generation for wire types** (realizes web_ui_tech_spec.md §6.2). The single sources of truth are the schemas (`schemas/*.schema.json`, strict JSON per system_architecture_spec.md §13.1's pattern) and, for browser surfaces, the API projection (`web_ui_tech_spec.md` §6.1). The pinned generator (D8) emits TypeScript types into `build/generated/wire/` — consumed by systems, transport, and the UI client alike. Generated files carry the banner, are **never hand-edited**, and are regenerated whenever their sources change; a hand edit is overwritten at the next build and is a spec violation. A hand-written type standing in for a generated one is acceptable only where the projection is not machine-readable (`web_ui_tech_spec.md` §6.2, D11(b)) and then it is guarded by contract tests.

> **Good** — a Stage-4 payload is wire-ready:
> ```ts
> export interface QueryCompleted {
>   readonly requestId: string;               // owning
>   readonly text: string;                    // owning
>   readonly correlationId?: string;
> }
> ```
>
> **Bad** — a Stage-4 payload carries in-memory shapes:
> ```ts
> export interface QueryCompleted {
>   readonly completedAt: Date;                     // Date is not JSON — use epoch ms
>   readonly tokens: Uint8Array;                    // binary view — meaningless over JSON
>   readonly onDone: (cb: unknown) => void;         // functions never cross a wire
> }
> ```

## 10. Dependency Manifest — deps.json & TypeScript Tooling

Realizes base_tech_spec.md §8 (manifest discipline: every dependency in one strict manifest with pinned refs; anything not in the manifest does not exist) and base_tech_spec.md §10 (pins change only through manifest commits), together with system_architecture_spec.md §13. `deps.json` is a root-level manifest declaring where third-party dependencies and our exported base libs live. The toolchain reads it at build-prep time; coding agents read it before adding any dependency. It is build-time only — no runtime counterpart, no relationship to the `config/` runtime hierarchy.

### 10.1 The schema — owned by the architecture layer

The manifest's schema and discipline are defined once, in `system_architecture_spec.md` §13.1: the file shape, the field reference, the entry types (`submodule` / `git` / `fetchcontent`), strict-JSON validation against `schemas/deps.schema.json`, the workshop rule (only consumed, promoted libraries are listed), and the pin policy. None of it is repeated here — that is the manifest's language-neutral contract, and duplicating it would let the two copies drift. This section owns only what the TypeScript toolchain adds: how each entry is obtained (§10.2) and how agents act on the manifest in TypeScript terms (§10.3).

### 10.2 How the TypeScript toolchain uses it

`scripts/generate.sh` reads `deps.json` and materializes the dependency set; `pnpm install --frozen-lockfile` then resolves it. For each entry:

- `type: "git"` — fetched at its pinned `ref` into `third_party/<name>/`; the workspace links it as the package `ws-<name>` (its `package.json` name is its permanent convention, §11).
- `type: "fetchcontent"` — the npm-registry form: recorded with its exact version (no `^`, no `~` ranges) and locked in `pnpm-lock.yaml`.
- `type: "submodule"` — cloned into `third_party/` and linked the same way.
- `system_packages` / `search_paths` — system-installed packages; the generated `package.json` wiring prefers the installed package and falls back to the pinned fetch.

The derived files (`package.json` dependency entries, `pnpm-workspace.yaml` links) are **generated from `deps.json` and never edited by hand**; `pnpm-lock.yaml` is committed and locks the resolved tree. CI's `--frozen-lockfile` install fails loudly on any drift. **Pins change only via manifest commits** (base_tech_spec.md §10): a `deps.json` edit regenerates the derived files and updates the lockfile in the same commit — a pin that changes outside a manifest commit does not exist.

### 10.3 How agents use it

When a coding agent (or developer) needs a library for this project: read `deps.json` first. If the lib is listed under `external_libs`, `downloaded_libs`, or `system_packages`, it is already accounted for — use the existing package specifier. If not listed, consult `project_understanding.md`'s third-party library catalog; if listed there, add an entry to `deps.json` under the appropriate category. If still not listed, follow the library decision tree (base_tech_spec.md §8).

> **Good** — agent reads deps.json before adding a dependency:
> ```text
> Agent needs an HTTP client.
> Agent reads deps.json → sees one listed under downloaded_libs.
> Agent imports the existing package specifier recorded there.
> ```
>
> **Bad** — agent adds a new dependency without checking:
> ```text
> Agent runs `pnpm add <another-http-client>` and edits package.json by hand.
> # Now the project has two HTTP clients (and a hand-edited derived file) — for no good reason.
> ```

## 11. Base Libraries in TypeScript

Realizes base_tech_spec.md §8 (workshop → publish → consume) and system_architecture_spec.md §14.3, §16.7. Each base library has a three-stage lifecycle: **creation in the workshop → promotion at first use → consumption as a third-party lib**.

**Pre-creation GitHub org & `$WS_ROOT` check (mandatory).** Before creating any new `libs/base/ws-<name>-typescript/` workshop copy — once during project planning, and again with explicit lead sign-off before authoring any mid-project base library — enumerate both `$WS_ROOT/ws-libs/` **and** `gh repo list ws-base-libs` (matching by capability across both `-typescript`-suffixed and legacy un-suffixed repos). Reuse or extend an existing repo upstream whenever it fits; create a new workshop lib only after confirming no suitable repo exists (base_tech_spec.md §8).

**Creation — the workshop.** A new base lib is developed under `libs/base/ws-<name>/` with the canonical layout:

```text
libs/base/ws-<name>/                    ← workshop copy — never consumed by the project
├── src/                                ← implementation
│   ├── index.ts                        ← public entry — exports map "." (THIS IS PERMANENT)
│   └── details/                        ← internal modules (§5.3)
├── tests/                              ← standalone, zero project deps (Vitest)
├── package.json                        ← name "ws-<name>", "type": "module", exports map
├── tsconfig.json                       ← extends the strictness baseline (§2)
├── biome.json
└── README.md                           ← purpose, quick start, API reference, examples/, quirks
```

`libs/base/` is a workshop, not a workspace member. The project's build never depends on it, and it never appears in `deps.json`. While a lib lives there it is built and tested **standalone** — its own `package.json`, its own `pnpm install`, its own Vitest suite, its own typecheck.

**Promotion — at first use.** The moment the project needs the lib, it is promoted: pushed to the `ws-base-libs` organisation as its own repository, `ws-base-libs/ws-<name>`, tagged (e.g. `v0.1.0`), added to `deps.json` as a `git` entry with the tag pinned, fetched into `third_party/ws-<name>/`, and linked exactly like any third-party lib. The workshop copy is then removed — the GitHub repository is the single source of truth from the first consumed commit onward. Promotion is not deferred until "maturity": a lib that is good enough for this project to consume is good enough to live in its own repo.

**Modification — the workshop again.** To change a base lib (ours, or an existing third-party lib that needs a project-specific extension): stage a clone under `libs/base/ws-<name>/`, make the change on a branch, run the lib's standalone tests, then either upstream it (PR to the lib's main branch — preferred) or branch it (a project-specific branch consumed via a `deps.json` branch ref with intent to upstream; recorded in the project understanding's branch-ref register). Never copy-paste lib code into a system, and never consume the workshop copy directly — there is no path from `libs/base/` into the project build.

**The permanent convention.** Every base library, at every stage: is self-contained and knows nothing about systems, the app, or the domain; carries documentation (README with purpose, usage examples, API reference, extension points; doc comments on every exported symbol; standalone tests); and keeps the layout above permanently, so consumers write `import { … } from "ws-<name>"` identically before and after promotion, and across every later version bump. A lib-creating task must get exactly two facts right, because consumers rely on them: the package name and its exports map (`"."` and named subpaths) match the layout above, and the package is resolvable when fetched via `deps.json`. These two facts are inlined into every creating task's brief (system_architecture_spec.md §16.7).

### 11.1 Library families — `ws-<family>-<member>`

Realizes the family pattern `embedded_c_tech_spec.md` §11.1 uses for HAL libs: a base capability that exists in one member per dimension (runtime, platform, or framework) is a **family** — one repo and package per member, one shared contract.

```text
libs/base/ws-<family>-<member>/         ← workshop copy — one per member
├── src/                                ← implementation of the family's shared contract
│   ├── index.ts                        ← public entry (PERMANENT spelling)
│   └── details/
├── tests/                              ← standalone + the fake seam (below)
├── package.json                        ← name "ws-<family>-<member>", exports map
└── README.md                           ← quick start, per-member differences, examples/, quirks
```

The mechanics that keep a family simple to use:

- **One member per dimension** — e.g. `ws-transport-web` (browser) and `ws-transport-node` (process side) implement one bus-transport contract; a project consumes only the members its surfaces need, `ui/` never pulls the Node member and `src/` never pulls the browser member (§5.2's rules apply per member).
- **The contract has one home** — the family's contract types live in one shared package (or the family's contract module); members import the contract, never each other.
- **Conditional exports where one package suffices** — when members share code, one package serves both runtimes through `exports` conditions (`"browser"`, `"node"`); separate packages where they share nothing.
- **The fake seam** — an in-memory implementation published as a `ws-<family>-<member>/fake` subpath export, so systems test standalone against a deterministic double (the TypeScript analog of the HAL `fake/` mirror; base_tech_spec.md §13).
- **Framework-adjacent families** (D9) follow the same pattern — one member per UI framework, e.g. `ws-ui-<family>-<member>` — and are named the same way.

A family-creating task must get the same two facts right as any base lib: the package name and exports spelling, and resolvability via `deps.json`.

> **Good** — consume the promoted copy like any third-party lib. **Bad** — reach into the workshop mid-development:
> ```ts
> import { createBus } from "ws-eventbus";                      // Good: fetched into third_party/ws-eventbus/
> import "../../../libs/base/ws-eventbus/src/index.js";          // Bad: no pin, no standalone-test gate
> ```

## 12. Project Layout in TypeScript

Realizes base_tech_spec.md §3 (the project root is the app; paths are relative to it) and system_architecture_spec.md §16.3. The concrete entries this language layer adds to the neutral layout are `src/` (with the two authored roots), `package.json`, `pnpm-workspace.yaml`, `pnpm-lock.yaml`, `tsconfig.base.json`, `biome.json`, `vite.config.ts`, and `deps.json`. The tree as it appears in the canonical layout:

```
<project-root>/
├── docs/
│   ├── project_understanding.md   # idea, features, per-system decisions, error catalog
│   ├── base_tech_spec.md          # 1a — shared rules, assembled into the set
│   ├── typescript_tech_spec.md    # 1b — this document
│   ├── system_architecture_spec.md # 1c — architecture spec(s) the project matches
│   ├── web_ui_tech_spec.md        # 1c — UI companion, when a browser UI is in scope
│   ├── project_plan.md            # phased plan with stage + task briefs
│   ├── testing_spec.md            # when to test, how to test, CI gates (per project)
│   ├── git_workflow.md            # git/GitHub conventions (per project)
│   ├── agent_workflow.md          # agent-specific conventions (optional, per project)
│   ├── api_projection.md          # optional — browser API projection (web_ui_tech_spec.md §6)
│   └── worklog.md                 # append-only execution log, one entry per Task ID
├── app/                           # user-written entry point (§8.3) — its own package + tsconfig
├── src/
│   ├── user/                      # ★ public root (§5.1) — user_api.ts
│   ├── app/                       # hidden implementation (§8.2) — app_api.ts
│   ├── system/                    # ★ internal root (§5.1) — isystem.ts, systems/
│   └── details/                   # internal modules (§5.3)
├── build/
│   └── generated/                 # generated artifacts (§8.5, §9) — gitignored, never hand-edited
├── libs/                          # the workshop (§11)
├── third_party/                   # fetched deps (§10)
├── tests/                         # Vitest suites + contract tests
├── tools/                         # generation source lists (e.g. user_types.config.json)
├── scripts/                       # canonical commands (§3, D2)
├── ui/                            # operator console SPA — Phase 7 onward; ui/dist/ served by the transport system
├── config/                        # runtime config (three tiers, §7)
├── schemas/                       # schema files, e.g. deps.schema.json (§10.1)
├── tmp/
│   ├── handoff/                   # handoff files: tmp/handoff/<task-id>.md
│   └── scratchpad/                # planning scratchpads: tmp/scratchpad/planning/<doc>.md
├── package.json                   # "type": "module"; derived dependency entries (§10.2)
├── pnpm-workspace.yaml
├── pnpm-lock.yaml                 # committed — pins are lockfile facts (§3, §10.2)
├── tsconfig.base.json             # the strictness baseline (§2)
├── tsconfig.json                  # the src/ + generated/ program (aliases: @user/*, @system/*)
├── biome.json                     # format + lint + import restrictions (§8.6)
├── vite.config.ts                 # build + dev server (§3)
├── deps.json                      # the dependency manifest (§10)
└── README.md
```

**Absolute paths are forbidden in the spec, in the plan, and in any brief.** Every path is relative to the project root. A path like `src/app/app_api.ts` means `<project-root>/src/app/app_api.ts`; a path like `docs/project_plan.md` means `<project-root>/docs/project_plan.md`. This rule exists because sub-agents clone the repo into an environment-dependent location and cannot assume any absolute path; absolute paths in a brief silently break the sub-agent's reproduction steps. The one exception is `search_paths` in `deps.json` (`system_architecture_spec.md` §13.1), which are absolute because they refer to system-level locations on the build host, not to project files.

The remaining occupants and their lifetimes (`docs/` as the durable audit trail, `tmp/` as gitignored ephemeral state, `build/` gitignored and regenerated) are fixed by base_tech_spec.md and system_architecture_spec.md §16.3; this spec fixes only the TypeScript entries named above. `build/generated/` is gitignored like any build output — it is rebuilt by `scripts/generate.sh` before every typecheck and build, which is what makes it dependency-wired rather than checked in (base_tech_spec.md §6).

## 13. Worked Example — Stage 2.1 ws-ui-shell

This worked example demonstrates brief structure using the TypeScript realization; the briefs' structure is fixed by base_tech_spec.md §9 and system_architecture_spec.md §16, and the execution discipline around it — handoff files, one writer to history, gate ownership (base_tech_spec.md §10, §11) — attaches to TypeScript only through the mechanics this spec fixes (§3's canonical commands, §10's manifest commits). The optional sandbox (base_tech_spec.md §12) is language-neutral and adds no TypeScript mechanics beyond §3's command set. Section numbers appearing inside the example (Refs fields and inline pointers) are `web_ui_tech_spec.md`'s and `system_architecture_spec.md`'s.

**Stage brief 2.1 — ws-ui-shell base library**

| Field | Value |
|---|---|
| Stage ID | 2.1 |
| Goal | Create the reusable browser app-shell base library — shell regions, the always-on routes, and the error boundary that every view renders inside (`web_ui_tech_spec.md` §7). |
| Delivers | `libs/base/ws-ui-shell/` (workshop copy during the stage: `src/index.ts`, `src/shell.ts`, `src/error_boundary.ts`, `src/routes.ts`, `tests/shell.test.ts`, `package.json` building package `ws-ui-shell` standalone), then on promotion: org repo `ws-ui-shell` tagged `v0.1.0`, a `deps.json` entry, `third_party/ws-ui-shell/` fetched, workshop copy removed. |
| Depends on | Stage 1.4 (scaffold closed: repo, pnpm + `tsconfig.base.json`, `deps.json`, directory skeleton). |
| Stage context | Package `ws-ui-shell`; imports `ws-error` only; strictness baseline (§2); Vitest. The shell owns the routes the app must always have — not-found (with a way back) and fatal-error — plus the error boundary that contains a broken view (`web_ui_tech_spec.md` §7.2–§7.3). The accepted UI framework (D9) is a stage input, recorded in `project_understanding.md`; this lib is authored for it. Errors are values (`Result<T, E>`, §6): load and fatal paths map error values onto the four-state contract (`web_ui_tech_spec.md` §11.1) — loading, empty, error, content — never `throw`. All paths project-root-relative. `libs/base/` is a workshop: standalone build and tests only; Task 2.1.5 promotes the lib at stage close, after which it is consumed via `deps.json` exactly like a third-party lib. |
| Stage gate | 1. Standalone `tsc --noEmit` + Biome clean under the strictness baseline. 2. `tests/shell.test.ts` passes (regions render; not-found and fatal routes resolve; error boundary contains a throwing view; all four states render from fixtures). 3. After promotion (2.1.5): a stub consumer test builds and passes against the fetched copy. 4. User test: user runs `scripts/test.sh` and confirms the suite passes. |

**Task 2.1.1 — shell regions + error boundary** (extract of brief, abridged)

| Field | Value |
|---|---|
| Task ID | 2.1.1 |
| Goal | Implement the shell's region layout and the error boundary that contains broken views. |
| Context | Task-specific slice (stage brief above carries the rest): types `ShellRegion` (`"navigation" \| "content" \| "status"`), `ShellState` (`"loading" \| "empty" \| "error" \| "content"`); the boundary catches render-time failures and renders the fatal presentation from an error value (`WsError`), never a bare string. Named exports only; `import type` for type edges; `readonly` fields on all shared types (§2). Modules `src/shell.ts`, `src/error_boundary.ts`; package `ws-ui-shell`; exports map `"."` → `src/index.ts`. |
| Inputs | Stage 1.4 closed (scaffold exists; `libs/base/` directory is in place; accepted UI framework recorded in `project_understanding.md`). |
| Outputs | `libs/base/ws-ui-shell/src/index.ts`, `libs/base/ws-ui-shell/src/shell.ts`, `libs/base/ws-ui-shell/src/error_boundary.ts`, `libs/base/ws-ui-shell/tests/shell.test.ts`, `libs/base/ws-ui-shell/package.json`, `libs/base/ws-ui-shell/README.md`. |
| Files touched | The six files above (create). |
| Steps | 1. Create the §11 layout under `libs/base/ws-ui-shell/` (inlined: `src/`, `tests/`, `package.json`, `tsconfig.json`, `biome.json`, `README.md`). 2. Define `ShellRegion`, `ShellState`, and the region component/module surface in `src/shell.ts`; the boundary in `src/error_boundary.ts`, keyed on error values. 3. Re-export the public surface from `src/index.ts` (named exports only) and set the `exports` map (`"."`). 4. Write `tests/shell.test.ts` with Vitest: regions render; a throwing view is contained; all four `ShellState` values render from fixtures (`satisfies Record<ShellState, …>`, §15.7). 5. Run **standalone** in the workshop (`scripts/lint.sh`, `scripts/test.sh` inside `libs/base/ws-ui-shell/`) — the project's build does not reference the workshop copy. |
| Tests | `shell.test.ts`: each region renders in isolation; a view that throws renders the fatal presentation with the error's `message`; every `ShellState` renders (no unhandled branch); no test needs a running backend. |
| Refs | web_ui_tech_spec.md §7, §11.1, §12.3; system_architecture_spec.md §14.3, §16.7. |
| Depends on | 1.4.2 (scaffold complete; Stage 1.4 closes at its phase gate). |
| Handoff note | Stage 2.1 continues with task 2.1.2 (always-on routes: not-found + fatal-error) — it adds `src/routes.ts` and extends `src/index.ts`, so 2.1.2 modifies files this task creates and serialises after it — never in parallel. At execution time, this task writes `tmp/handoff/2.1.1.md` with the actual API shape and export list; 2.1.2's sub-agent reads it first. |

**Tasks 2.1.2–2.1.5** — follow the same template; not shown here for brevity. Task 2.1.2 (always-on routes) depends on 2.1.1 and modifies `src/index.ts` (serial — not parallel). Task 2.1.3 (the four-state view helper) depends on 2.1.2 and is additive (new file `src/view_state.ts`). Task 2.1.4 writes the stage's integration-test asset against the workshop copy — the test gate 3 runs at stage close; gate execution itself belongs to the main agent (system_architecture_spec.md §16.10), never to a task sub-agent. Task 2.1.5 (promotion) depends on 2.1.4: dispatch the version-control sub-agent to push the lib to the `ws-base-libs` GitHub org and tag `v0.1.0`, add the `deps.json` entry, verify the fetched copy resolves as package `ws-ui-shell`, remove the workshop copy, and prove consumption with a stub consumer test under `tests/`.

The example shows the rules working together:
- **Conflict avoidance**: 2.1.2 modifies the same files as 2.1.1, so it serialises after 2.1.1, not in parallel. The Handoff note flags this, and the execution-time handoff file (`tmp/handoff/2.1.1.md`) carries the detail (base_tech_spec.md §9).
- **Additive over growth**: 2.1.3 creates a new file rather than growing `shell.ts`, so it could run in parallel with anything else in-stage.
- **Stage brief as system prompt**: the stage brief carries the shell contract, package names, and the workshop/promotion model once; every task brief executes under that without repetition.
- **Libs uniform to consumers**: after 2.1.5, `ws-ui-shell` is a repo + tag + `deps.json` entry — indistinguishable from any third-party package to every later consumer (system_architecture_spec.md §16.7).
- **Self-contained brief**: each task inlines the spec slices it needs. A sub-agent on 2.1.1 does not open `web_ui_tech_spec.md` — the brief inlines the contract. The Steps list the decisions (paths, names, signatures); the sub-agent fills in implementation detail to industry standards.

## 14. Planning-Time Question Catalog

This section consolidates every toolchain decision point this spec defers (§3, plus the TypeScript mechanics that carry a choice). It is the ask-the-user centerpiece for this language layer: used during the questioning rounds for `project_understanding.md` (doc 2) whenever the project contains TypeScript code, so those rounds stay short — accept the recommended default, or override with a reason.

- **Targeted, not exhaustive** (base_tech_spec.md §2): one round covers D1–D6; D7–D12 close in a second pass or fall to their defaults.
- **Stack acceptance comes first** (base_tech_spec.md §2): the accepted TypeScript stack is the premise of every question here; a UI framework answer (D9) that sits badly against the accepted stack is exactly what the acceptance discussion must surface (`web_ui_tech_spec.md` §16.1).
- **Unanswered items default to the recommendation and are flagged** `assumed default` in `project_understanding.md` — visible assumptions, never silent ones.

| ID | Question | Options (condensed) | Recommended default | Recorded in |
|---|---|---|---|---|
| D1 | Package manager & pins | `pnpm` + committed lockfile / npm / yarn | `pnpm`, lockfile committed, CI `--frozen-lockfile`; exact-version pins (no ranges) | `project_understanding.md` — toolchain answers |
| D2 | Task automation scripts | `scripts/` wrappers (generate, build, test, lint, format, dev) / raw commands | Scripts under `scripts/`; briefs, checklists, and CI invoke only the scripts | `project_understanding.md` — toolchain answers |
| D3 | Toolchain pins | TypeScript 5.x exact minor + Node LTS major; NodeNext + `.js` suffixes for Node-emitted packages | Pin both, recorded and changed only deliberately; baseline stays bundler-resolution with extensionless relative specifiers | `project_understanding.md` — toolchain answers |
| D4 | Build & dev tooling | Vite (dev server + static build) / alternative bundler / tsc-only | Vite + `tsc --noEmit` typecheck; content-hashed `ui/dist/` and dev proxy are mandatory deliverables | `project_understanding.md` — toolchain answers |
| D5 | Test tooling & e2e | Vitest / other runner; one e2e tool; browser targets | Vitest for levels 1–2, one e2e tool for level 3 (`web_ui_tech_spec.md` §12.2) | `project_understanding.md` — testing answers |
| D6 | Quality tooling | Biome / ESLint + Prettier / both | Biome as the single canonical check (format + lint + import restrictions) plus `tsc --noEmit` | `project_understanding.md` — toolchain answers |
| D7 | `user_types.ts` generation | Generated re-export module (default) / fallback no-codegen | Generated module; the fallback is for small projects and drops the "user code cannot name `@system/*`" guarantee | `project_understanding.md` — toolchain answers |
| D8 | Wire-type generator pin | Pinned schema→TS generator / hand-written types + contract tests | Pinned generator over `schemas/*.schema.json` + API projection; generated files never hand-edited | `project_understanding.md` — toolchain answers |
| D9 | UI framework | React / Vue / Solid / Svelte / Web Components — owned by `web_ui_tech_spec.md` §3 (D2) | The team's existing expertise; absent a constraint, an established vdom library (form-heavy) or a fine-grained framework (stream-dense) | `project_understanding.md` — UI section |
| D10 | Browser support matrix | Evergreen current + previous majors / explicit list | Evergreen policy plus recorded customer requirements (`web_ui_tech_spec.md` §12.2) | `project_understanding.md` — UI section |
| D11 | Strictness extras | Baseline only / + `noUnusedLocals`, `noUnusedParameters`, `noPropertyAccessFromIndexSignature` | Baseline plus the unused-code flags; relaxation is never an option (§2) | `project_understanding.md` — toolchain answers |
| D12 | README surface | Full canonical command set / minimal / none | Full canonical set (generate, build, test, lint, dev) used verbatim — the README never invents invocations | `project_understanding.md` — toolchain answers |

## 15. Good vs Bad — TypeScript Reference

The TypeScript-flavored example pairs of `system_architecture_spec.md` and `web_ui_tech_spec.md`, collected here so the language-agnostic specs can drop them. Names in every snippet are normative (§4).

### 15.1 Layer-rule imports (system_architecture_spec.md §4.2)

> **Good** — a system imports another system's types module for data only. **Bad** — a system imports another system's behavior module (direct behavioral coupling):
> ```ts
> // src/systems/cache/cache_system.ts
> import type { ModelHandle, ModelMetadata } from "@system/systems/model/model_types";  // Good: data only
> import { ModelSystem } from "@system/systems/model/model_system";                     // Bad: behavior surface
> model.acquireContext(...);                                                            // Bad: direct behavioral coupling
> ```
>
> **Good** — a storage system that needs a record's identifier. **Bad** — storage reaches into cache's behavior:
> ```ts
> // src/systems/storage/storage_system.ts
> import type { RecordId, RecordSnapshot } from "@system/systems/cache/cache_types";    // Good: data only
> import { CacheSystem } from "@system/systems/cache/cache_system";                     // Bad
> cache.invalidate(recordId);                                                           // Bad: Storage depends on Cache's behavior
> ```

### 15.2 Handler dispatch (system_architecture_spec.md §5.7)

> **Good** — handler offloads and publishes completion. **Bad** — handler blocks its system's only worker:
> ```ts
> // Good — handler returns immediately; the system's queue stays free
> override onRunQuery(cmd: RunQuery): void {
>   void this.#executor.submit(cmd.input).then((result) =>
>     this.#bus.publish({ type: "QueryCompleted", result, correlationId: cmd.correlationId }));
> }
>
> // Bad — 30 seconds on the handler; every other message queues behind it
> override onRunQuery(cmd: RunQuery): void {
>   const result = this.#model.generate(cmd.input);
>   this.#bus.publish({ type: "QueryCompleted", result, correlationId: cmd.correlationId });
> }
> ```

### 15.3 System communication (system_architecture_spec.md §6.2)

> **Good** — a system subscribes to a command and emits an event. **Bad** — a system calls another system directly. **Good** — instead, publish an event and let other systems react:
> ```ts
> // Good — subscribe and emit on the bus (StoreSystem.initialize())
> this.#bus.subscribe<StoreRecord>((cmd) => this.onStore(cmd));
> this.#bus.publish({ type: "RecordStored", recordId, correlationId: cmd.correlationId });
>
> // Bad — direct calls: Cache now depends on Storage and Notify; adding/removing
> // either means changing Cache. The data-only contract is broken.
> storage.store(record);
> notify.sendStored(recordId);
>
> // Good — publish instead: Storage subscribes to RecordStored and stores;
> // Notify subscribes and reports. Cache doesn't know they exist.
> this.#bus.publish({ type: "RecordStored", recordId, correlationId: cmd.correlationId });
> ```

### 15.4 Error handling (system_architecture_spec.md §11)

> **Good** — the error value pinpoints the failure; errors are values and the caller decides. **Bad** — bare code with no context; exceptions for expected failures; exceptions crossing system boundaries:
> ```ts
> // Good — { code: "FileNotFound",
> //          message: "config/systems/model.json: missing 'path' field",
> //          source: "ModelSystem.initialize" }
> // Good — caller decides:
> const r = storeRecord(req);
> if (r.ok) {
>   use(r.value);
> } else {
>   logError(r.error);
>   emitFailure(r.error, correlationId);
> }
>
> // Bad — bare code: "FileNotFound". Was it the config file? The data file?
> //       Caller can't tell.
> return err({ code: "FileNotFound" });
> // Bad — exceptions for expected failures:
> function loadModel(config: ModelConfig): LoadedModel { throw new Error("missing"); }
> // Bad — exceptions crossing system boundaries, swallowed:
> try { storeRecord(req); } catch { /* no correlation id, no recovery info */ }
> ```

### 15.5 Application layer rows (system_architecture_spec.md §7, §12)

| Good | Bad |
|---|---|
| `@user/api` + `app.start("config/app.config.json")` | the entry imports 5 system modules and wires each one manually |
| `app/main.ts` is ~15 lines | `app/main.ts` is ~200 lines of orchestration |
| `app.status()` returns a high-level summary | the app polls individual systems for status |
| `app.stop()` — one call: drain, then stop systems in reverse order (§8.2) | the entry stops systems one by one, or a system is stopped mid-stream outside the lifecycle |
| Adding a system never changes `app/main.ts` | Adding a system means rewriting `main.ts` |
| After startup the app talks to systems only via the bus | `model.load(...)` called straight from the app |
| `src/app/app_api.ts` is the only module that knows system internals | the entry instantiates the bus and systems directly |

### 15.6 Wire types & generated types (system_architecture_spec.md §5.8; web_ui_tech_spec.md §6.2)

> **Good** — generated, JSON-safe, readonly. **Bad** — hand-rolled shapes and unchecked JSON:
> ```ts
> // Good — build/generated/wire/query_completed.ts (GENERATED — do not edit)
> export interface QueryCompleted {
>   readonly requestId: string;
>   readonly text: string;
>   readonly correlationId?: string;
> }
>
> // Bad — hand-written twin of a generated type (drifts the moment the schema changes)
> export interface QueryCompleted { requestId: string; text: string }
> // Bad — untyped decode at the wire boundary
> const msg = JSON.parse(raw) as any;      // unchecked downcast (§2)
> ```

### 15.7 UI-side TypeScript (web_ui_tech_spec.md §5, §8, §11)

| Good | Bad |
|---|---|
| Projection registry keyed by typed topics; payloads are the generated types (§9) | `JSON.parse` into `any`, property-drilled at every call site |
| Error display map as `satisfies Record<ErrorCode, Presentation>` with an explicit fallback arm | a `switch` over codes with a silent `default` that renders nothing |
| the one permitted cast, behind a guard: `Object.hasOwn(m, code) ? m[code as ErrorCode] : FALLBACK` | `m[code as ErrorCode]` with no guard — undefined renders |
| four states rendered from `satisfies Record<ShellState, View>` (§11.1) | three states coded; the fourth crashes at runtime |
| server state in the projection layer, view state component-local (§8.1) | one global `any` store mixing both |
| `AbortSignal` on every fetch/stream; timeout → terminal state → retry affordance (§5.2, §5.6) | dangling promises resolving after unmount |

> **Good** — the fallback arm is explicit and typed. **Bad** — the unknown-code path is accidental:
> ```ts
> const presentation = { /* one entry per projected ErrorCode */ } as const
>   satisfies Record<ErrorCode, Presentation>;
>
> export const present = (code: string): Presentation =>
>   Object.hasOwn(presentation, code) ? presentation[code as ErrorCode] : FALLBACK;   // Good
>
> export const presentBad = (code: any) => MAP[code];                                 // Bad: unknown code → undefined
> ```

---

## Change Log

| Change | Where |
|---|---|
| Initial version (pre-author draft for lead review) — TypeScript language layer: strict-mode/ESM standard and compiler-flag baseline (§2), pinned toolchain pnpm + tsc + Vite + Vitest + Biome with canonical commands (§3), `ws-`/`@user`/`@system` naming (§4), two-root module and import mechanics (§5), `Result<T, E>` error values over `WsError<Code>` with the `throw` discipline (§6), `ISystem` contract with configuration and testing realizations (§7), four-artifact app layer with generated `user_types.ts` and the enforcement stack plus one recorded deviation (§8), wire types and schema-driven type generation (§9), `deps.json` consumption via pnpm with manifest-commit pin policy (§10), base-lib and `ws-<family>-<member>` family layouts with the fake seam (§11), project layout (§12), worked example Stage 2.1 ws-ui-shell (§13), planning question catalog D1–D12 (§14), Good vs Bad (§15) | all |
| Added mandatory pre-creation GitHub org (`gh repo list ws-base-libs`) + `$WS_ROOT/ws-libs/` reuse/extend check across both `-typescript`-suffixed and legacy un-suffixed repos (realizing base_tech_spec.md §8) | §11 |

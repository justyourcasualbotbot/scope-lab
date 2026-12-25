# typescript_tech_spec.md — Language Specification (TypeScript)

This document specifies how a project built on this family of specs is realized in **TypeScript** — strict-mode, ESM: language standards and compiler flags, toolchain, naming, module and import mechanics, error-value form, interface signatures, code generation, `package.json` + lockfile and `deps.json` dependency-manifest mechanics, and concrete build and layout mechanics. It is a **language spec (`1b`)** of the layered set and is read **alongside** `base_tech_spec.md` and the architecture spec(s) it pairs with — `web_ui_tech_spec.md` for browser code, `system_architecture_spec.md` for process-based software — never instead of either. The base and the architecture specs state the rules; this spec states how TypeScript realizes them.

This document is **language-bound on purpose and domain-free**. It fixes TypeScript mechanics — the strictness flag set, the module model, the package and build targets, the `package.json` + lockfile consumption path, and the wire-type generation path — and never a product or a domain: no system responsibility, no business type, no user-facing feature appears here. Every structural name a code block or tree contains (paths, type names, package names) is normative for the mechanics it illustrates; the domain names a project fills in beside them come from `project_understanding.md`.

**Applicability and conditional scoping.** This spec applies to every project written in TypeScript — browser-side and Node-side code alike. When a project contains no TypeScript code, this document is ignored in its entirety. (A product with C/C++ firmware or a Go backend carries its respective `1b` language spec for that side — one language spec per language, never bundled.) Because TypeScript serves both browser UIs and process-based services, sections are explicitly scoped:

- **Universal (every TypeScript project):** §0–§4, §5.3, §6, §9–§12, §13–§14 (except D7, D9, D10), and §15.6.
- **Conditional on `system_architecture_spec.md` (Node / process-based TypeScript):** §5 (except §5.3), §7, §8, §14 D7, and §15.1–§15.5.
- **Conditional on `web_ui_tech_spec.md` (browser UIs):** §14 D9–D10 and §15.7 (plus concrete defaults for Web UI D1, D4, D5, D6, and D19).

Per-project answers flow in one direction: the universal mechanics are fixed here, and the toolchain decision points this spec defers (§14) are answered once at planning time and recorded in `project_understanding.md`, from which they become the project's canonical command set. Nothing downstream re-opens them.

One boundary sentence closes the set: `base_tech_spec.md` states the shared rules, matched architecture specs shape the system, and this spec states how TypeScript realizes them.

## 0. Document Map — How This Spec Joins the Set

Realizes `base_tech_spec.md` §1. The set assembles per project in three layers — **base** (always), one **language spec** per language the project is written in, then the **architecture specs** the project matches. This file is the language layer (`1b`) for TypeScript:

| # | Document | Path | Scope | Created |
|---|---|---|---|---|
| 1a | `base_tech_spec.md` | `docs/base_tech_spec.md` | Language-agnostic shared ideas — process, principles, contracts, planning | Once, reused; mandated in every set |
| 1b | `typescript_tech_spec.md` (this doc) | `docs/typescript_tech_spec.md` | TypeScript realization of the base — standards, toolchain, naming, module mechanics, build/test mechanics | Once, reused; in the set for every TypeScript project |
| 1c | architecture specs + companions (e.g. `system_architecture_spec.md`, `web_ui_tech_spec.md`, `embedded_system_spec.md`) | `docs/…` | Architecture layers, contracts, deployment, workflow | Once, reused |

A project written in several languages carries several language specs — one per language, never bundled. A multi-language project closes the language layer only when every project language has a spec.

**What this spec does NOT create.** No new per-project doc, no new log, no parallel plan. Its only per-project trace is the toolchain answers it defers, recorded in `project_understanding.md` (§14) exactly like every other planning answer. Everything else here is written once and reused.

**Self-sufficiency.** Every accepted doc carries everything needed to use it; this spec never says "see the conversation". Cross-references of the form `system_architecture_spec.md §N` use that document's stable section numbers, `web_ui_tech_spec.md §N` the UI companion's, and `base_tech_spec.md §N` the base's; internal `§N` references are to this document. A statement that contradicts an accepted doc is context pollution and is wrong.

---

## 1. Scope & Boundaries

This spec owns the **TypeScript mechanics** of the family — the concrete realization of every rule the base and architecture specs state:

| Owned here | Scope | Realization |
|---|---|---|
| Language & standards | Universal | TypeScript 5.x, the strictness flag set, ESM modules, one file extension (§2) |
| Toolchain & automation | Universal | `pnpm`, `tsc`, Vite, Vitest (with finite timeouts), Biome, `$WS_ROOT/ws-cache/pnpm`, `ws-workspaces/web-ts-vite` — canonical scripts, pins (§3, §14) |
| Naming | Universal (+ conditional rows) | `ws-<name>-typescript` repos, `@ws/<name>` packages, PascalCase types, `<Name>ErrorCode` sets, plus conditional `@user`/`@system` roots (§4) |
| Module mechanics | Conditional (`system_architecture_spec.md`); §5.3 universal | The two authored roots, import spellings, the import-rules table, private `src/details/` modules (§5) |
| Error-value form | Universal | `WsError<Code>`, `Result<T, E>`, aliases, `@ws/error` home, `throw` discipline (§6) |
| Interface signatures | Conditional (`system_architecture_spec.md`) | `ISystem`, `IApp`, `App` — the exact TypeScript surfaces (§7, §8) |
| Code generation | Conditional (`system_architecture_spec.md`) + universal wire gen | Standalone declaration-level `user_types.d.ts` (§8.5) and schema/projection wire-type generation (§9) |
| Manifest mechanics | Universal | `package.json` + `pnpm-lock.yaml` as sole authoritative TypeScript manifest (`$WS_ROOT/ws-cache/pnpm`); root `deps.json` `native_manifests` indexing in multi-language repos (§10) |
| Base-lib mechanics | Universal | Standalone out-of-tree `ws-<name>-typescript` workshop → tagged `ws-base-libs` repo → `package.json` + lockfile consumption, family fake seams, phase-gate lifecycle reviews (§11) |
| Concrete layout | Universal (+ conditional annotations) | The TypeScript entries of the project tree (§12) |

This spec **never** decides: which systems exist, what their contracts are, what a deployment stage is, or how messages flow — that is architecture shape, fixed by `system_architecture_spec.md` (and `web_ui_tech_spec.md` for browser surfaces) and per project in `project_understanding.md`; and never how work is organised — doc creation, planning, briefs, gates, git, and agents are `base_tech_spec.md`'s rules (realized here only where TypeScript mechanics attach to them, e.g. §10, §13). Lessons taught by building real TypeScript projects land in `## Amendments` in failure-mode-first form (`base_tech_spec.md` §14), never buried in prose or folded silently into the Change Log.

> **Good** — this spec fixes the shape of the lifecycle call: `initialize(configPath: string, userOverridesJson: string | undefined): Result<void, SystemError>` (§7).
> **Bad** — this spec decides which systems implement it, or what `initialize()` means for a storage system: that is architecture and domain, and lives one layer up.

## 2. Language & Standards

*(Universal — applies to every TypeScript project; realizes `system_architecture_spec.md` §3 when paired with it.)*

The project targets **TypeScript 5.x in strict mode, as ESM**. The compiler-flag baseline is fixed here and is never relaxed; every project's `tsconfig.json` files extend `tsconfig.base.json`:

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
- **`async`/`await` + `AbortSignal`** for cancellable work; long work offloads per `system_architecture_spec.md` §5.7 and announces completion as an event.
- **Named exports only.** No default exports anywhere — they make generated re-exports (§8.5) and codegen ambiguous.
- **One file extension.** `.ts` everywhere. `.tsx` is permitted only for the UI framework's component files when D9 chooses a JSX-based framework (§14) — never both spellings for the same kind of module.

> **Good** — one module system, one extension, typed at the boundaries:
> ```ts
> import { loadConfig } from "@system/systems/config/config_system";
> import type { ConfigSnapshot } from "@system/systems/config/config_types";
>
> export function parseSnapshot(raw: string): ConfigSnapshot | undefined {
>   const parsed: unknown = JSON.parse(raw);
>   return isConfigSnapshot(parsed) ? parsed : undefined;
> }
> ```
>
> **Bad** — loose typing, default exports, and mismatched authoring extensions:
> ```ts
> const cfg = JSON.parse(raw) as any;        // Bad: unchecked downcast (§2)
> import legacy from "./legacy";             // Bad: default export (§2)
> import "./legacy.js";                      // Bad: .js authoring style under bundler resolution
> ```

## 3. Toolchain & Automation

*(Universal — realizes `base_tech_spec.md` §3 & §13, and `system_architecture_spec.md` §3.1 when paired with it.)*

The universal toolchain is **`pnpm` + `tsc` + Vite + Vitest + Biome**:

| Role | Tool | Fixed here |
|---|---|---|
| Package manager | `pnpm` | Lockfile-pinned installs; `pnpm-lock.yaml` committed; CI installs with `--frozen-lockfile`; shared store rooted under `$WS_ROOT/ws-cache/pnpm` (`PNPM_STORE_DIR` / `store-dir`) |
| Type check / lib build | `tsc` | `tsc --noEmit` is the type gate; lib packages emit declarations + ESM into `dist/` |
| Build / dev server | Vite | Static, content-hashed output (`web_ui_tech_spec.md` §13.1); dev server with backend proxy (`web_ui_tech_spec.md` §13.2) |
| Unit / contract tests | Vitest | Unit, contract, and view levels 1–2 (`web_ui_tech_spec.md` §12.1) with explicit finite `testTimeout` and `hookTimeout` (`base_tech_spec.md` §13) |
| End-to-end tests | One e2e tool (D5) | Level 3 browser smoke tests (`web_ui_tech_spec.md` §12.1) with explicit finite per-test and action timeouts (`base_tech_spec.md` §13) |
| Lint + format | Biome | One canonical check: format + lint + import restrictions (§5, §8.6); `tsc --noEmit` runs beside it |

**Workspace containerization (D3).** Projects decide at planning time whether TypeScript runs inside the shared containerized workspace **`ws-workspaces/web-ts-vite`** (cloned directly into `$WS_ROOT/ws-workspaces/web-ts-vite/`, mounting `$WS_ROOT/ws-cache/pnpm`) or on a pinned host Node LTS toolchain. During planning, scan both `$WS_ROOT/ws-workspaces/` and `gh repo list ws-workspaces` before authoring any new workspace container (`base_tech_spec.md` §8), and record the host-vs-container decision in `project_understanding.md`.

**Multi-language script naming (D2).** Standalone TypeScript projects use `scripts/{generate,build,test,lint,dev}.sh`. In multi-language repositories where another language owns the top-level `scripts/build.sh` (e.g. C++23, Go, or Embedded C/C++20), browser UI scripts are scoped to `scripts/{generate,build,test,lint,dev}_ui.sh` (matching `web_ui_tech_spec.md` §3 D6) so they never collide with backend scripts. Every surface — README, task briefs, user-test checklists, and CI — invokes the canonical scripts verbatim.

Decision points deferred to planning time (consolidated in §14): package manager & pins (D1), task automation scripts (D2), toolchain pins & workspace container (D3), build & dev tooling (D4), test tooling & finite timeouts (D5), quality tooling (D6), `user_types.d.ts` generation (D7), wire-type generator pin (D8), UI framework (D9), browser support matrix (D10), strictness extras (D11), and README surface (D12). When paired with `web_ui_tech_spec.md`, this spec supplies the concrete defaults for Web UI D1, D4, D5, D6, and D19 so doc-2 questioning rounds do not re-ask them.

> **Good** — one canonical command set everywhere (standalone TS; multi-language UIs use `scripts/*_ui.sh`):
> ```text
> README, task briefs, user-test checklists, and CI all say:
>   pnpm install --frozen-lockfile
>   scripts/generate.sh     # schemas/projection → generated types (§8.5, §9) — never hand-edited
>   scripts/build.sh        # tsc --noEmit + Vite build (ui/dist/ when a browser UI is in scope)
>   scripts/test.sh         # Vitest with finite testTimeout/hookTimeout (plus e2e on gate 3)
>   scripts/lint.sh         # Biome check (format, lint, import restrictions) + tsc --noEmit
> ```
>
> **Bad** — every surface invents its own invocation:
> ```text
> README:       npm run build
> a task brief: yarn build --mode staging
> CI:           npx vite build
> # Three tools, three lockfiles, three flag sets — nobody can reproduce anyone else's artifact.
> ```

## 4. Naming & Conventions

*(Universal — realizes `base_tech_spec.md` §8 and `system_architecture_spec.md` §14.3, §16.7 in TypeScript.)*

Per `base_tech_spec.md` §8, newly created TypeScript base-lib repositories in `ws-base-libs` carry the `-typescript` language token (`ws-<name>-typescript`, e.g. `ws-error-typescript`, `ws-eventbus-typescript`, `ws-config-typescript`, `ws-ui-shell-typescript`, and family repos `ws-<family>-<member>-typescript`) so they never collide with existing legacy un-suffixed C++23 repos (`ws-error`, `ws-eventbus`, `ws-config`). Their npm package names use the uniform `@ws/<name>` scope (e.g. `@ws/error`, `@ws/eventbus`, `@ws/config`, `@ws/ui-shell`), mapped 1:1 from each repository (§11).

**Universal TypeScript naming (every TypeScript project):**

| Artefact | Name | Example |
|---|---|---|
| Base lib repo (`ws-base-libs`) | `ws-<name>-typescript` | `ws-error-typescript`, `ws-ui-shell-typescript` |
| Base lib family repo (`ws-base-libs`) | `ws-<family>-<member>-typescript` | `ws-transport-web-typescript` |
| Base lib npm package | `@ws/<name>`, subpaths `@ws/<name>/<sub>` | `import { ok } from "@ws/error"` |
| Type / interface | PascalCase | `ModelSystem`, `HealthStatus`, `AppStatus` |
| Contract interface | `I<Pascal>` | `ISystem`, `IApp` |
| Function / method / TS field | camelCase *(wire JSON fields default to `snake_case`, §9)* | `onRunQuery`, `publish`, `configPath` |
| Module-level const | camelCase | `defaultPolicy`, `fallbackPresentation` |
| Error code set | `<Name>ErrorCode` (string-literal union) | `ModelErrorCode`, `SystemErrorCode`, `AppErrorCode`, `ConfigErrorCode` |
| Error alias | `<Name>Error = WsError<<Name>ErrorCode>` | `ModelError`, `SystemError`, `AppError`, `ConfigError` |
| Result form | `Result<T, E>` with `ok()` / `err()` | `Result<ModelHandle, ModelError>` |
| Test file | `<name>.test.ts` under `tests/` | `tests/eventbus.test.ts` |
| Internal modules | under `src/details/` | `src/details/` |
| Generated file banner | `// GENERATED — do not edit; source: …` | `build/generated/wire/events.ts` |

**Conditional naming *(applies when paired with `system_architecture_spec.md`)*:**

| Artefact | Name | Example |
|---|---|---|
| Public root specifier | `@user/<module>` (§5) | `@user/api`, `@user/types` |
| Internal root specifier | `@system/<path>` (§5) | `@system/isystem`, `@system/systems/model/model_types` |
| System shared types | `<name>_types.ts` | `src/system/systems/model/model_types.ts` |
| System behavior | `<name>_system.ts` | `src/system/systems/model/model_system.ts` |
| Contract module | `isystem.ts` | `src/system/isystem.ts` |
| System internal modules | `src/details/systems/<name>/` | `src/details/systems/model/` |

> **Good** — project-independent `@ws/` package scope, conventional TypeScript names:
> ```ts
> import { ok } from "@ws/error";
> export class ModelSystem implements ISystem { /* … */ }
> export type ModelError = WsError<ModelErrorCode>;
> ```
>
> **Bad** — project-pinned scopes, ad-hoc spellings, untyped error codes:
> ```ts
> import { ok } from "@acme/error";                         // Bad: project-pinned root
> export type modelerror = WsError<any>;                    // Bad: wrong case, untyped code set
> ```

## 5. Module & Import Mechanics

*(Conditional on `system_architecture_spec.md` — except §5.3, which is universal. Browser-only UIs follow `web_ui_tech_spec.md` §4's `ui/src/{shell,views,state,client,types,ui-kit}` layers instead, keeping the `details/` private-module rule.)*

Realizes `system_architecture_spec.md` §4. The project enforces a clean two-way split at the top of the module graph via specifier scoping (package `exports` + per-target `tsconfig` paths + standalone generated declaration surface) and gate-1 Biome import restrictions (§8.6).

### 5.1 The two authored import roots

```text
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

Physical location note: `@ws/*` base libs are never authored under `src/` and never copied into the project source tree (`base_tech_spec.md` §3 & §8). They are declared in `package.json` + `pnpm-lock.yaml`, cached under `$WS_ROOT/ws-cache/pnpm`, and consumed as ordinary packages (`@ws/<name>`), identically to third-party packages (§10). A lib under development in a standalone out-of-tree workshop repository (`ws-<name>-typescript/`, §11) is never linked into the project build.

### 5.2 Import rules

Each root is its own specifier prefix — no shared parent alias (`@src/*` or `@app/*`) is ever defined, because a shared parent would place every surface on every target's path and defeat compile-time isolation: `@user/` yields `@user/api` and `@user/types`, `@system/` yields `@system/isystem` and `@system/systems/<name>/...`, and each base lib is its own package specifier (`@ws/error`, `@ws/eventbus`).

| Code location | May import `@user/*` + `@user/types` | May import `@system/*` | May import `@ws/<name>` packages |
|---|---|---|---|
| `app/main.ts` (user entry) | YES — `@user/api` only | NO — enforced (§8.6) | NO — `@ws/error` types arrive through `@user/api` |
| `src/app/app_api.ts` (app impl) | YES (it implements `@user/api`) | YES | YES |
| `src/system/systems/<name>/*.ts` (system impl) | NO | YES — base libs + other systems' `*_types.ts` only | YES |
| Standalone base-lib workshop repo (`ws-<name>-typescript/src/*.ts`, §11) | NO | NO — only its own exports and composed `@ws/*` packages | composed `@ws/*` packages only |

Import style rules (Biome enforces them at gate 1):

- Type-only edges use `import type` / `export type` (`verbatimModuleSyntax`, §2).
- Named exports only; no default exports anywhere.
- Relative specifiers are extensionless under the baseline `moduleResolution: "bundler"`. (A Node-only package that emits ESM for direct Node execution without a bundler records switching `moduleResolution` to `NodeNext` with explicit `.js` relative specifiers as a toolchain answer in D3.)
- No side-effect imports outside the entry; no dynamic `import()` crossing a root boundary.

> **Good** — a system consumes another system's shared types for data only:
> ```ts
> // src/system/systems/cache/cache_system.ts
> import type { ModelHandle, ModelMetadata } from "@system/systems/model/model_types";
> import { ok, err } from "@ws/error";
> ```
>
> **Bad** — a system reaches across sibling behavior or escapes its root with relative paths:
> ```ts
> // src/system/systems/cache/cache_system.ts
> import { ModelSystem } from "@system/systems/model/model_system";  // behavior surface — forbidden
> import "../../../src/app/app_api";                                 // relative escape — lint failure (§8.6)
> ```

### 5.3 Internal modules *(universal)*

For every library (base lib, system, or browser UI layer), internal modules live in `src/details/` (or `src/details/systems/<name>/` per system, and `<layer>/details/` in browser UIs per `web_ui_tech_spec.md` §4) and are never imported from outside the owning library or layer. Public modules live at the package's `exports` entry points, and Biome enforces that `details/` is never imported across boundaries.

> **Good** — consumer reaches for the package's public entry:
> ```ts
> import { createBus } from "@ws/eventbus";
> ```
>
> **Bad** — consumer reaches into internal implementation details:
> ```ts
> import { TopicTable } from "@ws/eventbus/src/details/topic_table";  // private — blocked by exports + lint
> ```

### 5.4 Why two authored roots instead of three

The project effectively has three surfaces in play, but only two are authored here: `@user/` and `@system/`. Each `@ws/*` base library is declared in `package.json` + `pnpm-lock.yaml`, cached under `$WS_ROOT/ws-cache/pnpm`, and resolved through normal package exports, making our own base libs physically indistinguishable from third-party npm packages (`system_architecture_spec.md` §16.7).

## 6. Error Values in TypeScript

*(Universal — realizes `base_tech_spec.md` §4, and `system_architecture_spec.md` §2.7 & §11 when paired with it.)*

Fallible operations return `Result<T, E>`; absence is `T | undefined` (or an absent optional property under `exactOptionalPropertyTypes`), never an error. Expected failures are **typed error values**, not exceptions:

```ts
// @ws/error base library — repo `ws-error-typescript` (first lib in the bootstrap: base_tech_spec.md §8)
export interface WsError<Code extends string = string> {
  readonly code: Code;         // strongly-typed code set (e.g. ModelErrorCode)
  readonly message?: string;   // pins down where/why — omitted when absent, never ""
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
export type BusError    = WsError<BusErrorCode>;     // owned by @ws/eventbus
export type ConfigError = WsError<ConfigErrorCode>;  // owned by @ws/config — aliased internally, never redefined
```

**Where `WsError` lives.** The type lives in the **`@ws/error` base library** (`ws-base-libs/ws-error-typescript`) — one shape shared by base libs, systems, browser code, and the app contract. It is the single deliberate base-lib import permitted inside user-exported `*_types.ts` modules (§8.5).

**Code sets and aliases live in one place.** Realizes `system_architecture_spec.md` §6.3 and §11.3. Each system's `<Name>ErrorCode` union and `WsError<>` alias live together in `<name>_types.ts`. Library error sets belong to their lib (`ConfigErrorCode` lives in `@ws/config`); **include-isolation rule:** any `*_types.ts` module that aliases a base-lib error type beyond `@ws/error` (such as `config_types.ts` aliasing `@ws/config`) is **internal-only** and must **never** be listed in `tools/user_types.config.json` (§8.5). Startup configuration failures reach user code through `AppError` (`"ConfigNotFound"`, `"ConfigInvalid"`, §8.1). The full catalog — every code, its meaning, and its typical recovery — is maintained in `project_understanding.md` and updated in the same change whenever a code is added.

```ts
// src/system/systems/model/model_types.ts — codes and alias in one module
import type { WsError } from "@ws/error";   // the single permitted import (§6)

export type ModelErrorCode = "FileNotFound" | "ContextOverflow" | "BadConfig";
export type ModelError = WsError<ModelErrorCode>;
```

**`throw` discipline.** Expected failures return `Result<T, E>`; `throw` is strictly for programmer errors and broken invariants; exceptions never cross system boundaries (caught at the bus boundary and reported as a fatal health failure).

> **Good** — the error value pinpoints the failure, emits a compliant wire failure event with 3-level severity, and lets the caller decide:
> ```ts
> const r = loadModel(config);
> if (!r.ok) {
>   logError(r.error);
>   bus.publish({
>     type: "model.failed",
>     source: "model",
>     timestamp: new Date().toISOString(),
>     correlation_id: cmd.correlation_id,
>     payload: {
>       error: { ...r.error, severity: "recoverable" },
>     },
>   });
>   return err(r.error);
> }
> ```
>
> **Bad** — bare codes with no origin, exceptions for expected failures, or unchecked typing:
> ```ts
> return err({ code: "FileNotFound" });                   // Bad: which file? no message or source
> function loadModel(config: ModelConfig): LoadedModel {  // Bad: throws on an expected failure
>   throw new Error("nope");
> }
> const cfg = JSON.parse(raw) as any;                     // Bad: unchecked downcast (§2)
> ```

## 7. System Contract in TypeScript

*(Conditional on `system_architecture_spec.md`.)*

Realizes `base_tech_spec.md` §6 and `system_architecture_spec.md` §6. Every system implements the same contract at `@system/isystem`:

```ts
// src/system/isystem.ts
import type { Result, WsError } from "@ws/error";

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
  initialize(configPath: string, userOverridesJson: string | undefined): Result<void, SystemError>;
  start(): Result<void, SystemError>;
  stop(): Result<void, SystemError>;

  name(): string;
  version(): string;
  health(): HealthStatus;
}
```

**System internal structure** (realizes `system_architecture_spec.md` §6.1):

```text
System (e.g. Model System, Cache System, Storage System)
├── Public API         → src/system/systems/<name>/<name>_system.ts
│   ├── Types (shared) → src/system/systems/<name>/<name>_types.ts   (other systems may import)
│   └── Interface      → src/system/systems/<name>/<name>_system.ts  (only app impl imports)
├── Internal modules   → src/details/systems/<name>/
└── Config schema      → config/systems/<name>.json
```

**System communication, configuration, and testing** realize `system_architecture_spec.md` §6.2–§6.4, §8, and `base_tech_spec.md` §13:

- Systems communicate solely over `@ws/eventbus` via events and commands — never by importing another system's `*_system.ts`.
- Each system validates its own three-tier config fail-loud at `initialize()` and on every `config.changed` hot-reload diff, escalating `requires_restart` fields via `config.requires_restart`.
- Every system runs standalone Vitest suites against an in-process bus with peer systems simulated. Every test that can hang carries an explicit finite timeout (Vitest `testTimeout` and `hookTimeout`, plus explicit e2e timeouts at gate 3), and fake timers (`vi.useFakeTimers()`) are used wherever elapsed time or backoff is under test.

## 8. App Layer in TypeScript

*(Conditional on `system_architecture_spec.md`.)*

Realizes `base_tech_spec.md` §6 and `system_architecture_spec.md` §7. The app layer has four artifacts.

### 8.1 `src/user/user_api.ts` — the public contract

The only authored module that user-facing code may import. It declares `IApp`, re-exports the standalone generated `@user/types` declaration surface (§8.5), and exposes `App`:

```ts
// src/user/user_api.ts — the only authored module app/main.ts may import
import type { Result, WsError } from "@ws/error";

// User-facing system types, emitted as a standalone declaration surface at build time (§8.5).
export type * from "@user/types";

export type AppErrorCode =
  | "ConfigNotFound" | "ConfigInvalid" | "SystemInitFailed"
  | "AlreadyRunning" | "NotRunning";
export type AppError = WsError<AppErrorCode>;

export interface AppStatus {
  readonly running: boolean;
  readonly healthySystems: number;
  readonly degradedSystems: number;
  readonly degradedDetail?: string;
}

export interface IApp {
  start(configPath: string): Result<void, AppError>;
  stop(): Result<void, AppError>;
  status(): AppStatus;
}

// Hidden implementation (§8.2), re-exported under the public name (extensionless under bundler resolution).
export { AppImpl as App } from "../app/app_api";
```

### 8.2 `src/app/app_api.ts` — the implementation (hidden from user)

```ts
// src/app/app_api.ts (internal — referenced only by src/user/user_api.ts)
import { ok, type Result } from "@ws/error";
import { createBus, type Bus } from "@ws/eventbus";
import type { AppError, AppStatus, IApp } from "@user/api";
import type { ISystem } from "@system/isystem";
import { ModelSystem } from "@system/systems/model/model_system";
import { CacheSystem } from "@system/systems/cache/cache_system";

export class AppImpl implements IApp {
  readonly #bus: Bus = createBus();
  readonly #systems: ISystem[] = [new ModelSystem(this.#bus), new CacheSystem(this.#bus)];
  #running = false;

  start(configPath: string): Result<void, AppError> {
    // 1. Load top-level config (config/app.config.json) via config system
    // 2. Wire systems to bus; initialize() each with its config path + opaque user-override JSON
    //    (any rejection aborts startup synchronously)
    // 3. start() all systems; send initial commands via bus; bus-only orchestration thereafter
    void configPath;
    this.#running = true;
    return ok();
  }

  stop(): Result<void, AppError> {
    // 1. Drain message loop
    // 2. Call stop() directly on each system in reverse initialization order
    // 3. Destroy systems in reverse initialization order
    this.#running = false;
    return ok();
  }

  status(): AppStatus {
    // Aggregates health events observed on the bus — never polls systems directly after startup.
    return { running: this.#running, healthySystems: 0, degradedSystems: 0 };
  }
}
```

### 8.3 `app/main.ts` — the user-written entry point

Lives at the top-level `app/` directory (not under `src/`). Imports only `@user/api`. (Browser UIs use `web_ui_tech_spec.md` §7.1's shell bootstrap instead.)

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

### 8.4 Why this split

| Artifact | Owned by | Imports | Purpose |
|---|---|---|---|
| `src/user/user_api.ts` | The architecture (contract) | `@ws/error` + generated `@user/types` + hidden impl re-export | Stable user-facing API across refactors |
| `build/generated/user/user_types.d.ts` | The build (from `tools/user_types.config.json`) | `@ws/error` only (zero `@system/*` references) | Surfaces user-facing system types without exposing `@system/*` |
| `src/app/app_api.ts` | The architecture team (internal) | `@user/api` + system behavior + `@ws/*` base lib packages | Implements the API; refactors freely without touching user code |
| `app/main.ts` | The user | only `@user/api` | User entry point; adding a system never changes it |

### 8.5 Generating `user_types.d.ts`

Realizes `base_tech_spec.md` §6 and `system_architecture_spec.md` §7.6. If `app/tsconfig.json` omits `@system/*`, a generated file containing `export type * from "@system/..."` will fail `tsc --noEmit`. To keep `app/tsconfig.json` completely free of `@system/*` path mappings so compile-time isolation genuinely works, `scripts/generate.sh` emits a **standalone declaration file** `build/generated/user/user_types.d.ts` containing the inlined type declarations from the user-facing `*_types.ts` modules listed in `tools/user_types.config.json` — with **zero `@system/*` imports** (only `import type { WsError } from "@ws/error"`):

```json
// tools/user_types.config.json — user-facing *_types.ts only.
// Internal-only modules (such as config_types.ts aliasing @ws/config) MUST NOT appear here (§6).
{
  "output": "build/generated/user/user_types.d.ts",
  "sources": [
    "src/system/systems/model/model_types.ts",
    "src/system/systems/cache/cache_types.ts"
  ]
}
```

```ts
// build/generated/user/user_types.d.ts — GENERATED — do not edit.
// Source: tools/user_types.config.json
import type { WsError } from "@ws/error";

export type ModelErrorCode = "FileNotFound" | "ContextOverflow" | "BadConfig";
export type ModelError = WsError<ModelErrorCode>;
export interface ModelHandle { readonly id: string; }
export interface CacheStats { readonly hits: number; readonly misses: number; }
```

*(Alternatively, `src/user` may be compiled as a TypeScript project reference whose emitted `.d.ts` boundary contains zero `@system/*` references.)* `scripts/generate.sh` runs before `tsc` (dependency-wired in `scripts/build.sh` so nothing compiles against a missing artifact) and fails loudly on any listed source module that:

- Imports anything other than `@ws/error` (internal-only `*_types.ts` modules aliasing another base lib such as `@ws/config` stay out of `tools/user_types.config.json`, §6).
- Contains runtime functions, classes, mutable state, or side effects (types, interfaces, and `as const` data only).
- Violates §9's JSON-safe rules when its owning system targets Stage 3+.

### 8.6 Enforcement

The user/internal split is enforced at four layers:

1. **Specifier scoping (`app/tsconfig.json`):** Maps `@user/api` and `@user/types` (`build/generated/user/user_types.d.ts`) and nothing else — never `@system/*`. Because `user_types.d.ts` has zero `@system/*` imports, `tsc -p app/tsconfig.json --noEmit` compiles `app/main.ts` cleanly while rejecting any `@system/*` or `@ws/eventbus` import at compile time:

```jsonc
// app/tsconfig.json — user target sees ONLY @user/api and generated @user/types
{
  "extends": "../tsconfig.base.json",
  "compilerOptions": {
    "noEmit": true,
    "paths": {
      "@user/api": ["../src/user/user_api.ts"],
      "@user/types": ["../build/generated/user/user_types.d.ts"]
    }
  },
  "include": ["./**/*.ts"]
}
```

2. **Package `exports` map:** Public package exports expose only `./api` and `./types`; `src/system/`, `src/app/`, and `src/details/` are never exported:

```json
{
  "exports": {
    "./api": "./dist/user/user_api.js",
    "./types": "./build/generated/user/user_types.d.ts"
  }
}
```

3. **Import restrictions at gate 1:** Biome bans relative escapes (`../`, `../../`) from `app/` and `src/user/` and bans `@system/*` and `src/details/` imports outside their permitted layers.
4. **Contract test:** A Vitest contract test parses `app/main.ts` and asserts its import set is strictly `@user/api`.

**Recorded deviation (`base_tech_spec.md` §6):** TypeScript's module resolver can always be bypassed by a hand-written relative path (`../src/system/...`); Biome gate-1 import restrictions plus the contract test close that escape per `base_tech_spec.md` §6's test-checked fallback. Silent lint suppressions (`biome-ignore`) on import rules are a spec violation.

**Fallback (no codegen — explicit deviation from `base_tech_spec.md` §6):** A small project may opt out of `user_types.d.ts` generation (D7) by letting `@user/api` re-export `@system/systems/*/*_types` directly. Because `base_tech_spec.md` §6 mandates enforcement by construction rather than convention, choosing this fallback is an **explicit opt-in deviation** that must be recorded with its rationale in `project_understanding.md`, acknowledging that user/internal type isolation degrades from compile-time exclusion to lint/convention.

## 9. Wire Types & Serialization in TypeScript

*(Universal — realizes `base_tech_spec.md` §5, `system_architecture_spec.md` §5.8, and `web_ui_tech_spec.md` §5.5 & §6.2.)*

Whether a system's payloads must be wire-serializable follows from its target deployment stage (declared at planning time in `project_understanding.md`):

- **Target Stage 1–2 (in-process): no constraint.** Payloads may use rich in-memory types (`Map`, `Set`, `ArrayBuffer` views) freely.
- **Target Stage 3+ (IPC / network / browser): every event and command payload must be JSON-safe.** `string`, finite `number`, `boolean`, `null`, and `readonly` arrays/records of those — nothing else. No `Date` objects, `Map`/`Set`, class instances, functions, `bigint`, `symbol`, or bare `undefined`.
- **Universal header fields** (`type`, `source`, `timestamp`, `correlation_id` — plus `target` and `expects_response` for commands) are always serializable, in every system, regardless of deployment stage.
- **Wire conventions (aligned across `system_architecture_spec.md` §5 & §11 and `web_ui_tech_spec.md` §5 & §11):**
  - **Event names:** lowercase dot-case past-tense registry literals (`"model.loaded"`, `"cache.evicted"`, `"record.stored"`, `"query.completed"`, `"model.failed"`).
  - **Command names:** imperative `PascalCase` registry literals (`"LoadModel"`, `"StoreRecord"`, `"RunQuery"`).
  - **Timestamps:** ISO-8601 / RFC 3339 UTC strings (`"2026-09-10T12:00:00Z"`) by default (matching `web_ui_tech_spec.md` §5.5; the API projection/schema is the project-level tiebreaker if a numeric epoch format is chosen).
  - **Wire JSON field casing:** `snake_case` by default across wire envelopes and payloads (`correlation_id`, `expects_response`, `request_id`), matching `system_architecture_spec.md` §5.3–§5.4 and `web_ui_tech_spec.md` §5.2–§5.3. If a project opts into internal `camelCase` translation at the boundary, the pinned D8 generator/mapper owns it — never ad-hoc per call site.
  - **Wire failure-event error payloads:** `{ code, severity, message?, source? }` where `severity` is `"recoverable" | "degraded" | "fatal"` (matching `system_architecture_spec.md` §11.2–§11.3 and `web_ui_tech_spec.md` §11.2).

**Event structure (TypeScript wire envelope):**

| Field | Type | Notes |
|---|---|---|
| `type` | `as const` registry literal | Lowercase dot-case past-tense, e.g. `"model.loaded"`, `"cache.evicted"` |
| `source` | `string` | Emitting system name |
| `timestamp` | `string` | ISO-8601 UTC string (default; projection/schema is tiebreaker) |
| `payload` | `readonly` typed interface | Event-specific data (stage rules above) |
| `correlation_id` | `string` *(optional)* | Omitted when absent (per `exactOptionalPropertyTypes`); matches originating command when applicable |

**Command structure (TypeScript wire envelope):**

| Field | Type | Notes |
|---|---|---|
| `type` | `as const` registry literal | Imperative `PascalCase`, e.g. `"LoadModel"`, `"StoreRecord"` |
| `source` | `string` | Calling system or app name |
| `target` | `string` *(optional)* | Addressed system handler; omitted ⇒ the type's single registered handler |
| `timestamp` | `string` | ISO-8601 UTC string |
| `payload` | `readonly` typed interface | Command-specific data (stage rules above) |
| `correlation_id` | `string` | For response tracking |
| `expects_response` | `boolean` | If true, handler emits a correlated response event |

**Code generation for wire types (D8).** Schemas (`schemas/*.schema.json`) and the API projection (`web_ui_tech_spec.md` §6.1) are the single sources of truth. The pinned generator (D8) emits TypeScript types into `build/generated/wire/` — never hand-edited, regenerated by `scripts/generate.sh` (or `scripts/generate_ui.sh`).

> **Good** — a Stage-4 payload is wire-ready, JSON-safe, ISO-8601 UTC, `snake_case`, and `readonly`:
> ```ts
> export interface QueryCompleted {
>   readonly request_id: string;
>   readonly text: string;
>   readonly completed_at: string;            // ISO-8601 UTC
>   readonly correlation_id?: string;
> }
> ```
>
> **Bad** — a Stage-4 payload carries non-JSON runtime shapes:
> ```ts
> export interface QueryCompleted {
>   readonly completedAt: Date;               // Date is not JSON
>   readonly tokens: Uint8Array;              // binary view — meaningless over JSON
>   readonly onDone: (cb: unknown) => void;   // functions never cross a wire
> }
> ```

## 10. Dependency Manifest — `package.json`, Lockfile & `deps.json`

*(Universal — realizes `base_tech_spec.md` §3, §8, and §10, together with `system_architecture_spec.md` §13.)*

### 10.1 Authority split — zero duplicate pins

TypeScript is a **managed-ecosystem language** with a native lockfile-backed manifest:

- **`package.json` + `pnpm-lock.yaml` is the sole authoritative manifest for all TypeScript dependencies** — both third-party npm packages and `@ws/*` base libraries published from `ws-base-libs/ws-<name>-typescript`. Never duplicate TypeScript package versions or commit refs into `deps.json`, and **never** generate `package.json` from `deps.json`.
- **Shared machine cache:** `pnpm` stores downloaded packages under `$WS_ROOT/ws-cache/pnpm` (configured via `PNPM_STORE_DIR` / `.npmrc` `store-dir`), mounted into workspace containers (`ws-workspaces/web-ts-vite`). Dependencies are never copied into the project source tree.
- **Multi-language root `deps.json` index:** In multi-language projects (or projects that also consume unmanaged/source-linked assets), root `deps.json` carries a top-level `native_manifests` map referencing `package.json` (or `ui/package.json`) by project-root-relative path without duplicating any TypeScript pins, so `$WS_ROOT/ws-tools/sync` stays the single hydration entry point and phase-gate lifecycle reviews have one starting point. Pure-TypeScript projects with no unmanaged dependencies only need `package.json` + `pnpm-lock.yaml` (no `deps.json`).

```json
// package.json (excerpt) — sole authoritative manifest for TypeScript deps
{
  "name": "my-app-ui",
  "private": true,
  "type": "module",
  "dependencies": {
    "@ws/error": "1.0.0",
    "@ws/ui-shell": "0.1.0"
  },
  "devDependencies": {
    "@biomejs/biome": "1.9.4",
    "typescript": "5.7.3",
    "vite": "6.1.0",
    "vitest": "3.0.5"
  }
}
```

```json
// Root deps.json (multi-language project excerpt) — indexes native manifests without duplicating pins
{
  "third_party": {
    "dir": "$WS_ROOT/ws-libs",
    "external_libs": {}
  },
  "native_manifests": {
    "ui": "ui/package.json"
  }
}
```

### 10.2 How pnpm and `$WS_ROOT/ws-tools/sync` use them

- **`$WS_ROOT/ws-tools/sync`** hydrates every unmanaged entry in `deps.json` into `$WS_ROOT/ws-libs/` and delegates each `native_manifests` TypeScript entry to `pnpm install --frozen-lockfile` backed by `$WS_ROOT/ws-cache/pnpm`.
- **Exact pins & frozen CI:** Direct dependencies in `package.json` use exact versions (no `^` or `~` ranges) and `pnpm-lock.yaml` is committed. CI runs `pnpm install --frozen-lockfile`, failing loudly on any lockfile drift.
- **No workshop links in manifests:** `package.json` never commits `file:../ws-...` or local workshop links; unpromoted standalone workshop repos never appear in any manifest.
- **Manifest commits:** Dependency additions and upgrades land in deliberate commits updating `package.json` and `pnpm-lock.yaml` together (`base_tech_spec.md` §10).

### 10.3 How agents use them

When a coding agent (or developer) needs a TypeScript library:

1. Read `package.json` first. If the library is already listed, reuse it — never add a second package for the same capability.
2. If not listed, check `docs/project_understanding.md`'s third-party library catalog. If listed there, add the exact pinned version to `package.json` and update `pnpm-lock.yaml`.
3. If still not listed, follow `base_tech_spec.md` §8's decision tree (including the live GitHub org inventory check before creating any base lib, §11).

> **Good** — agent reads `package.json`, sees the pinned HTTP/schema utility already declared, and reuses it.
> **Bad** — agent runs `pnpm add <second-http-client>` without checking `package.json`, or duplicates npm pins into `deps.json`.

## 11. Base Libraries in TypeScript

*(Universal — realizes `base_tech_spec.md` §3 & §8 and `system_architecture_spec.md` §14.3, §16.7.)*

**Two mandatory pre-creation GitHub org & `$WS_ROOT` inventory checkpoints (`base_tech_spec.md` §8).** Local `$WS_ROOT` is only a per-machine synced cache — never assume it reflects repositories created for other projects:

1. **Once during project planning** — before `docs/project_understanding.md` or `docs/project_plan.md` schedules any TypeScript base-lib, workspace, or sandbox creation, scan **both** `$WS_ROOT/{ws-libs,ws-cache,ws-workspaces,ws-sandboxes}` **and** the live GitHub organisations (`gh repo list ws-base-libs`, `ws-workspaces`, `ws-sandboxes`), matching by **capability and language** across both `-typescript`-suffixed names (`ws-<name>-typescript`) and legacy un-suffixed repos (explicitly noting that legacy un-suffixed repos such as `ws-error`, `ws-eventbus`, and `ws-config` are C++23 repos, not TypeScript packages). Record the reuse / extend / create inventory in `docs/spec_selection.md` and ratify it in `docs/project_understanding.md`.
2. **Before creating any base library mid-project** — whenever a new reusable capability surfaces after planning, re-run the `$WS_ROOT` + GitHub org scan, audit any existing sibling or legacy repo, present the reuse / extend / create recommendation, and obtain **explicit lead sign-off** before creating a standalone workshop copy or requesting a new repository.

Reuse an existing TypeScript repo when it fits; extend it upstream (standalone clone → branch → test → PR preferred) when it is close; create a new workshop repo only when nothing suitable exists.

**Creation — standalone workshop (outside `<project-root>/`).** A new TypeScript base lib is developed standalone in its own repository working copy outside `<project-root>/` — never committed inside the app repository:

```text
ws-<name>-typescript/                   ← standalone workshop repo — never inside `<project-root>/`
├── src/
│   ├── index.ts                        ← public entry — exports map "." (PERMANENT)
│   └── details/                        ← internal modules (§5.3)
├── tests/                              ← standalone Vitest suite (with finite timeouts), zero project deps
├── package.json                        ← name "@ws/<name>", "type": "module", exports map
├── tsconfig.json                       ← extends strictness baseline (§2)
├── biome.json
└── README.md                           ← purpose, quick start, API reference, examples, quirks
```

```json
// ws-<name>-typescript/package.json (excerpt) — permanent package surface
{
  "name": "@ws/<name>",
  "version": "0.1.0",
  "type": "module",
  "exports": {
    ".": {
      "types": "./dist/index.d.ts",
      "import": "./dist/index.js"
    }
  }
}
```

There is **no path from the workshop into the project build**: `package.json` never links a local workshop path (`file:../ws-...`), and no app target imports from a workshop directory. While in the workshop, the lib builds (`tsc`), lints (`biome`), and passes Vitest standalone.

**Promotion — at first use.** The moment the project needs the lib, it is promoted: pushed to `ws-base-libs/ws-<name>-typescript` (via the version-control sub-agent, `system_architecture_spec.md` §17.3), tagged SemVer `v0.1.0`, published/declared with an exact pin in `package.json` + `pnpm-lock.yaml` (cached under `$WS_ROOT/ws-cache/pnpm`), and consumed identically to any third-party package.

**Modification — standalone clone again.** To extend an existing `@ws/*` base lib: clone its `ws-base-libs` repo into the working area outside `<project-root>/`, work on a branch, pass standalone `tsc`, Biome, and Vitest, and open an upstream PR (preferred) or record a project extension branch-ref with rationale in `project_understanding.md`'s branch-ref register. Never copy-paste base-lib source into a system or UI layer.

**Phase-gate library lifecycle reviews (`base_tech_spec.md` §8).** Run at every phase gate and before any release:

- **Pin hygiene:** every TypeScript dependency in `package.json` is exact-pinned and locked in `pnpm-lock.yaml` (no floating ranges, no stale pre-release branches).
- **Branch-ref register:** every unmerged extension branch is still listed with rationale and PR status, or has been upstreamed/retired.
- **Continued justification:** any base lib that never generalized beyond one consumer is a candidate to fold back in; every promoted lib still builds and passes its standalone tests.
- **Workshop cleanliness:** no forgotten or orphaned `ws-*-typescript/` workshop clones remain unpromoted or unmerged in the working area.

### 11.1 Library families — `ws-<family>-<member>-typescript`

A base capability with one member per runtime or framework (e.g. `ws-transport-web-typescript` and `ws-transport-node-typescript`, or `ws-ui-shell-react-typescript`) is a **family**: one repo per member implementing one shared contract package, publishing an in-memory test double at `@ws/<family>-<member>/fake` (via its `package.json` `exports` map) so downstream systems and views test standalone without a live network or backend (`base_tech_spec.md` §13).

> **Good** — consume the promoted, lockfile-pinned package (and its `/fake` seam in tests):
> ```ts
> import { createBus } from "@ws/eventbus";                  // pinned in package.json + pnpm-lock.yaml
> import { createFakeTransport } from "@ws/transport-web/fake";
> ```
>
> **Bad** — reach into a standalone workshop clone or copy-paste internals:
> ```ts
> import "../../../ws-eventbus-typescript/src/index";        // Bad: unpromoted workshop escape
> ```

## 12. Project Layout in TypeScript

*(Universal — realizes `base_tech_spec.md` §3 and `system_architecture_spec.md` §16.3. Entries tagged `(system_architecture_spec.md)` apply to Node / process-based TypeScript apps; browser UIs live under `ui/` owned by `web_ui_tech_spec.md` §4.)*

```text
<project-root>/
├── docs/
│   ├── spec_selection.md            # spec-assembly record + planning reuse/extend/create inventory
│   ├── base_tech_spec.md            # 1a — base spec — language-agnostic shared ideas
│   ├── typescript_tech_spec.md      # 1b — this document — TypeScript language spec
│   ├── system_architecture_spec.md  # 1c — when process-based TypeScript is in scope
│   ├── web_ui_tech_spec.md          # 1c — when a browser UI is in scope
│   ├── project_understanding.md     # 2 — idea, contracts, accepted stack, toolchain answers, error catalog
│   ├── testing_spec.md              # 3 — when/how/what to verify, CI gates
│   ├── git_workflow.md              # 4 — git/GitHub conventions
│   ├── project_plan.md              # 5 — phased plan with stage + task briefs
│   ├── agent_workflow.md            # 6 — agent operating rules (optional)
│   ├── api_projection.md            # optional — browser API projection (web_ui_tech_spec.md §6 D10(b))
│   └── worklog.md                   # 7 — append-only execution log, one entry per Task ID
├── app/                             # user-written entry point (§8.3) (system_architecture_spec.md)
│   ├── main.ts
│   └── tsconfig.json                # maps @user/api + @user/types only (§8.6)
├── src/                             # (system_architecture_spec.md)
│   ├── user/                        # ★ public root (§5.1) — user_api.ts
│   ├── app/                         # hidden implementation (§8.2) — app_api.ts
│   ├── system/                      # ★ internal root (§5.1) — isystem.ts, systems/
│   └── details/                     # internal modules (§5.3)
├── ui/                              # optional — browser UI root owned by web_ui_tech_spec.md when in scope
├── build/
│   └── generated/                   # generated artifacts (§8.5, §9) — gitignored, never hand-edited
├── tests/                           # Vitest suites + contract tests
├── tools/                           # generation source lists (e.g. user_types.config.json)
├── scripts/                         # canonical commands (§3, D2)
├── config/                          # runtime config (three tiers, §7)
├── schemas/                         # JSON/OpenAPI schemas (§9); optional deps.schema.json (multi-language only)
├── tmp/                             # ephemeral agent working files — gitignored, never committed
│   ├── handoff/                     # handoff files: tmp/handoff/<task-id>.md
│   └── scratchpad/                  # planning scratchpads: tmp/scratchpad/planning/<doc>.md
├── package.json                     # sole authoritative TS manifest ("type": "module", §10)
├── pnpm-lock.yaml                   # committed lockfile (§3, §10)
├── tsconfig.base.json               # strictness baseline (§2)
├── tsconfig.json
├── biome.json                       # format + lint + import restrictions (§8.6)
├── vite.config.ts                   # build + dev server (§3)
├── deps.json                        # optional — multi-language native_manifests index / non-TS deps only (§10)
└── README.md
```

External TypeScript dependencies are **never** stored inside `<project-root>/` — they are cached under `$WS_ROOT/ws-cache/pnpm` (§10). Standalone base-lib workshops (`ws-<name>-typescript/`) and sandboxes live outside `<project-root>/` (§11), and shared component documents live in `$WS_ROOT/ws-docs/` tracked by reference. **Absolute paths are forbidden in specs, plans, and briefs**; every path is relative to `<project-root>` or uses `$WS_ROOT`.

## 13. Worked Example — Stage 2.1 `ws-ui-shell-typescript`

*(Illustrative brief structure for creating a TypeScript base library from scratch — assumes the mandatory planning-time `ws-base-libs` + `$WS_ROOT` inventory recorded in `docs/spec_selection.md` and ratified in `docs/project_understanding.md` confirmed no existing TypeScript UI shell repository to reuse or extend. Per `base_tech_spec.md` §9, executor briefs carry zero `§` spec pointers — every required rule is inlined into the brief.)*

**Stage brief 2.1 — `ws-ui-shell-typescript` base library**

| Field | Value |
|---|---|
| Stage ID | 2.1 |
| Goal | Create and promote the reusable browser app-shell base library — shell regions, always-on routes (not-found and fatal-error), and the error boundary that contains broken views. |
| Delivers | Standalone workshop repository `ws-ui-shell-typescript` (outside `<project-root>/`: `src/index.ts`, `src/shell.ts`, `src/error_boundary.ts`, `src/routes.ts`, `tests/shell.test.ts`, `package.json` for `@ws/ui-shell`, `tsconfig.json`, `biome.json`, `README.md`), promoted to `ws-base-libs/ws-ui-shell-typescript` tagged `v0.1.0`, pinned in the app's `package.json` + `pnpm-lock.yaml` (cached in `$WS_ROOT/ws-cache/pnpm`), and verified by a stub consumer test in the app repo. |
| Depends on | Stage 1.4 (scaffold closed: repo, `pnpm` + `tsconfig.base.json`, `package.json`, `biome.json`, directory skeleton). |
| Stage context | Package `@ws/ui-shell` (GitHub repo `ws-base-libs/ws-ui-shell-typescript`); depends on `@ws/error` only; `"type": "module"` ESM; TypeScript 5.x strictness baseline (`strict`, `noUncheckedIndexedAccess`, `exactOptionalPropertyTypes`, `noImplicitOverride`, `noFallthroughCasesInSwitch`, `noImplicitReturns`, `verbatimModuleSyntax`, `isolatedModules`, `forceConsistentCasingInFileNames`); named exports only (no default exports); `import type` for type-only edges; `readonly` fields on all shared types; extensionless relative specifiers under bundler resolution; internal helpers live under `src/details/` and are never exported; Vitest configured with finite `testTimeout` and `hookTimeout`. The shell owns the layout regions (`navigation`, `content`, `status`), the always-on routes — not-found (with a way back) and fatal-error — plus the error boundary that contains a broken view so no screen is ever blank. The accepted UI framework is recorded in `project_understanding.md`. Errors are values (`Result<T, E>` over `WsError<Code>` with `code`, optional `message`, optional `source`): load and fatal paths map error values onto the four-state contract (`"loading" \| "empty" \| "error" \| "content"`) using `satisfies` lookup tables with an explicit unknown-code fallback; never throw expected failures across boundaries. All paths are relative to the relevant repo root (or `$WS_ROOT`) — no absolute paths. Built and tested standalone in its own workshop repo outside `<project-root>/`; Task 2.1.5 promotes it at stage close via the version-control sub-agent. |
| Stage gate | 1. Standalone `tsc --noEmit` + Biome clean under the strictness baseline inside `ws-ui-shell-typescript`. 2. `tests/shell.test.ts` passes within finite timeout (regions render; not-found and fatal routes resolve; error boundary contains a throwing view; all four states render from fixtures). 3. After promotion (Task 2.1.5): stub consumer test in the app repo builds and passes against the lockfile-pinned `@ws/ui-shell` package hydrated via `$WS_ROOT/ws-cache/pnpm`. 4. User runs `scripts/test.sh` (or `scripts/test_ui.sh`) and confirms green. |

**Task 2.1.1 — shell regions + error boundary**

| Field | Value |
|---|---|
| Task ID | 2.1.1 |
| Goal | Implement the shell's region layout and the error boundary that contains broken views inside the standalone `ws-ui-shell-typescript` workshop repo. |
| Context | Task-specific slice (stage brief above carries the rest): define string-literal union `ShellRegion = "navigation" \| "content" \| "status"` and `ShellState = "loading" \| "empty" \| "error" \| "content"`, plus `ShellLayoutProps` and `ErrorBoundaryProps` with `readonly` fields. The error boundary catches render-time failures from child views and renders the fatal presentation from a `WsError` value (showing user-safe message plus a detail disclosure with `code`, `message`, and `source`), never a bare string or blank screen. Modules `src/shell.ts` and `src/error_boundary.ts`; public barrel `src/index.ts`; package `@ws/ui-shell`; `package.json` `exports` map exposes `"."` only (`src/details/` stays private). |
| Inputs | Stage 1.4 closed; standalone `ws-ui-shell-typescript` workshop repo initialized outside `<project-root>/`; accepted UI framework recorded in `project_understanding.md`. |
| Outputs | `src/index.ts`, `src/shell.ts`, `src/error_boundary.ts`, `tests/shell.test.ts`, `package.json`, `tsconfig.json`, `biome.json`, `README.md` (all inside the standalone `ws-ui-shell-typescript` workshop repo). |
| Files touched | The eight files listed in Outputs (create, all inside standalone `ws-ui-shell-typescript/`). |
| Steps | 1. Create the canonical package layout inside standalone `ws-ui-shell-typescript/` with `package.json` (`"@ws/ui-shell"`, `"type": "module"`, exact pin on `@ws/error`, `"exports"` exposing `"."`), `tsconfig.json` extending the strictness baseline, `biome.json`, and `README.md`. 2. Implement `ShellRegion`, `ShellState`, and the region layout component/surface in `src/shell.ts`. 3. Implement the error boundary in `src/error_boundary.ts` keyed on `WsError` values with a `satisfies` presentation map and explicit fallback arm. 4. Re-export the public surface from `src/index.ts` (named exports only). 5. Write `tests/shell.test.ts` with Vitest (explicit finite `testTimeout` and `hookTimeout`): each region renders in isolation; a throwing child view is contained and displays the error boundary with the error's `message` and `code`; all four `ShellState` values render from fixtures. 6. Run standalone `tsc --noEmit`, Biome check, and Vitest inside `ws-ui-shell-typescript/`. |
| Tests | `tests/shell.test.ts`: each `ShellRegion` renders; a throwing child view triggers the error boundary with no unhandled rejection; every `ShellState` renders non-empty output; unknown error codes hit the fallback disclosure; zero network or backend dependencies. |
| Depends on | 1.4.2 (scaffold complete). |
| Handoff note | Task 2.1.2 (always-on routes: not-found + fatal-error) adds `src/routes.ts` and updates `src/index.ts`, so 2.1.2 serialises after 2.1.1 (disjoint-file rule). Task 2.1.5 promotes `ws-ui-shell-typescript` via the version-control sub-agent (`ws-base-libs/ws-ui-shell-typescript`, tag `v0.1.0`), pins `@ws/ui-shell` in the app's `package.json` + `pnpm-lock.yaml`, and adds the gate-3 stub consumer test. At execution time, write the handoff file to `<app-repo>/tmp/handoff/2.1.1.md` (inside the **app repository's** `tmp/handoff/`, never inside the standalone workshop repo). |

What this worked example demonstrates:

- **Conflict avoidance:** Task 2.1.2 updates `src/index.ts` created by 2.1.1, so 2.1.2 serialises strictly after 2.1.1 rather than running in parallel.
- **Standalone out-of-tree workshop → uniform consumption:** Nothing in `<project-root>/` references `ws-ui-shell-typescript/` before promotion; after Task 2.1.5 pushes and tags `v0.1.0`, every downstream task consumes `@ws/ui-shell` from `package.json` + `pnpm-lock.yaml` identically to any third-party package.
- **Self-contained briefs:** Every compiler flag, naming rule, timeout rule, and contract is inlined — zero `§` spec pointers appear in either brief.

## 14. Planning-Time Question Catalog

*(Universal — with D7 conditional on `system_architecture_spec.md` and D9–D10 conditional on `web_ui_tech_spec.md`.)*

Consolidates every TypeScript toolchain decision point this spec defers (§3). When paired with `web_ui_tech_spec.md`, **this catalog supplies the concrete defaults for Web UI D1, D4, D5, D6, and D19** so doc-2 questioning rounds do not re-ask them.

- **Targeted, not exhaustive** (`base_tech_spec.md` §2): one round covers D1–D6; D7–D12 close in a second pass or fall to their defaults.
- **Stack acceptance comes first** (`base_tech_spec.md` §2): the accepted TypeScript stack is the premise of every row below.
- **Unanswered items default to the recommendation and are flagged** `assumed default` in `project_understanding.md`.

| ID | Question | Options (condensed) | Recommended default | Recorded in |
|---|---|---|---|---|
| D1 | Package manager & pins *(supplies Web UI D5)* | `pnpm` + committed lockfile (`$WS_ROOT/ws-cache/pnpm`) / npm / yarn | `pnpm`, exact-version pins in `package.json`, committed `pnpm-lock.yaml`, CI `--frozen-lockfile` | `project_understanding.md` — toolchain answers |
| D2 | Task automation scripts *(supplies Web UI D6)* | `scripts/{generate,build,test,lint,dev}.sh` (standalone TS) or `scripts/*_ui.sh` (multi-language repos) / raw commands | Canonical `scripts/` wrappers (`scripts/*_ui.sh` in multi-language repos); briefs, checklists, and CI invoke only the scripts | `project_understanding.md` — toolchain answers |
| D3 | Toolchain pins & workspace container | TypeScript 5.x exact minor + Node LTS major; `ws-workspaces/web-ts-vite` container vs. host-native; `NodeNext` + `.js` for direct Node ESM | Pin TS + Node LTS; scan `$WS_ROOT/ws-workspaces/` and `gh repo list ws-workspaces` during planning and adopt `ws-workspaces/web-ts-vite` when reproducibility/isolation justifies it; bundler resolution default | `project_understanding.md` — toolchain answers |
| D4 | Build & dev tooling *(supplies Web UI D4)* | Vite (dev server + static build) / alternative bundler / `tsc`-only | Vite + `tsc --noEmit`; content-hashed `ui/dist/` and dev proxy are mandatory for browser UIs | `project_understanding.md` — toolchain answers |
| D5 | Test tooling, finite timeouts & e2e *(supplies Web UI D19)* | Vitest (`testTimeout`/`hookTimeout`) / other runner; one e2e tool with finite per-test and action timeouts | Vitest with finite timeouts (e.g. 15 s) for levels 1–2, one e2e tool with finite timeouts (e.g. 30 s) for level 3 (`web_ui_tech_spec.md` §12.2) | `project_understanding.md` — toolchain answers (and `testing_spec.md`) |
| D6 | Quality tooling *(supplies Web UI D1/D6)* | Biome / ESLint + Prettier | Biome as the single canonical check (format + lint + import restrictions) plus `tsc --noEmit` | `project_understanding.md` — toolchain answers |
| D7 | `user_types.d.ts` generation *(conditional — `system_architecture_spec.md`)* | Standalone generated declaration file (default) / fallback no-codegen | Generated standalone `build/generated/user/user_types.d.ts`; no-codegen fallback is an explicit opt-in deviation from `base_tech_spec.md` §6 and must be recorded with rationale | `project_understanding.md` — toolchain answers |
| D8 | Wire-type generator pin | Pinned schema→TS generator / hand-written types + contract tests | Pinned generator over `schemas/*.schema.json` + API projection into `build/generated/wire/`; generated files never hand-edited | `project_understanding.md` — toolchain answers |
| D9 | UI framework *(conditional — `web_ui_tech_spec.md`)* | React / Vue / Solid / Svelte / Web Components — owned by `web_ui_tech_spec.md` §3 (D2) | Team's existing expertise; else established vdom (form-heavy) or fine-grained (stream-dense) | `project_understanding.md` — UI section |
| D10 | Browser support matrix *(conditional — `web_ui_tech_spec.md`)* | Evergreen current + previous majors / explicit list | Evergreen policy plus recorded customer requirements (`web_ui_tech_spec.md` §12.2) | `project_understanding.md` — UI section |
| D11 | Strictness extras | Baseline only / + `noUnusedLocals`, `noUnusedParameters`, `noPropertyAccessFromIndexSignature` | Baseline plus unused-code flags; relaxation is never an option (§2) | `project_understanding.md` — toolchain answers |
| D12 | README surface | Full canonical command set / minimal / none | Full canonical set used verbatim — README never invents invocations | `project_understanding.md` — toolchain answers |

## 15. Good vs Bad — TypeScript Reference

### 15.1 Layer-rule imports *(conditional — `system_architecture_spec.md` §4.2)*

> **Good** — data-only `*_types` import:
> ```ts
> import type { ModelHandle, ModelMetadata } from "@system/systems/model/model_types";
> ```
>
> **Bad** — importing sibling behavior or escaping via relative paths:
> ```ts
> import { ModelSystem } from "@system/systems/model/model_system";   // direct behavioral coupling
> import "../../../src/app/app_api";                                  // relative escape across root
> ```

### 15.2 Handler dispatch *(conditional — `system_architecture_spec.md` §5.7)*

> **Good** — handler offloads long work and publishes completion as a past-tense dot-case event:
> ```ts
> onRunQuery(cmd: RunQueryCommand): void {
>   void this.#executor.submit(cmd.payload.input).then((result) =>
>     this.#bus.publish({
>       type: "query.completed",
>       source: "query",
>       timestamp: new Date().toISOString(),
>       correlation_id: cmd.correlation_id,
>       payload: { request_id: cmd.payload.request_id, text: result.text, completed_at: new Date().toISOString() },
>     }));
> }
> ```
>
> **Bad** — handler blocks its system's single inbound worker synchronously:
> ```ts
> onRunQuery(cmd: RunQueryCommand): void {
>   const result = this.#engine.runBlockingSync(cmd.payload.input);   // stalls all queued messages
>   this.#bus.publish({ type: "QueryCompleted", payload: result });   // wrong casing + missing envelope fields
> }
> ```

### 15.3 System communication *(conditional — `system_architecture_spec.md` §6.2)*

> **Good** — publish past-tense dot-case event on the bus:
> ```ts
> this.#bus.publish({
>   type: "record.stored",
>   source: "storage",
>   timestamp: new Date().toISOString(),
>   correlation_id: cmd.correlation_id,
>   payload: { record_id: recordId },
> });
> ```
>
> **Bad** — direct cross-system method call:
> ```ts
> storage.store(record);           // breaks the data-only contract
> notifier.sendReceipt(recordId);  // tight coupling between systems
> ```

### 15.4 Error handling *(conditional — `system_architecture_spec.md` §11)*

> **Good** — typed `Result<T, E>` with `code`, `message`, and `source`; caller decides:
> ```ts
> const r = storeRecord(req);
> if (r.ok) {
>   use(r.value);
> } else {
>   logError(r.error);
>   emitFailure({ ...r.error, severity: "recoverable" }, cmd.correlation_id);
> }
> ```
>
> **Bad** — bare code or thrown expected failure crossing a boundary:
> ```ts
> if (!exists) {
>   throw new Error("missing");                   // expected failure thrown as exception
> }
> return err({ code: "NotFound" });               // bare code — no message or source to trace origin
> ```

### 15.5 Application layer rows *(conditional — `system_architecture_spec.md` §7, §12)*

| Good | Bad |
|---|---|
| `app/main.ts` imports `@user/api` only and calls `app.start("config/app.config.json")` | entry imports 5 system modules and wires each one manually |
| `app/main.ts` is ~15 lines | `app/main.ts` is ~200 lines of orchestration |
| `app.status()` aggregates bus health events | app polls individual systems for status |
| Adding a system updates `src/app/app_api.ts` (and `tools/user_types.config.json` if user-facing) — `app/main.ts` stays untouched | adding a system rewrites `app/main.ts` |

### 15.6 Wire types & generated types *(universal)*

> **Good** — generated, JSON-safe, ISO-8601 UTC, `snake_case`, `readonly`:
> ```ts
> // build/generated/wire/query_completed.ts (GENERATED — do not edit)
> export interface QueryCompleted {
>   readonly request_id: string;
>   readonly text: string;
>   readonly completed_at: string;
>   readonly correlation_id?: string;
> }
> ```
>
> **Bad** — hand-rolled twin with non-JSON types or unchecked `as any`:
> ```ts
> export interface QueryCompleted {
>   requestId: string;
>   completedAt: Date;                              // Date is not JSON-safe
>   raw: any;                                       // unchecked any destroys contract safety
> }
> ```

### 15.7 UI-side TypeScript *(conditional — `web_ui_tech_spec.md` §5, §8, §11)*

| Good | Bad |
|---|---|
| Projection registry keyed by typed topics; payloads are generated types (§9) | `JSON.parse` into `any`, property-drilled at every call site |
| Error display map as `satisfies Record<ErrorCode, Presentation>` with explicit fallback arm | `switch` over codes with a silent `default` |
| Cast only behind a runtime guard: `Object.hasOwn(m, code) ? m[code as ErrorCode] : FALLBACK` | `m[code as ErrorCode]` with no guard |
| Four states rendered from `satisfies Record<ShellState, View>` | three states coded; fourth crashes at runtime |
| `AbortSignal` on every fetch/stream; timeout → terminal state → retry affordance | dangling promises resolving after unmount |

---

## Amendments

| What broke | Why | Rule | Where |
|---|---|---|---|
| *(None recorded yet — failure-mode-first entries land here per `base_tech_spec.md` §14.)* | — | — | — |

## Change Log

| Change | Where |
|---|---|
| Initial version (pre-author draft for lead review) — TypeScript language layer (§0–§15) | all |
| Added mandatory pre-creation GitHub org (`gh repo list ws-base-libs`) + `$WS_ROOT/ws-libs/` reuse/extend check across both `-typescript`-suffixed and legacy un-suffixed repos | §11 |
| Reconciled with `base_tech_spec.md`, `system_architecture_spec.md`, and `web_ui_tech_spec.md`: switched to `package.json` + `pnpm-lock.yaml` as sole authoritative TS manifest with `$WS_ROOT/ws-cache/pnpm` and root `deps.json` `native_manifests` indexing (removing `third_party/`, `type: "submodule"`, and generated `package.json`); moved base-lib workshops out-of-tree (`ws-<name>-typescript/` with `@ws/<name>` packages, phase-gate lifecycle reviews, and `docs/spec_selection.md` inventory); added `ws-workspaces/web-ts-vite` planning scan, multi-language `scripts/*_ui.sh` scoping, and Vitest timeouts (§3, §14); tagged universal vs. `system_architecture_spec.md`-conditional and `web_ui_tech_spec.md`-conditional sections; fixed `user_types.d.ts` + `app/tsconfig.json` compile contradiction (§8.5–§8.6), excluded internal-only `config_types.ts` from `user_types.d.ts` (§6, §8.5), marked no-codegen fallback as a `base_tech_spec.md` §6 deviation (§8.6, D7), removed `.js` from bundler-resolution snippets (§8.1, §11), fixed missing `Result`/`ok` imports in §8.2; aligned §9 wire events to lowercase dot-case, ISO-8601 UTC timestamps, `snake_case` wire JSON default, `target`/`expects_response` on commands, and 3-level `severity` on wire error events; cleaned §12 `docs/` ordering and §13 brief `§` pointers; added `## Amendments` lane | Intro, §1–§15, Amendments |
| Full-length alignment & expansion pass: restored full prose, concrete manifest/config/tsconfig/exports snippets, and complete Good/Bad code blocks across §§2–15; made explicit `PNPM_STORE_DIR` cache config and the ban on generating `package.json` from `deps.json` (§10.1); added explicit e2e finite timeouts alongside Vitest `testTimeout`/`hookTimeout` (§3, §7, §14 D5); expanded §8.5–§8.6 with concrete `tools/user_types.config.json`, `app/tsconfig.json`, and `exports` map examples; expanded §11 with both mandatory org-inventory checkpoints, package manifest example, and structured phase-gate lifecycle review items; added neutral `ui/` and optional `schemas/deps.schema.json` annotations in §12; expanded §13 Task 2.1.1 to a full unabridged brief with zero `§` pointers and complete structural takeaways; added full Bad counterparts across §15.1–§15.6 | Intro, §1–§15 |
# cpp23_tech_spec.md — Language Specification (C++23 / CMake)

This document specifies how a project built on this family of specs is realized in **C++23 with CMake as its build system**: language standards, toolchain, target and testing mechanics, naming, include mechanics, error-type form, interface signatures, code generation, dependency-manifest mechanics, and concrete build and layout mechanics. It is a **language spec** of the layered set and is read **alongside** `base_tech_spec.md` and the project's matched architecture spec(s) (most commonly `system_architecture_spec.md`) — never instead of either. The base and architecture specs state the rules; this spec states how C++23/CMake realizes them.

This document is **language-bound on purpose and domain-free**. It fixes C++23/CMake mechanics — the feature set, the header model, the include roots, the CMake targets, the `deps.json` consumption path — and never a product or a domain: no system responsibility, no business type, no user-facing feature appears here. Every name a code block or tree contains (paths, type names, namespaces, CMake targets) is normative for the mechanics it illustrates; the domain names a project fills in beside them come from `project_understanding.md`.

It applies to every project written in C++23 (with CMake as its build system). When a project contains no C++23 code, this document is ignored in its entirety. Sections §2–§6, §10–§12, and §14 apply to every C++23/CMake project (with clauses specific to `system_architecture_spec.md` explicitly marked where they appear); sections §7–§9, §13, and §15 apply only when the project includes `system_architecture_spec.md`.

Per-project answers flow in one direction: the universal mechanics are fixed here, and the toolchain decision points this spec defers (presets, build directories, task scripts, workspace container, compiler pin, test framework — §14) are answered once at planning time and recorded in `project_understanding.md`, from which they become the project's canonical command set. Nothing downstream re-opens them.

One boundary sentence closes the set: the base and architecture specs state the rules; this spec states how C++23/CMake realizes them.

## 0. Document Map — How This Spec Joins the Set

Realizes `base_tech_spec.md` §1. The set assembles per project in three layers — **base** (always), one **language spec** per language the project is written in, then the **architecture specs** the project matches. This file is the language layer (1b) for C++23:

| # | Document | Path | Scope | Created |
|---|---|---|---|---|
| 1a | `base_tech_spec.md` | `docs/base_tech_spec.md` | Language-agnostic shared ideas — process, principles, contracts, planning | Once, reused; mandated in every set |
| 1b | `cpp23_tech_spec.md` (this doc) | `docs/cpp23_tech_spec.md` | C++23/CMake realization of the base — standards, toolchain, naming, include mechanics, build/test mechanics | Once, reused; in the set for every C++23 project |
| 1c | architecture specs + companions (e.g. `system_architecture_spec.md`, `web_ui_tech_spec.md`) | `docs/…` | Architecture layers, contracts, deployment, workflow | Once, reused |

A project written in several languages carries several language specs — one per language, never bundled. A multi-language project closes the language layer only when every project language has a spec.

**What this spec does NOT create.** No new per-project doc, no new log, no parallel plan. Its only per-project trace is the toolchain answers it defers, recorded in `project_understanding.md` (§14) exactly like every other planning answer. Everything else here is written once and reused.

**Self-sufficiency.** Every accepted doc carries everything needed to use it; this spec never says "see the conversation". Cross-references of the form `system_architecture_spec.md §N` use that document's stable section numbers, and `base_tech_spec.md §N` the base's; internal `§N` references are to this document. A statement that contradicts an accepted doc is context pollution and is wrong.

---

## 1. Scope & Boundaries

This spec owns the **C++23/CMake mechanics** of the family — the concrete realization of every rule the base and architecture specs state:

| Owned here | Realization |
|---|---|
| Language standards | The C++23 feature set, headers-not-modules, `.h` everywhere, include-guard rule (§2) |
| Toolchain | CMake, presets, per-preset build dirs, task scripts, `ws-workspaces/cpp23` container, compiler pin (§3, §14) |
| Build/test mechanics | CMake target/visibility conventions, CTest integration, mandatory test timeouts, unit-test framework, standalone workshop lib builds (§3.1, §3.2, §11, §14) |
| Naming | Universal `ws::` / `ws::core::<name>` / `ws-<name>-cpp23` (and legacy `ws-<name>`) / `ws-<name>` targets, plus conditional `system_architecture_spec.md` naming (§4) |
| Include mechanics | `$WS_ROOT/ws-libs/` target-isolated consumption, per-target `PRIVATE` `src/details/`, plus conditional `include/user/` + `include/system/` split (§5) |
| Error-type form | `Error<Code>` struct, `std::expected`, aliases, where the template lives (§6) |
| Interface signatures *(conditional)* | `ISystem`, `ws::App` — the exact C++ surfaces when paired with `system_architecture_spec.md` (§7, §8) |
| Code generation *(conditional)* | `user_types.h` assembly, named guards, build dependency wiring when paired with `system_architecture_spec.md` (§8) |
| Wire types *(conditional)* | Event and Command C++23 structures and stage-driven serialization rules when paired with `system_architecture_spec.md` (§9) |
| Manifest mechanics | `deps.json` consumption from `$WS_ROOT/ws-libs/` via CMake (§10) |
| Concrete layout | The universal C++23/CMake entries of the project tree, plus conditional `system_architecture_spec.md` entries (§12) |

This spec **never** decides: which systems exist, what their contracts are, what a deployment stage is, or how messages flow — that is architecture shape, fixed by `system_architecture_spec.md` and per project in `project_understanding.md`; and never how work is organised — doc creation, planning, briefs, gates, git, agents are `base_tech_spec.md`'s rules (realized here only where C++23 mechanics attach to them, e.g. §13).

> **Good** — this spec fixes the shape of the lifecycle call: `initialize(std::filesystem::path const&, std::string_view)` returns `std::expected<void, SystemError>` (§7). **Bad** — this spec decides which systems implement it, or what `initialize()` means for a payment system: that is architecture and domain, and lives one layer up.

## 2. Language & Standards

Applies to every C++23 project (and realizes `system_architecture_spec.md` §3 when paired with it). The project targets C++23 and uses its features aggressively:

- `std::expected<T, E>` — every fallible operation returns expected. The error type `E` is always an `Error<Code>` struct (§6), never a bare enum.
- `std::optional<T>` — for nullable values where absence is not an error.
- `std::ranges` and `std::views` — pipeline-style data transformation.
- `std::format` — all formatting (logs, error messages, UI payloads).
- `std::span` — function parameters that take a contiguous view of memory (token arrays, byte buffers).
- `std::move_only_function` — for callbacks in the bus and dispatch layer.
- `std::flat_map` / `std::flat_set` — for small, frequently-iterated lookup tables (note: requires a C++23 standard library that implements `<flat_map>`, e.g. libstdc++ GCC 15+ or libc++ LLVM 19+; match the compiler/stdlib pin in D5 accordingly, or explicitly record the fallback in `project_understanding.md` if pinned to an older toolchain).
- Concepts — for compile-time interface contracts (e.g. a `Policy` concept).
- Coroutines (`co_await`) — used sparingly, only where async I/O genuinely benefits.

The project uses **traditional headers, not C++23 named modules, for all public APIs, with the `.h` extension everywhere**. Headers are simpler to consume, don't require module dependency scanning, and are interoperable with any C++23 compiler. Implementation files may use modules internally if it speeds up builds (D8); the public API surface is headers.

**Include guards.** `#pragma once` is permitted in ordinary headers. *(Conditional — when paired with `system_architecture_spec.md` and `user_types.h` generation, §8.5):* **every system `*_types.h` header listed in `WS_USER_TYPE_HEADERS` must use a named `#ifndef` include guard** (e.g. `WS_SYSTEMS_MODEL_TYPES_H`) and never `#pragma once`, because the build-generated `user_types.h` embeds those headers and must coexist with the original `*_types.h` files inside the same translation unit.

> **Good** — one extension, headers on the public surface. **Bad** — a module surface or a second extension convention:
> ```cpp
> #include <ws/eventbus/eventbus.h>    // Good: public API is a header, .h everywhere
> import ws.eventbus;                  // Bad: named module on the public API — forbidden
> #include <ws/EventBus.hpp>           // Bad: second extension — forbidden
> ```

## 3. Toolchain, Presets, Targets & Testing

Realizes `base_tech_spec.md` §3 & §13 (and `system_architecture_spec.md` §3.1 when paired with it). This spec mandates CMake and C++23. It deliberately does **not** mandate a specific compiler, preset layout, containerization strategy, unit-test framework, or automation scripts — those are project decisions with project-scale consequences: every brief, user-test checklist, CI job, and README references build and test commands, and if those commands are ad hoc, they drift apart until "how do I build this" has four different answers. The §14 questions must therefore be answered at planning time — **before the build system task executes in the scaffold phase** — and recorded in `project_understanding.md`; the answers become the project's **canonical command set**, used verbatim by humans, agents, CI, and docs. The decision points:

- **CMake presets (D1)** — does the project use `CMakePresets.json`? Which presets exist (e.g. `debug`, `release`, `asan`, `tsan`)? Presets are the single vocabulary for configure/build/test flags; no flag combination may live outside them.
- **Build directory layout (D2)** — where do preset builds live? The default answer is one directory per preset inside `build/` (e.g. `build/debug/`, `build/release/`), so "clean a preset" is always `rm -rf build/<preset>` and never collaterally deletes another preset's artifacts.
- **Task automation scripts (D3)** — are common tasks (clean, build a preset, run tests, format, lint) wrapped in scripts under `scripts/` at the project root? Every command that appears in a brief, a user-test checklist, or CI invokes the script, never the raw underlying command — one place to fix, fixed everywhere.
- **Workspace container / Docker (D4)** — does the project build inside the shared `ws-workspaces/cpp23` containerized workspace (cloned into `$WS_ROOT/ws-workspaces/cpp23/`, per `base_tech_spec.md` §3 & §8), a custom container, or natively? Check `gh repo list ws-workspaces` and `$WS_ROOT/ws-workspaces/` during planning before authoring any container files. Record the containerization choice — and, as part of the **stack-acceptance record** (`base_tech_spec.md` §2), the trade-offs considered (reproducible toolchain, isolated GPU runtime, onboarding vs. maintenance cost) — in `project_understanding.md`. Native ("none") is a valid answer when host toolchains are sufficient.
- **Compiler (D5)** — which compiler and exact minimum version is the project pinned to (GCC or Clang)? Is a second compiler used as a CI cross-check? Which standard library (`libstdc++` / `libc++`)? Ensure the minimum version supports the mandated C++23 library features (§2). Record the pin and change it deliberately, not accidentally.
- **README surface (D6)** — does `README.md` present the canonical command set (build, test, run) to its readers? The README is one of the surfaces the canonical set is used verbatim in; it never invents its own invocations.
- **Unit-test framework & CTest policy (D10)** — which C++ unit-test framework is used (e.g. Catch2, GoogleTest, doctest), what is the default CTest timeout, and which sanitizer presets run in CI?

Good — one canonical command set everywhere:

```text
README, task briefs, user-test checklists, and CI all say:
  scripts/build.sh debug      # or: cmake --preset debug && cmake --build --preset debug
  scripts/test.sh debug       # or: ctest --preset debug --output-on-failure
```

Bad — every surface invents its own invocation:

```text
README:       cmake -B build -DCMAKE_BUILD_TYPE=Debug
CI:           cmake --build build -j8            # different flags, same dir
a task brief: cmake -S . -B out -DCMAKE_CXX_FLAGS=-O0 -g
# Three builds, three flag sets, no one can reproduce anyone else's binary.
```

### 3.1 CMake target & link conventions

Every C++23/CMake project follows modern target-based CMake:

- **Explicit visibility everywhere.** All `target_include_directories`, `target_link_libraries`, `target_compile_features`, and `target_compile_options` calls specify `PUBLIC`, `PRIVATE`, or `INTERFACE`. Directory-global `include_directories()`, `link_libraries()`, and `add_compile_options()` are forbidden because they break include-path isolation and leak flags into third-party targets.
- **Minimal `PUBLIC` surface.** `PUBLIC` exposes only headers and targets required to compile against a target's public headers. Implementation-only dependencies and `src/details/` include paths are strictly `PRIVATE`.
- **Target types and names.** Base libs build as `STATIC` (or `INTERFACE` when header-only) and always expose the canonical target name `ws-<name>` (§4). A base lib may additionally define an `ALIAS` target (e.g. `ws::<name>`), but `ws-<name>` is always present so consumption stays uniform across repos.
- **Scoped compiler warnings.** The warning policy (D9, default `-Wall -Wextra -Werror`) is attached `PRIVATE` to project targets (e.g. via a project-internal `INTERFACE` options target) so third-party libraries consumed from `$WS_ROOT/ws-libs/` are never broken by project warning flags.

### 3.2 CTest integration & time-bounded tests

Realizes `base_tech_spec.md` §13 (minimum task tests, CI execution, and time as a test dimension):

- **CTest as the single test runner.** The root `CMakeLists.txt` enables CTest (`include(CTest)` / `enable_testing()`), and every preset that builds tests defines a matching `testPreset` in `CMakePresets.json` (D1) so tests always run via `ctest --preset <preset> --output-on-failure` (wrapped by `scripts/test.sh <preset>` under D3).
- **Mandatory timeouts.** Every CTest test target carries a finite timeout — a project-wide default timeout configured in `CMakePresets.json` (`testPresets`) or CMake (D10), plus tighter explicit `set_tests_properties(<test> PROPERTIES TIMEOUT <seconds>)` on tests that exercise queues, drains, async executors, or IPC/network so a hung test always fails loudly rather than stalling CI.
- **Timing & resource budgets.** Where `testing_spec.md` declares latency or resource budgets with headroom (`base_tech_spec.md` §13), they are realized as dedicated CTest targets (or labeled CTest suites, e.g. `-L budget`) asserting the declared thresholds.
- **Test-framework isolation.** The unit-test framework selected in D10 is declared in `deps.json`, hydrated into `$WS_ROOT/ws-libs/` (§10), and linked `PRIVATE` to test executables only — never to production library or application targets.

## 4. Naming & Namespace

The namespace root is `ws` (workspace). All code lives under `ws::` — e.g. `ws::core::bus`, and when paired with `system_architecture_spec.md`, `ws::systems::model` and `ws::App`. The name `ws` was chosen because the universal base libs are meant to be reusable in any C++23 project, so the namespace must not be tied to a specific project name. If a different root is preferred (`workspace`, `root`, `project`), it is a global find-and-replace.

Realizes `base_tech_spec.md` §8 (language-suffixed base lib naming) and `system_architecture_spec.md` §14.3 and §16.7 (lib naming, uniform consumption) in C++23.

**Repository name vs. C++ consumer surface.** Per `base_tech_spec.md` §8, any newly created C++23 base lib whose capability can exist in other languages carries the `-cpp23` language token in its GitHub repository name (`ws-base-libs/ws-<name>-cpp23`). Legacy un-suffixed C++23 repositories already in `ws-base-libs` (such as `ws-error`, `ws-eventbus`, `ws-config`) keep their existing repo names and are reused or extended rather than duplicated. Regardless of whether the repository carries `-cpp23`, the C++ consumer surface stays uniform and language-clean: CMake target `ws-<name>`, public header `<ws/<name>/<name>.h>`, namespace `ws::core::<name>`.

**Universal C++23 naming (every C++23 project):**

| Artefact | Name | Example |
|---|---|---|
| Namespace root | `ws::` | `ws::Error`, `ws::core::bus` |
| Base lib namespace | `ws::core::<name>` | `ws::core::bus`, `ws::core::error` |
| Base lib repo | `ws-<name>-cpp23` (new multi-language-capable libs); legacy un-suffixed `ws-<name>` preserved | `ws-logger-cpp23`, `ws-error`, `ws-eventbus`, `ws-config` |
| CMake target | `ws-<name>` (uniform across suffixed and legacy repos) | `ws-logger`, `ws-eventbus`, `ws-error` |
| Base lib public header | `<name>.h` under `include/ws/<name>/` | `<ws/eventbus/eventbus.h>`, `<ws/error/error.h>` |
| Error code enum | `<Name>ErrorCode` | `BusErrorCode`, `ConfigErrorCode`, `ModelErrorCode` |
| Error alias | `<Name>Error = Error<<Name>ErrorCode>` | `BusError`, `ConfigError`, `ModelError` |
| Base lib internal headers | `src/details/` | `src/details/` |

**Conditional naming *(applies when paired with `system_architecture_spec.md`)*:**

| Artefact | Name | Example |
|---|---|---|
| System namespace | `ws::systems::<name>` | `ws::systems::model` |
| Interface header | `isystem.h` | `include/system/isystem.h` |
| System shared types | `<name>_types.h` (named `#ifndef` guard required if exported via `user_types.h`, §2 & §8.5) | `<systems/model/model_types.h>` |
| System behavior | `<name>_system.h` | `<systems/model/model_system.h>` |
| System internal headers | `src/details/systems/<name>/` | `src/details/systems/model/` |

> **Good** — project-independent root, conventional names. **Bad** — project-pinned root, ad-hoc spellings:
> ```cpp
> namespace ws::systems::model { class ModelSystem; }   // Good: reusable root
> #include <systems/model/model_types.h>                // Good: conventional names
> namespace acme::systems::model { class ModelSystem; } // Bad: breaks the find-and-replace escape hatch
> #include <systems/Model/ModelTypes.hpp>               // Bad: wrong case, wrong extension
> ```

## 5. Include Mechanics

Realizes `base_tech_spec.md` §3 & §6 (and `system_architecture_spec.md` §4 when paired with it). Two rules apply to **every C++23 project**: (1) base libs and third-party libraries are consumed from `$WS_ROOT/ws-libs/` via target-isolated `PUBLIC` include directories (never copied into the project source tree), and (2) internal implementation headers live in `src/details/` as `PRIVATE` include directories (§5.3).

*(Conditional — when paired with `system_architecture_spec.md`):* the project additionally enforces a physical two-way split at the top of the authored include tree (`include/user/` vs. `include/system/`, §5.1–§5.2, §5.4) via CMake include-path scoping plus a generated header (§8). That split makes the user contract unambiguous — `app/main.cpp` literally cannot include anything outside its three allowed roots: `include/user/`, the generated `user_types.h` directory, and the `ws-error` base lib's isolated `include/` directory (§6, §8.6). Non-system-architecture C++23 projects use a standard authored `include/` root for their own public headers while keeping the `$WS_ROOT/ws-libs/` and `src/details/` rules unchanged.

### 5.1 The two authored include roots *(when paired with `system_architecture_spec.md`)*

```text
include/
├── user/                           ★ USER CONTRACT — only main.cpp (and app_api.cpp) uses this
│   └── user_api.h                  ★ The only authored header main.cpp may include
│
└── system/                         ★ INTERNAL — used by systems + app impl
    ├── isystem.h                   — base ISystem interface
    └── systems/                    — system public headers
        ├── model/
        │   ├── model_types.h       — shared types (other systems may include)
        │   └── model_system.h      — behavioral interface (only app impl includes)
        ├── cache/
        │   ├── cache_types.h
        │   └── cache_system.h
        └── ...
```

**Physical location of base libs (`$WS_ROOT/ws-libs/` — universal).** The `ws/` root is never authored under `include/`, and dependencies are never copied into the project's source tree (`base_tech_spec.md` §3 & §8). Base libs — ours and third-party alike — are declared in `deps.json` and materialized into `$WS_ROOT/ws-libs/` by `$WS_ROOT/ws-tools/sync` (§10). Each library exposes its own `include/` directory via its CMake target's `PUBLIC` include path, so consumers include `<ws/<name>/...>` identically to any third-party lib. Because each base lib has its own separate `include/` directory, linking `ws-error` onto the `app` target exposes **only** `<ws/error/...>` and never leaks `<ws/eventbus/...>` or any other base lib. A base lib under development in a standalone workshop clone (§11) is never on the project's include path — it is built and tested standalone in its own tree. Because every fetched repo preserves the identical internal layout, no consumer `#include` statement ever changes across version bumps.

### 5.2 Include rules *(when paired with `system_architecture_spec.md`)*

Each include tree is its own root — no shared parent directory is ever on the path, so an include spelling carries no tree prefix: `include/user/` yields `<user_api.h>`, `include/system/` yields `<isystem.h>` and `<systems/<name>/...>`, and each consumed base lib's `include/` under `$WS_ROOT/ws-libs/` yields `<ws/<name>/...>`. A spelling like `<user/...>` or `<system/...>` never appears in an include statement — those would require a shared root, which would put every tree on every target's path and make the split unenforceable.

| Code location | May include from `include/user/` + generated `user_types.h` + `<ws/error/error.h>` | May include from `include/system/` and other `ws/` libs |
|---|---|---|
| `app/main.cpp` (user app) | YES (these three roots only — §8.6) | NO — enforced by CMake (§8.6) |
| `src/app/app_api.cpp` (app impl) | YES (it implements `user_api.h`) | YES |
| `src/systems/<name>/*.cpp` (system impl) | NO (except `<ws/error/error.h>` via base libs) | YES — base libs + other systems' `*_types.h` only |
| Standalone base-lib workshop repo (`src/*.cpp`, §11) | NO (except `<ws/error/error.h>` if composed) | NO — only its own `include/` and composed base libs' `ws/` headers |

Good — `main.cpp` includes only the user contract:

```cpp
// app/main.cpp
#include <user_api.h>
int main() { ws::App app; app.start("config/app.config.json"); }
```

Bad — `main.cpp` reaches into system or bus internals:

```cpp
// app/main.cpp
#include <user_api.h>
#include <systems/model/model_system.h>   // forbidden by include-path scoping
#include <ws/eventbus/eventbus.h>         // forbidden by include-path scoping
```

### 5.3 Internal headers *(universal)*

For every library (universal base lib, project component lib, or system lib), internal headers live under `src/details/`. Public headers live in the target's `PUBLIC` include root (`include/ws/<name>/` for base libs; `include/system/systems/<name>/` for systems under `system_architecture_spec.md`), and those public paths are the only headers consumers may include.

Internal headers are never included from outside their owning library's `src/` directory, and the build system enforces this via per-target `PRIVATE` include-path scoping (§3.1):

- A base lib target adds its own `src/details/` as `PRIVATE`.
- Under `system_architecture_spec.md`, each system target `<name>` adds **only `src/details/systems/<name>/`** as `PRIVATE` — **never** the shared `src/details/` parent directory — so one system cannot reach into another system's internal headers.

Good — consumer reaches for the public header:

```cpp
#include <ws/eventbus/eventbus.h>             // public
ws::core::bus::Bus bus;
bus.subscribe<Event>(handler);
```

Bad — consumer reaches into the implementation:

```cpp
#include <ws/eventbus/eventbus_impl.h>        // private — lives in src/details/, not in include path
#include <ws/eventbus/topic_manager.h>        // private — lives in src/details/, not in include path
bus.topic_manager_->dispatch_internal(...);   // tightly coupled to impl details
```

### 5.4 Why two authored roots instead of three *(when paired with `system_architecture_spec.md`)*

The project effectively has three include roots, but only two are authored in the project repository. `include/user/` and `include/system/` are authored here; each base lib's `ws/` headers are supplied via CMake target include directories pointing into `$WS_ROOT/ws-libs/` (§10). The two authored roots were chosen because:

- It encodes the only contract that matters: user code may only see `include/user/` (+ generated `user_types.h` + `ws-error`); everything else is internal.
- Base libs and systems are both "internal" — both are consumed by `src/app/app_api.cpp` and by system implementations. Consuming base libs from `$WS_ROOT/ws-libs/` via CMake targets makes them physically indistinguishable from third-party libraries: a header path (`<ws/<name>/...>`) and a CMake target, nothing more.
- Keeping each base lib's `include/` isolated per target makes the `ws-error` exception (§8.6) safe: exposing `ws-error` to the `app` target cannot expose any other `ws-*` lib.

## 6. Error Values in C++23

Realizes `base_tech_spec.md` §4 (errors are values) (and `system_architecture_spec.md` §2.7 when paired with it). Fallible operations return `std::expected<T, E>`; nullable values use `std::optional<T>`; exceptions are reserved for truly exceptional, unrecoverable situations and never cross system boundaries. Errors are strongly typed **structs**, not bare enums — each error type carries an enum code plus an optional message and source that pinpoint exactly where the failure occurred:

```cpp
template<typename Code>
struct Error {
    Code                              code;       // strongly-typed enum (e.g. ModelErrorCode::FileNotFound)
    std::optional<std::string>        message;    // pinpoints where/why
    std::optional<std::string>        source;     // file:line or system::method
};

// Concrete error types
using AppError     = Error<AppErrorCode>;        // app contract (§8)
using SystemError  = Error<SystemErrorCode>;     // universal lifecycle errors (§7)
using BusError     = Error<BusErrorCode>;
using ConfigError  = Error<ConfigErrorCode>;     // owned by ws-config — aliased internally, never redefined
// Domain error types (ModelError, CacheError, PaymentError, AuthError, ...)
// are defined per system in <name>_types.h — see below.
```

The `message` and `source` fields exist precisely so that a single error code — which may be produced from several call sites — can always be traced to its origin. The C++ Good/Bad pairs for this rule (pinpointing context vs bare enums; values vs exceptions) are collected in §15.4.

**Where `Error<Code>` lives.** The template is not authored per project: it is the **`ws-error` base library** (`<ws/error/error.h>`, defining `ws::core::error::Error` and re-exporting `namespace ws { using core::error::Error; }` so unqualified `Error<...>` resolves cleanly inside `ws::` and `ws::systems::`). It is one type shared by base libs, systems, and the app contract. It is the first lib bootstrapped (or reused from `ws-base-libs/ws-error`, per `base_tech_spec.md` §8), and it is the single deliberate base-lib include permitted inside user-exported `*_types.h` headers (§8.5), because the error alias (`using ModelError = Error<ModelErrorCode>;`) belongs in the same header as its code enum.

**Code enums and aliases live in one place.** Applies across every C++23 project (and realizes `system_architecture_spec.md` §6.3 and §11.3 when paired with it). Each system's error code enum (`ModelErrorCode`, `PaymentErrorCode`, `AuthErrorCode`, …) is defined in that system's `<name>_types.h`, together with its `Error<>` alias (`using ModelError = Error<ModelErrorCode>;`) — one header, one include, never split across headers. Library error enums belong to their base lib: `ConfigErrorCode` lives in `ws-config` (`<ws/config/config_error.h>`); a system's `config_types.h` may alias it, never redefine it. **Include-isolation rule:** because `config_types.h` (or any other `*_types.h` that aliases a base-lib error enum outside `ws-error`) includes a base-lib header beyond `<ws/error/error.h>`, it is **internal-only** and must **never** be listed in `WS_USER_TYPE_HEADERS` (§8.5, §8.6). Startup configuration failures reach user code through `AppError` (`AppErrorCode::ConfigNotFound`, `AppErrorCode::ConfigInvalid`, §8.1), so `app/main.cpp` never needs `ws-config` on its include path. The error types are strongly typed structs over those enums, not `int` or `std::string`. The full catalog — every code, its meaning, its typical recovery — is maintained in `project_understanding.md`; when adding an error code, update both places in the same change.

## 7. System Contract in C++23

*(Applies when paired with `system_architecture_spec.md`.)* Realizes `base_tech_spec.md` §6 and `system_architecture_spec.md` §6. Every system implements the same contract at `include/system/isystem.h`:

```cpp
// include/system/isystem.h
#pragma once
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <ws/error/error.h>                    // Error<Code> (§6) — ws-error base lib

namespace ws::systems {

// Universal lifecycle errors. Domain error codes (ModelErrorCode,
// PaymentErrorCode, AuthErrorCode, ...) are per-system and defined
// in each system's <name>_types.h (§6). A config failure inside
// initialize() surfaces as InitFailed with the detail in message/source.
enum class SystemErrorCode { InitFailed, StartFailed, StopFailed, InvalidState };
using SystemError = Error<SystemErrorCode>;

enum class Health { Healthy, Degraded, Stopped, Failed };

struct HealthStatus {
    Health                       state;
    std::optional<std::string>   detail;   // e.g. "queue overflow: dropping oldest since 12:04"
};

class ISystem {
public:
    virtual ~ISystem() = default;

    // The system reads, validates, and applies defaults to its own config
    // file, and applies the whitelisted fields of its user-override section
    // (system_architecture_spec.md §8). The app knows only paths and opaque
    // JSON sections — never the fields. User overrides arrive through
    // initialize(), never as a pre-start bus command: startup is synchronous.
    virtual auto initialize(std::filesystem::path const& config_path,
                            std::string_view user_overrides_json)
        -> std::expected<void, SystemError> = 0;
    virtual auto start() -> std::expected<void, SystemError> = 0;
    virtual auto stop()  -> std::expected<void, SystemError> = 0;

    // Identity
    virtual auto name()    const -> std::string_view = 0;
    virtual auto version() const -> std::string_view = 0;

    // Health (used by tests, startup/shutdown diagnostics, or by the system
    // itself when publishing health events; the app never polls systems
    // directly after startup — §8.2).
    virtual auto health() const -> HealthStatus = 0;
};

} // namespace ws::systems
```

**System internal structure** (realizes `system_architecture_spec.md` §6.1). Every system follows the same layout:

```text
System (e.g. Model System, or Payment System, or Auth System)
├── Public API        → include/system/systems/<name>/<name>_system.h
│   ├── Types (shared) → include/system/systems/<name>/<name>_types.h
│   └── Interface      → include/system/systems/<name>/<name>_system.h
├── Internal Headers  → src/details/systems/<name>/
│   ├── <domain>_manager.h     (wraps whatever third-party deps this system owns)
│   ├── <domain>_registry.h
│   └── <helper>.h
├── Implementation    → src/systems/<name>/<name>_system.cpp
└── Config Schema     → config/systems/<name>.json
```

**System communication** (realizes `system_architecture_spec.md` §6.2). A system subscribes to commands and events it cares about, emits events when state changes or work completes, and never calls another system — in C++23 that surface is `bus_->subscribe<ProcessPayment>(...)` and `bus_->publish(PaymentCompleted{...})` on the `ws::core::bus` handle every system receives at construction. The C++ Good/Bad pair is collected in §15.3.

**Error catalog placement** (realizes `system_architecture_spec.md` §6.3). The code enum and its `Error<>` alias live in the system's `<name>_types.h` — exactly one header, per §6; library error enums (`ConfigErrorCode`) are aliased from their base lib, never redefined, and any `*_types.h` that includes a base lib beyond `<ws/error/error.h>` stays internal-only (§6, §8.5).

**Testing** (realizes `base_tech_spec.md` §13 and `system_architecture_spec.md` §6.4). The standalone-testability rule is language-neutral and is not restated here; its only C++23 consequence is mechanical: a system's unit tests link the system's own target plus base libs against an in-process bus — never another system's implementation — and run via CTest with bounded timeouts (§3.2).

## 8. App Layer in C++23

*(Applies when paired with `system_architecture_spec.md`.)* Realizes `base_tech_spec.md` §6 and `system_architecture_spec.md` §7. The app layer has four artifacts, each with a clear role.

### 8.1 `include/user/user_api.h` — the public contract

The only authored header that user-facing code may include. It declares `ws::App` with a minimal high-level interface and includes the generated `user_types.h` (§8.5), which assembles the user-facing type headers from systems so user code can refer to types like `ModelHandle`, `CacheStats` without any system header being on its include path.

```cpp
// include/user/user_api.h
#pragma once
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include <ws/error/error.h>   // Error<Code> (§6) — ws-error is on the user target's path (§8.6)

// User-facing system types, assembled from the listed *_types.h headers
// at build time (§8.5). main.cpp never sees include/system/.
#include <user_types.h>

namespace ws {

enum class AppErrorCode {
    ConfigNotFound, ConfigInvalid, SystemInitFailed,
    AlreadyRunning, NotRunning,
};
using AppError = Error<AppErrorCode>;   // same struct as every other layer (§6)

struct AppStatus {
    bool                        running;
    std::size_t                 healthy_systems;
    std::size_t                 degraded_systems;
    std::optional<std::string>  degraded_detail;   // first degraded system's detail, if any
};

class App {
public:
    App();
    ~App();

    App(App const&)            = delete;
    App& operator=(App const&) = delete;
    App(App&&)                 noexcept;
    App& operator=(App&&)      noexcept;

    // One-shot lifecycle
    auto start(std::filesystem::path const& config_path) -> std::expected<void, AppError>;
    auto stop()                                          -> std::expected<void, AppError>;

    // Status
    auto status() const -> AppStatus;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ws
```

Project-specific status detail (e.g. which model is active) is surfaced through events observed by the app implementation and mapped into `degraded_detail`-style generic fields, or defined as project-specific extensions in `project_understanding.md`. `AppStatus` stays domain-free.

### 8.2 `src/app/app_api.cpp` — the implementation (hidden from user)

Implements `ws::App`. This file is not in any public include path; it is compiled into the final executable (via the `app_api` library target) but its source is invisible to user code. It does the wiring once at startup, then orchestrates only through the bus.

```cpp
// src/app/app_api.cpp (internal, NOT in public include)
#include <user_api.h>

#include <ws/eventbus/eventbus.h>
#include <systems/config/config_system.h>
#include <systems/model/model_system.h>
#include <systems/cache/cache_system.h>
// ... other system headers as they are added

namespace ws {

class App::Impl {
public:
    std::unique_ptr<core::bus::Bus>                bus;
    std::unique_ptr<systems::config::ConfigSystem> config_system;
    std::unique_ptr<systems::model::ModelSystem>   model_system;
    std::unique_ptr<systems::cache::CacheSystem>   cache_system;
    // ... other systems
    bool running = false;
};

App::App()  : impl_(std::make_unique<Impl>()) {}
App::~App() = default;
App::App(App&&) noexcept = default;
App& App::operator=(App&&) noexcept = default;

auto App::start(std::filesystem::path const& config_path) -> std::expected<void, AppError> {
    // 1. Load top-level config (config/app.config.json) — via config system
    // 2. Create bus (in-proc impl by default; transport selected per-system from config)
    // 3. Create all systems declared in config
    // 4. Wire systems to bus (each system's constructor takes bus ref)
    // 5. Initialize each system with its own config PATH plus that system's
    //    section of user.config.json (extracted by the config system and
    //    passed as opaque JSON text) — the system reads, validates against
    //    its own schema, and applies defaults + whitelisted overrides
    //    (system_architecture_spec.md §8.3).
    //    Startup is synchronous: any rejection aborts startup here.
    // 6. Start all systems
    // 7. Send initial commands via bus (e.g. LoadModel for default model)
    // FROM HERE: app observes and orchestrates ONLY via the bus.
    //            No direct system->method() calls (the lifecycle is the
    //            only exception — base_tech_spec.md §4).
    impl_->running = true;
    return {};
}

auto App::stop() -> std::expected<void, AppError> {
    // 1. Let the message loop drain (lifecycle calls run after it drains)
    // 2. Call system->stop() directly on each system, in reverse
    //    initialization order — the lifecycle exception (base_tech_spec.md §4).
    //    There is no StopSystem command: shutdown is not bus-mediated.
    // 3. Destroy systems in reverse initialization order
    impl_->running = false;
    return {};
}

auto App::status() const -> AppStatus {
    // Subscribes to health/monitoring events on the bus and aggregates them.
    // Returns a high-level summary — never reaches into systems.
    return AppStatus{
        .running          = impl_->running,
        .healthy_systems  = 0,
        .degraded_systems = 0,
        .degraded_detail  = {},
    };
}

} // namespace ws
```

### 8.3 `app/main.cpp` — the user-written entry point

Lives at the top-level `app/` directory (not under `src/`). This is the user's file — they own it. It includes only `user_api.h` and does nothing but create the `App` and call `start()`.

```cpp
// app/main.cpp
#include <user_api.h>
#include <iostream>

int main(int argc, char* argv[]) {
    ws::App app;

    auto config_path = (argc > 1) ? argv[1] : "config/app.config.json";

    if (auto result = app.start(config_path); !result) {
        std::cerr << "Failed to start: " << result.error().message.value_or("(no detail)") << "\n";
        return 1;
    }

    std::cout << "Server running. Press Enter to stop.\n";
    std::cin.get();

    app.stop();
    return 0;
}
```

That is the entire user-facing application. Everything else is internal.

### 8.4 Why this split

| Artifact | Owned by | Includes | Purpose |
|---|---|---|---|
| `include/user/user_api.h` | The architecture (the contract) | stdlib + `<ws/error/error.h>` + generated `user_types.h` | Declares the user-facing API. Stable across refactors. |
| `<build>/generated/.../user_types.h` | The build (from user-facing systems' `*_types.h` listed in `WS_USER_TYPE_HEADERS`) | stdlib + `<ws/error/error.h>` only (enforced) | Re-exports user-facing system types to user code without exposing `include/system/` or internal base libs. |
| `src/app/app_api.cpp` | The architecture team (internal) | `user_api.h` + system behavioral headers + base lib headers | Implements the API. Refactors freely without affecting user code. |
| `app/main.cpp` | The user | only `user_api.h` | The user's entry point. Adding a system never requires changing it. |

Good — adding a new system is contained:

- If the system exports user-facing types, add its `*_types.h` (obeying §8.5's 3-root rule) to `WS_USER_TYPE_HEADERS` in `cmake/generate_user_types.cmake` (§8.5).
- Add the system's wiring to `src/app/app_api.cpp`.
- `app/main.cpp` does not change.

Bad — adding a system requires editing user code:

```cpp
// app/main.cpp — user shouldn't have to touch this when a system is added
auto agent_system = std::make_unique<AgentSystem>(bus);
app.add_system("agents", std::move(agent_system));
// This couples user code to the existence of a specific system.
```

### 8.5 Generating `user_types.h`

Realizes `base_tech_spec.md` §6 (generated artifacts are build-owned: regenerated when their sources change, dependency-wired so nothing compiles against a missing artifact, coexisting safely with their sources). `user_api.h` must re-export user-facing system types without exposing `include/system/` or internal base libraries to user code. This is solved with a build-time generated header: a CMake list names the user-facing type headers; a custom command assembles them into `<build>/generated/include/user/user_types.h`, which is added to the app executable target alongside `include/user/` and `ws-error`. The header is regenerated whenever any listed type header, the list itself, or the assembly script changes.

```cmake
# cmake/generate_user_types.cmake
# Single source of truth: list only user-facing *_types.h headers that strictly
# obey the 3-root rule (stdlib + <ws/error/error.h> only).
# Internal-only type headers that include other base libs (e.g. config_types.h
# aliasing <ws/config/config_error.h>, §6) stay out of this list; startup config
# failures surface to user code via AppError (§8.1).
set(WS_USER_TYPE_HEADERS
    ${CMAKE_SOURCE_DIR}/include/system/systems/model/model_types.h
    ${CMAKE_SOURCE_DIR}/include/system/systems/cache/cache_types.h
)

set(WS_USER_TYPES_OUT ${CMAKE_BINARY_DIR}/generated/include/user/user_types.h)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/generated/include/user)

add_custom_command(
    OUTPUT ${WS_USER_TYPES_OUT}
    COMMAND ${CMAKE_COMMAND}
        -DOUT=${WS_USER_TYPES_OUT}
        "-DHEADERS=${WS_USER_TYPE_HEADERS}"   # MUST be quoted so VERBATIM passes one semicolon-separated arg
        -P ${CMAKE_SOURCE_DIR}/cmake/assemble_user_types.cmake
    DEPENDS
        ${WS_USER_TYPE_HEADERS}
        ${CMAKE_SOURCE_DIR}/cmake/assemble_user_types.cmake
        ${CMAKE_SOURCE_DIR}/cmake/generate_user_types.cmake
    COMMENT "Generating user_types.h"
    VERBATIM
)

# Nothing may compile against the generated header before it exists:
# an explicit target makes that dependency real, and EVERY target that
# includes user_api.h (both app_api and app) declares it.
add_custom_target(user_types DEPENDS ${WS_USER_TYPES_OUT})
add_dependencies(app_api user_types)
add_dependencies(app user_types)

# app_api gains include/user/ + the generated dir + ws-error as PUBLIC (or via a
# user_api INTERFACE target) and include/system/ + all other libs as PRIVATE;
# the app executable therefore receives only include/user/, the generated dir,
# and ws-error's include dir — nothing else.
```

The assembly script (`cmake/assemble_user_types.cmake`) concatenates the listed headers and emits a banner ("generated — do not edit; source: cmake/generate_user_types.cmake"). Each header's **named `#ifndef` guard is preserved** — never `#pragma once`, never guard-stripping: the generated copy must be able to coexist with the original header in one translation unit (specifically `app_api.cpp`), and stripped guards turn that into a redefinition wall. The generation step fails loudly on any listed header that lacks a named guard or includes a forbidden header.

Rules for every `*_types.h` header listed in `WS_USER_TYPE_HEADERS` (the generation step fails loudly when violated):

- Strictly self-contained under the 3-root rule (§8.6): include only the C++ standard library and `<ws/error/error.h>` (§6's single base-lib exception, so the error alias lives alongside its code enum). Never include another system's header; never include any other base lib header (such as `<ws/config/config_error.h>`). Any `*_types.h` that needs another base lib's headers is internal-only and must not be added to `WS_USER_TYPE_HEADERS`.
- Named `#ifndef` include guard (never `#pragma once`).
- Types and `constexpr` helpers only — no functions with linkage, no static state.
- If the owning system targets Stage 3+, payload types must satisfy §9.

### 8.6 Enforcement

Realizes `base_tech_spec.md` §6 (the split is enforced by construction) and `system_architecture_spec.md` §7.5. The app executable target's include path contains exactly **three roots**: `include/user/`, `<build>/generated/include/user/` (the generated types root), and the `ws-error` base lib's own `include/` directory under `$WS_ROOT/ws-libs/`. Because each base lib lives in its own isolated directory, exposing `ws-error`'s `include/` exposes **only** `<ws/error/...>` and never leaks `ws-eventbus`, `ws-config`, or any other base lib. That same 3-root isolation is why `WS_USER_TYPE_HEADERS` accepts only headers depending strictly on the stdlib and `<ws/error/error.h>` (§6, §8.5); internal type headers such as `config_types.h` remain internal to `include/system/`. The app target never sees `include/system/`. The `app_api` library target (where `app_api.cpp` is compiled) has `PRIVATE` access to `include/system/` and all other base-lib/system include dirs. Any attempt to `#include <systems/model/model_system.h>` or `#include <ws/eventbus/eventbus.h>` from `app/main.cpp` fails at compile time with a clear "header not found" error — the header is simply not on the path.

**Fallback (no codegen — explicit deviation from `base_tech_spec.md` §6).** A small project may opt out of code generation (D7) by having `user_api.h` include the user-facing `*_types.h` headers directly and exposing `include/system/` as a `PUBLIC` include dir of `app_api`. Because `base_tech_spec.md` §6 mandates that the user/internal split is *enforced by construction, not convention*, choosing this fallback is a **deliberate, opt-in deviation** (`base_tech_spec.md` Intro): it must be explicitly recorded with its rationale in `project_understanding.md`, acknowledging that the "`main.cpp` cannot include system headers" guarantee degrades from a compile-time error to convention. The generated-header approach is the default.

## 9. Wire Types & Serialization in C++23

*(Applies when paired with `system_architecture_spec.md`.)* Realizes `base_tech_spec.md` §5 (serialization by stage) and `system_architecture_spec.md` §5.8. Whether a system's payloads must be serializable is determined by its target deployment stage, declared at planning time and recorded in `project_understanding.md`:

- **Target Stage 1–2 (in-process): no constraint.** Payloads may use `std::string_view`, `std::span`, and other non-owning views freely.
- **Target Stage 3+ (IPC/network): every event and command payload that system sends or receives must be serializable.** Value semantics only — no pointers, no references, no non-owning views (`string_view`, `span`) in payload fields. Registered with the transport library's schema registry so the bus segment can encode/decode.
- The universal header fields (`type`, `source`, `timestamp`, `correlation_id` — plus `target` and `expects_response` for commands) are always serializable, in every system, regardless of stage.
- **Promotion triggers an audit.** Moving a Stage-1 system to Stage 3+ requires a payload audit before the transport switch. This cost is the trade-off for keeping Stage-1 systems simple — accept it knowingly.

The `type` field carries a **static-storage rule**: it must point to static storage (a string literal or interned name) — the bus never copies or owns it. It applies to event and command `type` fields alike (see the tables below).

**Event structure (C++23):**

| Field | Type | Notes |
|---|---|---|
| type | `std::string_view` | e.g. `"model.loaded"` or `"order.created"`. Must point to static storage (string literal or interned name) — the bus never copies or owns it |
| source | `std::string` | system name |
| timestamp | `std::chrono::system_clock::time_point` | UTC wall-clock time when the event was emitted (serializable across processes and hosts) |
| payload | typed struct | event-specific data (serialization rules above) |
| correlation_id | `std::optional<std::string>` | matches a command's correlation id |

**Command structure (C++23):**

| Field | Type | Notes |
|---|---|---|
| type | `std::string_view` | e.g. `"LoadModel"` or `"ProcessPayment"`. Same static-storage rule as events |
| source | `std::string` | system or app name |
| target | `std::optional<std::string>` | addressing: the name of the system that must handle this command. Absent ⇒ the type's single registered handler |
| timestamp | `std::chrono::system_clock::time_point` | UTC wall-clock time when the command was sent (serializable across processes and hosts) |
| payload | typed struct | command-specific data (serialization rules above) |
| correlation_id | `std::string` | for response tracking |
| expects_response | `bool` | if true, handler emits an event with matching correlation id |

> **Good** — Stage-4 system's payload is wire-ready:
> ```cpp
> struct InferenceCompleted {
>     std::string request_id;                      // owning
>     std::string text;                            // owning
>     std::optional<std::string> correlation_id;
> };
> ```
>
> **Bad** — Stage-4 system's payload holds a view into memory that dies with the process:
> ```cpp
> struct InferenceCompleted {
>     std::string_view text;       // points into the model's KV cache — meaningless over a wire
>     std::span<Token const> tokens;
> };
> ```

## 10. Dependency Manifest — `deps.json` & CMake

Realizes `base_tech_spec.md` §3 & §8 (one authoritative manifest per dependency; `$WS_ROOT/ws-libs/` hydrated by `$WS_ROOT/ws-tools/sync`; dependencies are never copied into a project's source tree; anything not in its authoritative manifest does not exist) and `system_architecture_spec.md` §13. For C++23 (an unmanaged/source-linked ecosystem), `deps.json` at the project root is the sole authoritative manifest declaring every third-party dependency and consumed `ws-*` base lib with pinned refs. `$WS_ROOT/ws-tools/sync` materializes those pinned checkouts into `$WS_ROOT/ws-libs/`; CMake reads `deps.json` at configure time to wire their targets; coding agents read `deps.json` before adding any dependency. This file is build-time only — it has no runtime counterpart and no relationship to the `config/` runtime hierarchy.

### 10.1 The schema — owned by the architecture spec

The manifest's schema and discipline are defined in `system_architecture_spec.md` §13.1 and `base_tech_spec.md` §8: the file shape, the field reference, strict-JSON validation against `schemas/deps.schema.json`, the workshop rule (only consumed, published libraries are listed), the pin policy, and — in multi-language projects — root `deps.json`'s role as the project-level hydration index referencing native manifests (e.g. `go.mod`, `package.json`) without duplicating their pins. None of that contract is repeated here. This section owns only what C++23/CMake adds: how CMake resolves synced entries (§10.2) and how agents act on the manifest in CMake terms (§10.3).

### 10.2 How CMake uses it

`cmake/Dependencies.cmake` reads `deps.json` at configure time and resolves `$WS_ROOT` (via `-DWS_ROOT=<path>` cache variable, defaulting to `$ENV{WS_ROOT}` and falling back to `$HOME/ws`):

- **Synced source/git entries (`ws-*` base libs and third-party source libs)** — materialized into `$WS_ROOT/ws-libs/` by `$WS_ROOT/ws-tools/sync` at their pinned refs. CMake verifies the synced checkout exists at the expected path under `$WS_ROOT/ws-libs/` (failing loudly with an actionable "run `$WS_ROOT/ws-tools/sync`" error if missing) and registers it via `add_subdirectory(<ws-libs-path> ${CMAKE_BINARY_DIR}/_deps/<name>)` — passing an explicit binary directory inside `${CMAKE_BINARY_DIR}` because the source lives outside `${CMAKE_SOURCE_DIR}`. In clean CI environments where `$WS_ROOT/ws-libs/` is not pre-populated, CI either runs `$WS_ROOT/ws-tools/sync` first or materializes into the disposable `${CMAKE_BINARY_DIR}/_deps/` — **never** into the project's source tree.
- **`system_packages`** — tries `find_package(name)`; if not found and a fallback is declared, resolves the synced fallback from `$WS_ROOT/ws-libs/` (or `FetchContent` into `${CMAKE_BINARY_DIR}/_deps/` in standalone CI).
- **`search_paths`** — appended to `CMAKE_PREFIX_PATH` so `find_package` can locate system-installed libs. `cmake/Dependencies.cmake` skips any `search_paths` entry that does not exist on the current host (never failing configure on a missing optional host path) and honors preset or user-supplied `CMAKE_PREFIX_PATH` overrides so committed `deps.json` files stay portable across machines.
- **Multi-language native-manifest index entries** — `cmake/Dependencies.cmake` ignores entries referencing other languages' native manifests (Go, TypeScript, Python, etc.); those belong to `ws-tools/sync` and their respective toolchains.

### 10.3 How agents use it

When a coding agent (or developer) needs a library for this project: read `deps.json` first. If the lib is already listed, it is accounted for — use its existing CMake target name. If not listed, consult `project_understanding.md`'s third-party library catalog; if listed there, add the pinned entry to `deps.json` and run `$WS_ROOT/ws-tools/sync`. If still not listed, follow the library decision tree (`base_tech_spec.md` §8).

> **Good** — agent reads `deps.json` before adding a dependency:
> ```text
> Agent needs an HTTP client.
> Agent reads deps.json → sees cpp-httplib already pinned.
> Agent uses the existing target `cpp-httplib::cpp-httplib`.
> ```
>
> **Bad** — agent adds a new dependency without checking:
> ```cmake
> # CMakeLists.txt
> FetchContent_Declare(cpr GIT_REPOSITORY https://github.com/libcpr/cpr ...)
> # Now the project has two HTTP clients (cpr AND cpp-httplib) — and bypasses deps.json.
> ```

## 11. Base Libraries in C++23

Realizes `base_tech_spec.md` §3 & §8 (workshop → publish → consume; `$WS_ROOT/ws-libs/` consumption; live GitHub org inventory) and `system_architecture_spec.md` §14.3, §16.7. Each base library has a three-stage lifecycle: **creation in a standalone workshop repo → promotion at first use → consumption via `deps.json` and `$WS_ROOT/ws-libs/`**.

**Pre-creation GitHub org & `$WS_ROOT` check (mandatory).** Before creating any new C++23 base library — once during project planning (recorded as a reuse / extend / create inventory in `docs/spec_selection.md` and ratified in `docs/project_understanding.md`), and again with explicit lead sign-off before authoring any mid-project base library — enumerate both `$WS_ROOT/ws-libs/` **and** `gh repo list ws-base-libs`, matching by capability across both `-cpp23`-suffixed (`ws-<name>-cpp23`) and legacy un-suffixed C++23 repos (such as `ws-error`, `ws-eventbus`, `ws-config`). Reuse or extend an existing repo upstream whenever it fits; create a new base lib only after confirming no suitable repo exists (`base_tech_spec.md` §8).

**Creation — standalone workshop (outside the project repo).** A new C++23 base lib is developed standalone in its own repository working copy outside the project's source tree (in the working area alongside the project root, never committed to the app repository's git history). New multi-language-capable libs are named `ws-<name>-cpp23` (§4); legacy un-suffixed libs keep their existing repo name. Every C++23 base lib uses the canonical layout:

```text
ws-<name>-cpp23/                        ← standalone workshop repo — never inside the app repo
├── include/ws/<name>/                  ← public headers — THIS PATH IS PERMANENT
├── src/                                ← implementation
├── src/details/                        ← internal headers (PRIVATE include dir)
├── tests/                              ← standalone, zero project deps
├── CMakeLists.txt                      ← builds target `ws-<name>` standalone
└── README.md
```

There is **no path from the workshop into the project build**: the project never `add_subdirectory()`s a workshop directory, no project target links against it, and no unpromoted lib appears in `deps.json`. While in the workshop, the lib is built and tested **standalone** — its own `CMakeLists.txt`, its own build directory, its own dependencies, and its own CTest suite with timeouts (§3.2).

**Promotion — at first use.** The moment the project needs the lib, it is promoted: pushed to the `ws-base-libs` GitHub organisation (`ws-base-libs/ws-<name>-cpp23`, or the legacy repo name when extending an existing one), tagged (e.g. `v0.1.0`), added to the project's `deps.json` with the tag pinned, and hydrated into `$WS_ROOT/ws-libs/` via `$WS_ROOT/ws-tools/sync` — consumed identically to any third-party lib. The `ws-base-libs` GitHub repository is the single source of truth from the first consumed commit onward. Promotion is not deferred until "maturity": a lib that is good enough for this project to consume is good enough to live in its own repo.

**Modification — standalone clone again.** To change an existing base lib (ours, or a third-party lib needing a project-specific extension): clone its repository into the working area (outside the project source tree and outside the `$WS_ROOT/ws-libs/` read-only cache), make the change on a branch, run the lib's standalone tests, then either upstream it (PR to the lib's main branch — preferred, benefits every consumer) or branch it (a project-specific branch on the lib's repo, consumed via a pinned ref in `deps.json` + `$WS_ROOT/ws-tools/sync`, with intent to upstream; recorded in `project_understanding.md`'s branch-ref register). Never copy-paste lib code into a system, never edit files inside `$WS_ROOT/ws-libs/` directly, and never consume an unpromoted workshop copy.

**The permanent convention.** Every base library, at every stage of this lifecycle: is self-contained and knows nothing about systems, the app, or the domain; carries documentation (README with purpose, usage examples, API reference, extension points; header comments explaining design decisions; unit tests); and keeps the layout above permanently, so consumers write `#include <ws/<name>/<name>.h>` and link `ws-<name>` identically across every version bump. A lib-creating task must get two facts right, because consumers rely on them: the public header path (`include/ws/<name>/`) and namespace (`ws::core::<name>`) match §4, and the CMake target name is `ws-<name>`, linkable when hydrated into `$WS_ROOT/ws-libs/` via `deps.json`.

> **Good** — consume the promoted, synced copy like any third-party lib. **Bad** — reach into a workshop clone mid-development:
> ```cpp
> #include <ws/eventbus/eventbus.h>   // Good: hydrated into $WS_ROOT/ws-libs/ via deps.json; link ws-eventbus
> #include "../../ws-eventbus/include/ws/eventbus/eventbus.h"
>                                     // Bad: bypasses deps.json, pinning, and standalone-test gate
> ```

## 12. Project Layout in C++23

Realizes `base_tech_spec.md` §3 (the project root is the app; paths are relative to it; dependencies live in `$WS_ROOT/ws-libs/`, never in the project source tree) and `system_architecture_spec.md` §16.3. Entries tagged *(system_architecture_spec.md)* apply when paired with `system_architecture_spec.md`; non-system-architecture C++23 projects keep the universal C++23/CMake entries (`docs/`, `include/`, `src/`, `src/details/`, `tests/`, `cmake/Dependencies.cmake`, `schemas/deps.schema.json`, `scripts/`, `tmp/`, `deps.json`, `CMakeLists.txt`, `CMakePresets.json`, `README.md`) and adopt their matched architecture spec's layout for the rest:

```text
<project-root>/
├── docs/
│   ├── spec_selection.md           # spec-assembly record + planning reuse/extend/create inventory
│   ├── base_tech_spec.md           # 1a — shared rules, assembled into the set
│   ├── cpp23_tech_spec.md          # 1b — this document
│   ├── system_architecture_spec.md # 1c — architecture spec(s) the project matches (system_architecture_spec.md)
│   ├── project_understanding.md    # 2 — idea, features, per-system decisions, toolchain answers, error catalog
│   ├── testing_spec.md             # 3 — when to test, how to test, CI gates (per project)
│   ├── git_workflow.md             # 4 — git/GitHub conventions (per project)
│   ├── project_plan.md             # 5 — phased plan with stage + task briefs
│   ├── agent_workflow.md           # 6 — agent-specific conventions (optional, per project)
│   └── worklog.md                  # 7 — append-only execution log, one entry per Task ID
├── app/                            # (system_architecture_spec.md)
│   └── main.cpp                    # user-written entry point (§8.3)
├── include/
│   ├── user/                       # user contract (§5.1, §8.1) (system_architecture_spec.md)
│   └── system/                     # internal system headers (§5.1, §7) (system_architecture_spec.md)
├── src/
│   ├── app/                        # app_api.cpp (§8.2) (system_architecture_spec.md)
│   ├── systems/                    # system implementations (§7) (system_architecture_spec.md)
│   └── details/                    # PRIVATE internal headers (§5.3; per-system under details/systems/<name>/)
├── tests/                          # CTest suites (§3.2)
├── cmake/                          # Dependencies.cmake (universal); generate_user_types.cmake & assemble_user_types.cmake (system_architecture_spec.md)
├── schemas/
│   └── deps.schema.json            # strict JSON schema for deps.json (§10.1)
├── scripts/                        # canonical task wrappers (D3)
├── config/                         # runtime config hierarchy (system_architecture_spec.md)
├── tmp/                            # ephemeral agent working files — gitignored, never a deliverable
│   ├── handoff/                    # handoff files: tmp/handoff/<task-id>.md
│   └── scratchpad/                 # planning scratchpads: tmp/scratchpad/planning/<doc>.md
├── deps.json                       # authoritative C++23 dependency manifest (§10)
├── CMakeLists.txt
├── CMakePresets.json               # canonical configure/build/test presets (D1)
└── README.md
```

Other matched architecture specs or companion language specs may add their own top-level directories (e.g. `hardware/` or `ui/`); those are owned by their respective specs, not listed here. External dependencies are **not** stored inside the project tree — they live in `$WS_ROOT/ws-libs/` (§10), and build outputs live in gitignored `build/<preset>/` (D2).

**Absolute paths are forbidden in the spec, in the plan, and in any brief.** Every path is relative to the project root (or uses `$WS_ROOT` when referring to the shared workspace root). A path like `src/app/app_api.cpp` means `<project-root>/src/app/app_api.cpp`; a path like `docs/project_plan.md` means `<project-root>/docs/project_plan.md`. This rule exists because sub-agents clone the repo into an environment-dependent location and cannot assume any absolute path; absolute paths in a brief silently break reproduction steps. The one exception is `search_paths` in `deps.json` (`system_architecture_spec.md` §13.1), which are absolute because they refer to system-level locations on the build host, not to project files; `cmake/Dependencies.cmake` skips missing host entries gracefully so committed `deps.json` files stay portable (§10.2).

The remaining occupants and their lifetimes (`docs/` as the durable audit trail, `tmp/` as gitignored ephemeral state, `build/` gitignored per D2) are fixed by `base_tech_spec.md` and `system_architecture_spec.md` §16.3.

## 13. Worked Example — Stage 2.1 `ws-eventbus`

*(Applies when paired with `system_architecture_spec.md`. Illustrative brief structure for creating a C++23 base library from scratch — assumes the mandatory planning-time `ws-base-libs` + `$WS_ROOT` inventory recorded in `docs/spec_selection.md` found no existing bus repo to reuse or extend. A newly created multi-language-capable lib would use repo name `ws-<name>-cpp23` per §4; `ws-eventbus` is shown here using the legacy repo name for continuity with the snippets above.)* The briefs' structure is fixed by `base_tech_spec.md` §9 and `system_architecture_spec.md` §16.

**Stage brief 2.1 — `ws-eventbus` base library**

| Field | Value |
|---|---|
| Stage ID | 2.1 |
| Goal | Create the typed pub/sub + command dispatch base library that every system will use to communicate. |
| Delivers | Standalone workshop repository `ws-eventbus` (outside the app repo: `include/ws/eventbus/eventbus.h`, `src/eventbus.cpp`, `tests/eventbus_test.cpp`, `CMakeLists.txt` building target `ws-eventbus` standalone), then on promotion: org repo `ws-base-libs/ws-eventbus` tagged `v0.1.0`, a pinned `deps.json` entry, `$WS_ROOT/ws-libs/` hydrated via `$WS_ROOT/ws-tools/sync`, and a passing consumer test in the app repo. |
| Depends on | Stage 1.4 (scaffold closed). |
| Stage context | Namespace `ws::core::bus`; CMake target `ws-eventbus`; header `<ws/eventbus/eventbus.h>`. The bus is a domain-free typed pub/sub + command dispatcher: events are broadcast, past-tense, fire-and-forget; commands are directed, imperative, request/response via correlation ids. Public template methods wrap a type-erased core compiled in `src/eventbus.cpp` (`std::type_index`-keyed subscriber registry, FIFO dispatch queue, and `Subscription` RAII token management). Callbacks use `std::move_only_function`. Dispatch is single-threaded, queued, and non-recursing: `publish(event)` enqueues and iteratively drains the queue when not already draining, so handler-triggered publishes execute in FIFO order without re-entrant recursion (multi-threaded per-system queues arrive with the systems that use them). Errors are values (`std::expected<T, BusError>`, where `BusError = Error<BusErrorCode>`). All paths relative to the relevant repo root (or `$WS_ROOT`). The lib is built and tested standalone in its own workshop repo outside the app repo and is never linked directly by the project; Task 2.1.5 promotes it at stage close, after which it is consumed via `deps.json` and `$WS_ROOT/ws-libs/` identically to a third-party lib. |
| Stage gate | 1. Standalone build of `ws-eventbus` with `-Wall -Wextra -Werror`. 2. CTest suite (`eventbus_test.cpp`, with explicit `TIMEOUT`) passes (pub/sub, non-recursing queued dispatch, command dispatch, correlation ids). 3. After promotion (2.1.5): the stub consumer `tests/eventbus_consumer_test.cpp` in the app repo builds and passes against the `$WS_ROOT/ws-libs/` copy. 4. User test: user runs `scripts/test.sh debug` and confirms the suite passes. |

**Task 2.1.1 — pub/sub core** (extract of brief, abridged)

| Field | Value |
|---|---|
| Task ID | 2.1.1 |
| Goal | Implement domain-free typed publish/subscribe with queued, non-recursing single-threaded dispatch: any move-only callable can subscribe to an event type, and `publish(event)` delivers to all subscribers in FIFO order without re-entrant recursion. |
| Context | Task-specific slice (stage brief above carries the rest): `include/ws/eventbus/eventbus.h` exposes template methods `subscribe<EventT>(std::move_only_function<void(EventT const&)>)` and `publish(EventT const&)` over a type-erased core (`std::type_index`-keyed handler lists, type-erased queued events, and RAII `Subscription` unregistration) compiled into `src/eventbus.cpp`. Publishing enqueues onto an internal FIFO queue; if not already draining, `publish` drains the queue iteratively so a handler that calls `publish` never recurses re-entrantly. Header `include/ws/eventbus/eventbus.h` in the standalone `ws-eventbus` workshop repo; namespace `ws::core::bus`; class `Bus`; CMake target `ws-eventbus` (`STATIC`). |
| Inputs | Stage 1.4 closed (scaffold exists; standalone `ws-eventbus` workshop repo initialized in the working area outside the app repo). |
| Outputs | `include/ws/eventbus/eventbus.h`, `src/eventbus.cpp`, `tests/eventbus_test.cpp`, `CMakeLists.txt` (all inside the standalone `ws-eventbus` workshop repo). |
| Files touched | `include/ws/eventbus/eventbus.h` (create), `src/eventbus.cpp` (create), `tests/eventbus_test.cpp` (create), `CMakeLists.txt` (create). |
| Steps | 1. Create the canonical lib layout in the standalone `ws-eventbus` workshop repo (`include/ws/eventbus/eventbus.h`, `src/eventbus.cpp`, `src/details/`, `tests/eventbus_test.cpp`, `CMakeLists.txt`). 2. Define `ws::core::bus::Bus` with header template wrappers `subscribe<EventT>(std::move_only_function<void(EventT const&)>)` returning `Subscription` and `publish(EventT const&)`, backed by the type-erased subscriber table and FIFO non-recursing dispatch queue implemented in `src/eventbus.cpp`. 3. Implement `Subscription` as move-only RAII that unsubscribes on destruction. 4. Write `CMakeLists.txt` building `ws-eventbus` as a `STATIC` library with `C++23`, `PRIVATE` `-Wall -Wextra -Werror`, `PUBLIC` include dir `include/`, `PRIVATE` include dir `src/details/`, and CTest target `eventbus_test` with an explicit `TIMEOUT` property. 5. Build and test **standalone** in the workshop repo (`cmake --preset debug` and `ctest --preset debug --output-on-failure`, in its own build dir) — the app project's build does not reference the workshop repo. |
| Tests | `eventbus_test.cpp`: subscribe to a test event, publish, assert handler invoked once. Subscribe twice, publish, assert both invoked. Destroy a `Subscription`, publish, assert handler not invoked. Re-entrancy test: handler for `EventA` publishes `EventB`; assert `EventA`'s remaining subscribers complete before `EventB`'s subscriber runs (non-recursing FIFO drain). |
| Depends on | 1.4.2 (scaffold complete; Stage 1.4 closes at its phase gate). |
| Handoff note | Stage 2.1 continues with task 2.1.2 (command dispatch) — adds `dispatch<CmdT>(cmd)` returning `std::expected<void, BusError>` and correlation-id machinery to the same `eventbus.h` and `eventbus.cpp`. Task 2.1.2 modifies `eventbus.h` and `eventbus.cpp`; do not start 2.1.2 in parallel with this task. At execution time, this task writes its handoff file to `<app-repo>/tmp/handoff/2.1.1.md` (inside the **app repository's** `tmp/handoff/`, never inside the standalone `ws-eventbus` workshop repo) with the actual API shape and stub locations; 2.1.2's sub-agent reads it first. |

*(Note on brief self-sufficiency: per `base_tech_spec.md` §9, executor briefs carry no `§` spec pointers — every required rule is inlined into `Stage context`, `Context`, and `Steps`. Any spec traceability for planners lives in planning notes outside the executor brief.)*

**Tasks 2.1.2–2.1.5** — follow the same template; not shown here for brevity. Task 2.1.2 (command dispatch) depends on 2.1.1 and modifies `eventbus.h`/`eventbus.cpp` (serial — not parallel). Task 2.1.3 (eventbus facade) depends on 2.1.2 and is additive (new file `eventbus_facade.h`). Task 2.1.4 writes the stage's integration-test asset against the standalone workshop repo — gate 3 runs at stage close; gate execution itself belongs to the main agent (`system_architecture_spec.md` §16.10), never to a task sub-agent. Task 2.1.5 (promotion) depends on 2.1.4: dispatch the version-control sub-agent to push the lib to `ws-base-libs/ws-eventbus` and tag `v0.1.0`, add the pinned entry to the app's `deps.json`, run `$WS_ROOT/ws-tools/sync` to hydrate `$WS_ROOT/ws-libs/`, and prove consumption with a stub consumer test under `tests/` in the app repo.

The example shows the rules working together:
- **Conflict avoidance**: 2.1.2 modifies the same files as 2.1.1, so it serialises after 2.1.1, not in parallel. The Handoff note flags this, and the execution-time handoff file (`<app-repo>/tmp/handoff/2.1.1.md`) carries the detail.
- **Additive over growth**: 2.1.3 creates a new file rather than growing `eventbus.h`, so it could run in parallel with anything else (though it depends on 2.1.2's content).
- **Stage brief as system prompt**: the stage brief above carries the bus contract, namespace, and the standalone-workshop/promotion model once; every task brief below it executes under that without repetition.
- **Libs uniform to consumers**: after 2.1.5, `ws-eventbus` is a repo + tag + `deps.json` entry hydrated into `$WS_ROOT/ws-libs/` — indistinguishable from `nlohmann_json` to every Phase 3 consumer.
- **Self-contained brief**: each task inlines the spec slices it needs and carries zero `§` pointers. The Steps list the decisions (paths, names, signatures); the sub-agent fills in implementation detail to industry standards.

## 14. Planning-Time Question Catalog

This section consolidates every toolchain decision point this spec defers (§3, plus the C++23 mechanics that carry a choice). It is the ask-the-user centerpiece for this language layer: used during the questioning rounds for `project_understanding.md` (doc 2) whenever the project contains C++23 code, so those rounds stay short — accept the recommended default, or override with a reason.

- **Targeted, not exhaustive** (`base_tech_spec.md` §2): one round covers D1–D6; D7–D10 close in a second pass or fall to their defaults.
- **Stack acceptance comes first** (`base_tech_spec.md` §2): the accepted C++23/CMake stack is the premise of every question here.
- **Unanswered items default to the recommendation and are flagged** `assumed default` in `project_understanding.md` — visible assumptions, never silent ones.

| ID | Question | Options (condensed) | Recommended default | Recorded in |
|---|---|---|---|---|
| D1 | CMake presets | `CMakePresets.json` with named presets / raw `cmake` flags per surface | Named presets (e.g. `debug`, `release`, `asan`, `tsan`) as the only configure/build/test vocabulary | `project_understanding.md` — toolchain answers |
| D2 | Build directory layout | One dir per preset under `build/` / single shared build dir | `build/<preset>` (`build/debug/`, `build/release/`) so cleaning one preset never touches another | `project_understanding.md` — toolchain answers |
| D3 | Task automation scripts | `scripts/` wrappers (clean, build, test, format, lint) / raw commands | Scripts under `scripts/`; briefs, checklists, and CI invoke only the scripts | `project_understanding.md` — toolchain answers |
| D4 | Workspace container / Docker | Shared `ws-workspaces/cpp23` (`$WS_ROOT/ws-workspaces/cpp23/`) / custom container / native (none) | Native (none) unless reproducibility, isolated GPU/runtime, or onboarding justifies the shared `ws-workspaces/cpp23` container (trade-offs recorded in stack-acceptance record) | `project_understanding.md` — toolchain answers + stack-acceptance record |
| D5 | Compiler pin | GCC / Clang + exact minimum version; second compiler as CI cross-check; `libstdc++` / `libc++` | One pinned compiler + minimum version and one stdlib covering the §2 C++23 feature set (e.g. `<flat_map>` if used), changed only deliberately | `project_understanding.md` — toolchain answers |
| D6 | README surface | Full canonical command set / minimal / none | Full canonical set (build, test, run) used verbatim — the README never invents invocations | `project_understanding.md` — toolchain answers |
| D7 | `user_types.h` generation *(conditional — `system_architecture_spec.md`)* | Generated header (default) / fallback no-codegen | Generated header; no-codegen fallback is a deliberate, opt-in deviation from `base_tech_spec.md` §6 (small projects only — must be recorded with rationale in `project_understanding.md`) | `project_understanding.md` — toolchain answers |
| D8 | Internal modules | Plain headers everywhere / named modules inside implementations only | Headers everywhere; internal modules only if a measured build-time win exists — never on a public API | `project_understanding.md` — toolchain answers |
| D9 | Warning policy | `-Wall -Wextra -Werror` on project targets / relaxed | `-Wall -Wextra -Werror` `PRIVATE` on all project targets — it is gate 1's spelling of "build passes" | `project_understanding.md` — toolchain answers |
| D10 | Unit-test framework & CTest policy | Catch2 / GoogleTest / doctest (via `deps.json` + `$WS_ROOT/ws-libs/`); default CTest timeout; CI sanitizer presets | One pinned framework via `deps.json` + `$WS_ROOT/ws-libs/`, finite default CTest `TIMEOUT` (e.g. 30 s, tightened per test where appropriate), `asan`/`tsan` presets enabled in CI | `project_understanding.md` — toolchain answers (and `testing_spec.md`) |

## 15. Good vs Bad — C++23 Reference

*(Applies when paired with `system_architecture_spec.md`.)* The C++-flavored example pairs of `system_architecture_spec.md`, collected here so that the language-agnostic architecture spec can drop them. Names in every snippet are normative (§4).

### 15.1 Layer-rule includes (`system_architecture_spec.md` §1)

> **Good** — a system includes another system's types header for data only. **Bad** — a system includes another system's behavior header (direct behavioral coupling):
> ```cpp
> // src/systems/inference/inference_system.cpp
> #include <systems/model/model_types.h>    // Good: ModelHandle, ModelMetadata — data types only
> #include <systems/model/model_system.h>   // Bad: ModelSystem class
> model_system_->acquire_context(...);      // Bad: direct behavioral coupling
> ```
>
> **Good** — a payment system that needs an order's identifier. **Bad** — payment reaches into order's behavior:
> ```cpp
> // src/systems/payment/payment_system.cpp
> #include <systems/order/order_types.h>    // Good: OrderId, OrderSnapshot — data types only
> #include <systems/order/order_system.h>   // Bad
> order_system_->recalculate_total(...);    // Bad: Payment now depends on Order's behavior
> ```

### 15.2 Handler dispatch (`system_architecture_spec.md` §5.7)

> **Good** — handler offloads and publishes completion. **Bad** — handler blocks its system's only worker:
> ```cpp
> // Good — handler returns immediately; worker thread stays free
> void InferenceSystem::on_run_inference(RunInference const& cmd) {
>     executor_.submit(cmd, [this, id = cmd.correlation_id](Result r) {
>         bus_->publish(InferenceCompleted{ .result = std::move(r), .correlation_id = id });
>     });
> }
>
> // Bad — 30 seconds on the worker thread; every other message queues behind it
> void InferenceSystem::on_run_inference_bad(RunInference const& cmd) {
>     auto result = model_->generate(cmd.input);
>     bus_->publish(...);
> }
> ```

### 15.3 System communication (`system_architecture_spec.md` §6.2)

> **Good** — system subscribes to a command and emits an event. **Bad** — system calls another system directly. **Good** — instead, publish an event and let other systems react:
> ```cpp
> // Good — subscribe and emit on the bus (PaymentSystem::initialize())
> bus_->subscribe<ProcessPayment>([this](auto const& cmd) { this->on_process(cmd); });
> bus_->publish(PaymentCompleted{ .transaction_id = txn_id, .correlation_id = cmd.correlation_id });
>
> // Bad — direct calls: Payment now depends on Order and Notification; adding/removing
> // either means changing Payment. The data-only contract is broken.
> order_system_->mark_paid(order_id);
> notification_system_->send_receipt(order_id);
>
> // Good — publish instead: Order subscribes to PaymentCompleted and marks itself paid;
> // Notification subscribes and sends a receipt. Payment doesn't know they exist.
> bus_->publish(PaymentCompleted{...});
> ```

### 15.4 Error handling (`system_architecture_spec.md` §11)

> **Good** — error struct pinpoints the failure; errors are values and the caller decides. **Bad** — bare enum with no context; exceptions for expected failures; exceptions crossing system boundaries:
> ```cpp
> // Good — Error{.code = ModelErrorCode::FileNotFound,
> //              .message = "config/systems/model.json: missing 'path' field",
> //              .source = "ModelSystem::initialize"}
> // Good — caller decides:
> if (auto r = process_payment(req); r) {
>     use(*r);
> } else {
>     log_error(r.error());
>     emit_failure_event(r.error(), correlation_id);
> }
>
> // Bad — bare enum: ModelErrorCode::FileNotFound. Was it the config file?
> //       The model file? Caller can't tell.
> // Bad — exceptions for expected failures:
> auto load_model(const ModelConfig& config) -> LoadedModel;  // throws on failure
> // Bad — exceptions crossing system boundaries:
> try {
>     auto p = process_payment(req);   // throws on failure
> } catch (const std::exception& e) {
>     /* swallow — no correlation id, no recovery info */
> }
> ```

### 15.5 Application layer rows (`system_architecture_spec.md` §12)

| Good | Bad |
|---|---|
| `#include <user_api.h>` + `app.start("config.json")` | App includes 5 system headers and wires each one manually |
| `app/main.cpp` is ~15 lines | `app/main.cpp` is ~200 lines of orchestration |
| `app.status()` returns high-level summary | App polls individual systems for status |
| `app.stop()` — one call: the app drains the loop and stops systems in reverse order (§8.2) | `main.cpp` stops systems one by one, or the app stops a system mid-stream outside the lifecycle |
| Adding a system never requires changing `app/main.cpp` | Adding a system means rewriting `main.cpp` |
| App communicates with systems only via bus after startup | App calls `model_system_->load(...)` directly |
| `app_api.cpp` is the only file that knows about system internals | `main.cpp` directly instantiates `Bus` and systems |

---

## Amendments

| What broke | Why | Rule | Where |
|---|---|---|---|
| Created duplicate C++23 base libraries (`ws-error-cpp23`, `ws-bus-cpp23`, `ws-config-cpp23`) when older C++23 repos (`ws-error`, `ws-eventbus`, `ws-config`) already existed in `ws-base-libs` | Checked only local `$WS_ROOT/ws-libs/` and assumed the `-cpp23` repo naming convention meant no C++23 repos existed; never enumerated `gh repo list ws-base-libs` across both legacy un-suffixed and `-cpp23`-suffixed names | Always scan both `$WS_ROOT/ws-libs/` and `gh repo list ws-base-libs` across legacy un-suffixed and `-cpp23`-suffixed repos during planning and before any mid-project base lib (with lead sign-off); keep CMake target `ws-<name>` and header `<ws/<name>/<name>.h>` uniform across both repo styles | §4, §11 |

## Change Log

| Change | Where |
|---|---|
| Initial version — C++23/CMake material extracted from `system_architecture_spec.md` (formerly `system-architecture-spec.md`) in the language split; realizes `base_tech_spec.md` and `system_architecture_spec.md` in C++23 | §0–§15 |
| Added mandatory pre-creation GitHub org (`gh repo list ws-base-libs`) + `$WS_ROOT/ws-libs/` reuse/extend check across both `-cpp23`-suffixed and legacy un-suffixed repos (realizing `base_tech_spec.md` §8) | §11 |
| Reconciled with `base_tech_spec.md` and fixed normative C++/CMake bugs: replaced `third_party/` with `$WS_ROOT/ws-libs/` + `ws-tools/sync` and explicit out-of-tree `add_subdirectory` binary dir; moved base-lib workshop out of the app repo; reconciled `ws-<name>-cpp23` repo names with uniform `ws-<name>` CMake targets; added `ws-workspaces/cpp23` to D4; ignored foreign-ecosystem manifest entries in `Dependencies.cmake`; fixed `generate_user_types.cmake` quoting, `DEPENDS`, and `app_api` dependency; added PIMPL + `std::filesystem::path` to `ws::App`; pinned `std::chrono::system_clock::time_point` in §9; scoped `src/details/systems/<name>/` per system; noted `<flat_map>` stdlib floor and `*_types.h` `#ifndef` rule; fixed §13 worked example (`Bus`, `std::move_only_function`, `std::expected`, `2.1.5`); added `app/` and `spec_selection.md` and removed `ui/`/`third_party/`/`libs/` from §12; aligned 3-root `ws-error` scoping across §5 and §8.6; clarified conditional scope of §7–§9; added `## Amendments` lane | Intro, §1–§15, Amendments |
| Resolved remaining alignment gaps and technical contradictions: excluded internal-only `config_types.h` (which aliases `<ws/config/config_error.h>`) from `WS_USER_TYPE_HEADERS` so the 3-root user include rule holds cleanly across §6, §8.4–§8.6; explicitly tagged universal vs. `system_architecture_spec.md`-conditional clauses in Intro, §1, §2, §4, §5, §6, §12, and §14 (D7); declared the §8.6/D7 no-codegen fallback an explicit opt-in deviation from `base_tech_spec.md` §6; added §3.1 (CMake target/visibility conventions), §3.2 (CTest integration & mandatory timeouts), and D10 (unit-test framework & CTest policy); fixed §13 worked example (removed `Refs` `§` pointers, explicit `system_architecture_spec.md §16.10`, non-recursing FIFO dispatch over a type-erased `STATIC` core, clarified `<app-repo>/tmp/handoff/2.1.1.md`); framed D4 trade-offs under the stack-acceptance record, made `search_paths` resilient to missing host paths, and tied §11's planning inventory to `docs/spec_selection.md` + `docs/project_understanding.md` | Intro, §1–§6, §8.4–§8.6, §10.2, §11–§14 |
| Synced with `system_architecture_spec.md` review pass: added `target` and `expects_response` (for commands) to §9's always-serializable universal header fields sentence, and added `schemas/deps.schema.json` to §12's project layout | §9, §12 |
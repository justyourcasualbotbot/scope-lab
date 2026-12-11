# cpp23_tech_spec.md — Language Specification (C++23 / CMake)

This document specifies how a project built on this family of specs is realized in **C++23 with CMake as its build system**: language standards, toolchain, naming, include mechanics, error-type form, interface signatures, code generation, dependency-manifest mechanics, and concrete build and layout mechanics. It is a **language spec** of the layered set and is read **alongside** `base_tech_spec.md` and `system_architecture_spec.md` — never instead of either. The base and the architecture specs state the rules; this spec states how C++23/CMake realizes them.

This document is **language-bound on purpose and domain-free**. It fixes C++23/CMake mechanics — the feature set, the header model, the include roots, the CMake targets, the `deps.json` consumption path — and never a product or a domain: no system responsibility, no business type, no user-facing feature appears here. Every name a code block or tree contains (paths, type names, namespaces, CMake targets) is normative for the mechanics it illustrates; the domain names a project fills in beside them come from `project_understanding.md`.

It applies to every project written in C++23 (with CMake as its build system). When a project contains no C++23 code, this document is ignored in its entirety.

Per-project answers flow in one direction: the universal mechanics are fixed here, and the toolchain decision points this spec defers (presets, build directories, task scripts, Docker, compiler pin — §14) are answered once at planning time and recorded in `project_understanding.md`, from which they become the project's canonical command set. Nothing downstream re-opens them.

One boundary sentence closes the set: the base and architecture specs state the rules; this spec states how C++23/CMake realizes them.

## 0. Document Map — How This Spec Joins the Set

Realizes base_tech_spec.md §1. The set assembles per project in three layers — **base** (always), one **language spec** per language the project is written in, then the **architecture specs** the project matches. This file is the language layer (1b) for C++23:

| # | Document | Path | Scope | Created |
|---|---|---|---|---|
| 1a | base_tech_spec.md | `docs/base_tech_spec.md` | Language-agnostic shared ideas — process, principles, contracts, planning | Once, reused; mandated in every set |
| 1b | cpp23_tech_spec.md (this doc) | `docs/cpp23_tech_spec.md` | C++23/CMake realization of the base — standards, toolchain, naming, include mechanics, build mechanics | Once, reused; in the set for every C++23 project |
| 1c | architecture specs + companions (e.g. `system_architecture_spec.md`, `web_ui_tech_spec.md`) | `docs/…` | Architecture layers, contracts, deployment, workflow | Once, reused |

A project written in several languages carries several language specs — one per language, never bundled. A multi-language project closes the language layer only when every project language has a spec.

**What this spec does NOT create.** No new per-project doc, no new log, no parallel plan. Its only per-project trace is the toolchain answers it defers, recorded in `project_understanding.md` (§14) exactly like every other planning answer. Everything else here is written once and reused.

**Self-sufficiency.** Every accepted doc carries everything needed to use it; this spec never says "see the conversation". Cross-references of the form `system_architecture_spec.md §N` use that document's stable section numbers, and `base_tech_spec.md §N` the base's; internal `§N` references are to this document. A statement that contradicts an accepted doc is context pollution and is wrong.

---

## 1. Scope & Boundaries

This spec owns the **C++23/CMake mechanics** of the family — the concrete realization of every rule the base and architecture specs state:

| Owned here | Realization |
|---|---|
| Language standards | The C++23 feature set, headers-not-modules, `.h` everywhere (§2) |
| Toolchain | CMake, presets, per-preset build dirs, task scripts, Docker, compiler pin (§3, §14) |
| Naming | `ws::` namespace root, `ws-<name>` libs/targets, header and enum naming (§4) |
| Include mechanics | The two authored roots, spellings, the include-rules table, internal headers (§5) |
| Error-type form | `Error<Code>` struct, `std::expected`, aliases, where the template lives (§6) |
| Interface signatures | `ISystem`, `ws::App` — the exact C++ surfaces (§7, §8) |
| Code generation | `user_types.h` assembly, guards, build dependency wiring (§8) |
| Manifest mechanics | `deps.json` fields and how CMake consumes them (§10) |
| Build/test mechanics | CMake targets, link forms, standalone lib builds (§3, §11) |
| Concrete layout | The C++23/CMake entries of the project tree (§12) |

This spec **never** decides: which systems exist, what their contracts are, what a deployment stage is, or how messages flow — that is architecture shape, fixed by `system_architecture_spec.md` and per project in `project_understanding.md`; and never how work is organised — doc creation, planning, briefs, gates, git, agents are `base_tech_spec.md`'s rules (realized here only where C++23 mechanics attach to them, e.g. §13).

> **Good** — this spec fixes the shape of the lifecycle call: `initialize(std::filesystem::path const&, std::string_view)` returns `std::expected<void, SystemError>` (§7). **Bad** — this spec decides which systems implement it, or what `initialize()` means for a payment system: that is architecture and domain, and lives one layer up.

## 2. Language & Standards

Realizes system_architecture_spec.md §3. The project targets C++23 and uses its features aggressively:

- `std::expected<T, E>` — every fallible operation returns expected. The error type `E` is always an `Error<Code>` struct (§6), never a bare enum.
- `std::optional<T>` — for nullable values where absence is not an error.
- `std::ranges` and `std::views` — pipeline-style data transformation.
- `std::format` — all formatting (logs, error messages, UI payloads).
- `std::span` — function parameters that take a contiguous view of memory (token arrays, byte buffers).
- `std::move_only_function` — for callbacks in the bus and dispatch layer.
- `std::flat_map` / `std::flat_set` — for small, frequently-iterated lookup tables.
- Concepts — for compile-time interface contracts (e.g. a `Policy` concept).
- Coroutines (`co_await`) — used sparingly, only where async I/O genuinely benefits.

The project uses **traditional headers, not C++23 named modules, for all public APIs, with the `.h` extension everywhere**. Headers are simpler to consume, don't require module dependency scanning, and are interoperable with any C++23 compiler. Implementation files may use modules internally if it speeds up builds (D8); the public API surface is headers.

> **Good** — one extension, headers on the public surface. **Bad** — a module surface or a second extension convention:
> ```cpp
> #include <ws/eventbus/eventbus.h>    // Good: public API is a header, .h everywhere
> import ws.eventbus;                  // Bad: named module on the public API — forbidden
> #include <ws/EventBus.hpp>           // Bad: second extension — forbidden
> ```

## 3. Toolchain, Presets & Automation

Realizes system_architecture_spec.md §3.1. This spec mandates CMake and C++23. It deliberately does **not** mandate a specific compiler, preset layout, containerization strategy, or automation scripts — those are project decisions with project-scale consequences: every brief, user-test checklist, CI job, and README references build commands, and if those commands are ad hoc, they drift apart until "how do I build this" has four different answers. The §14 questions must therefore be answered at planning time — **before the build system task executes in the scaffold phase** — and recorded in `project_understanding.md`; the answers become the project's **canonical command set**, used verbatim by humans, agents, CI, and docs. The decision points:

- **CMake presets (D1)** — does the project use `CMakePresets.json`? Which presets exist (e.g. `debug`, `release`, `asan`, `tsan`)? Presets are the single vocabulary for configure/build flags; no flag combination may live outside them.
- **Build directory layout (D2)** — where do preset builds live? The default answer is one directory per preset inside `build/` (e.g. `build/debug/`, `build/release/`), so "clean a preset" is always `rm -rf build/<preset>` and never collaterally deletes another preset's artifacts.
- **Task automation scripts (D3)** — are common tasks (clean, build a preset, run tests, format, lint) wrapped in scripts under `scripts/` at the project root? Every command that appears in a brief, a user-test checklist, or CI invokes the script, never the raw underlying command — one place to fix, fixed everywhere.
- **Docker (D4)** — is any part containerized (dev container, build container, none)? If used: what exactly is containerized, what stays native, and does the maintenance cost buy something concrete (reproducible toolchain, isolated GPU runtime, onboarding)? "None" is a valid and common answer.
- **Compiler (D5)** — which compiler and exact minimum version is the project pinned to (GCC or Clang)? Is a second compiler used as a CI cross-check? Which standard library (libstdc++/libc++)? Record the pin and change it deliberately, not accidentally.
- **README surface (D6)** — does `README.md` present the canonical command set (build, test, run) to its readers? The README is one of the surfaces the canonical set is used verbatim in; it never invents its own invocations.

Good — one canonical command set everywhere:

```text
README, task briefs, user-test checklists, and CI all say:
  scripts/build.sh debug      # or: cmake --preset debug && cmake --build --preset debug
  scripts/test.sh debug
```

Bad — every surface invents its own invocation:

```text
README:      cmake -B build -DCMAKE_BUILD_TYPE=Debug
CI:          cmake --build build -j8            # different flags, same dir
a task brief: cmake -S . -B out -DCMAKE_CXX_FLAGS=-O0 -g
# Three builds, three flag sets, no one can reproduce anyone else's binary.
```

## 4. Naming & Namespace

The namespace root is `ws` (workspace). All code lives under `ws::` — `ws::core::bus`, `ws::systems::model`, `ws::App`. The name `ws` was chosen because the universal base libs are meant to be reusable in any C++23 project, so the namespace must not be tied to a specific project name. If a different root is preferred (`workspace`, `root`, `project`), it is a global find-and-replace.

Realizes system_architecture_spec.md §14.3 and §16.7 (lib naming, uniform consumption) in C++23. The naming surface is fixed:

| Artefact | Name | Example |
|---|---|---|
| Namespace root | `ws::` | `ws::App`, `ws::systems::model` |
| Lib namespace | `ws::core::<name>` for base libs; `ws::systems::<name>` for systems | `ws::core::bus`, `ws::core::error` |
| Base lib repo/dir | `ws-<name>` | `ws-eventbus`, `ws-error`, `ws-config` |
| CMake target | `ws-<name>` — the same name as the repo | `ws-eventbus` |
| Public header | `<name>.h` under `include/ws/<name>/` | `<ws/eventbus/eventbus.h>`, `<ws/error/error.h>` |
| System shared types | `<name>_types.h` | `<systems/model/model_types.h>` |
| System behavior | `<name>_system.h` | `<systems/model/model_system.h>` |
| Interface header | `isystem.h` | `include/system/isystem.h` |
| Error code enum | `<Name>ErrorCode` | `ModelErrorCode`, `SystemErrorCode`, `AppErrorCode`, `ConfigErrorCode` |
| Error alias | `<Name>Error = Error<<Name>ErrorCode>` | `ModelError`, `SystemError`, `AppError`, `ConfigError` |
| Internal headers | `src/details/` | `src/details/systems/<name>/` |

> **Good** — project-independent root, conventional names. **Bad** — project-pinned root, ad-hoc spellings:
> ```cpp
> namespace ws::systems::model { class ModelSystem; }   // Good: reusable root
> #include <systems/model/model_types.h>               // Good: conventional names
> namespace acme::systems::model { class ModelSystem; } // Bad: breaks the find-and-replace escape hatch
> #include <systems/Model/ModelTypes.hpp>               // Bad: wrong case, wrong extension
> ```

## 5. Include Mechanics

Realizes system_architecture_spec.md §4. The project enforces a clean two-way split at the top of the include tree. This split is physical: it is enforced by CMake include-path scoping plus a generated header (§8), not just by convention. The split makes the user contract unambiguous — `main.cpp` literally cannot include anything outside `include/user/` and the generated types directory.

### 5.1 The two include roots

```
include/
├── user/                           ★ USER CONTRACT — only main.cpp uses this
│   └── user_api.h                  ★ The only authored header main.cpp may include
│
└── system/                          ★ INTERNAL — used by systems + app impl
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

Physical location note: the `ws/` root is never authored under `include/`. Base libs — ours and external alike — are fetched by `deps.json` into `third_party/<name>/` (§10), and the project's include path aggregates each fetched lib's `include/` directory, so consumers include `<ws/<name>/...>` exactly as they include a third-party lib's headers. A lib under development in the workshop (`libs/base/ws-<name>/`, §11) is never on the project's include path — it is built and tested standalone in its own tree. The fetched repos preserve the identical internal layout, so no consumer include statement ever changes across version bumps.

### 5.2 Include rules

Each include tree is its own root — no shared parent directory is ever on the path, so an include spelling carries no tree prefix: `include/user/` yields `<user_api.h>`, `include/system/` yields `<isystem.h>` and `<systems/<name>/...>`, and each fetched base lib's `include/` yields `<ws/<name>/...>`. A spelling like `<user/...>` or `<system/...>` never appears in an include statement — those would require a shared root, which would put every tree on every target's path and make the split unenforceable.

| Code location | May include from include/user/ + generated types | May include from include/system/ |
|---|---|---|
| app/main.cpp (user app) | YES | NO — enforced by CMake (§8) |
| src/app/app_api.cpp (app impl) | YES (it implements user_api.h) | YES |
| src/systems/<name>/*.cpp (system impl) | NO | YES — base libs + other systems' *_types.h only |
| libs/base/ws-<name>/src/*.cpp (base lib impl, workshop) | NO | NO — only its own `include/` and composed base libs' `ws/` headers (§11) |

Good — main.cpp includes only the user contract:

```cpp
// app/main.cpp
#include <user_api.h>
int main() { ws::App app; app.start("config/app.config.json"); }
```

Bad — main.cpp reaches into system internals:

```cpp
// app/main.cpp
#include <user_api.h>
#include <systems/model/model_system.h>   // forbidden by include-path scoping
#include <ws/eventbus/eventbus.h>         // forbidden by include-path scoping
```

### 5.3 Internal headers

For every library (universal base lib or system lib), internal headers live in `src/details/`. Public headers live where §5.1 places them — `include/system/systems/<name>/` for systems, each fetched base lib's `include/ws/<name>/` for base libs — and those public paths are the only headers consumers may include. `src/details/` — internal headers, implementation details, helper types, internal APIs — is never included from outside the library's own `src/` directory. The build system enforces this via include-path scoping per target.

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

### 5.4 Why two roots instead of three

The project effectively has three include roots, but only two are authored here. `include/user/` and `include/system/` are authored in this repository; the `ws/` root is aggregated at configure time from each fetched lib's `include/` directory under `third_party/` (§10). The two authored roots were chosen because:

- It encodes the only contract that matters: user code may only include `user/`; everything else is internal.
- Base libs and systems are both "internal" — both are consumed by `src/app/app_api.cpp` and by system implementations. But base libs are consumed exactly like third-party libs: a header path (`<ws/<name>/...>`) and a CMake target, nothing more. Keeping their headers out of `include/system/` makes that uniformity physical rather than conventional.
- If a future refactor finds the aggregation confusing, `ws/` can be materialized under `include/` mechanically (symlink or move, update CMake include paths). The include statements inside the codebase don't change.

## 6. Error Values in C++23

Realizes base_tech_spec.md §4 (errors are values) and system_architecture_spec.md §2.7. Fallible operations return `std::expected<T, E>`; nullable values use `std::optional<T>`; exceptions are reserved for truly exceptional, unrecoverable situations and never cross system boundaries. Errors are strongly typed **structs**, not bare enums — each error type carries an enum code plus an optional message and source that pinpoint exactly where the failure occurred:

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
using ConfigError  = Error<ConfigErrorCode>;     // owned by ws-config — aliased, never redefined
// Domain error types (ModelError, CacheError, PaymentError, AuthError, ...)
// are defined per system in <name>_types.h — see below.
```

The `message` and `source` fields exist precisely so that a single error code — which may be produced from several call sites — can always be traced to its origin. The C++ Good/Bad pairs for this rule (pinpointing context vs bare enums; values vs exceptions) are collected in §15.4.

**Where `Error<Code>` lives.** The template is not authored per project: it is the **`ws-error` base library** (`<ws/error/error.h>`, `ws::core::error::Error`, alias `ws::Error`) — one type shared by base libs, systems, and the app contract. It is the first lib created in the bootstrap (base_tech_spec.md §8), and it is the single deliberate exception to §8's type-header include rule: a `*_types.h` may include `<ws/error/error.h>` and nothing else beyond the stdlib, because the error alias (`using ModelError = Error<ModelErrorCode>;`) belongs in the same header as its code enum.

**Code enums and aliases live in one place.** Realizes system_architecture_spec.md §6.3 and §11.3. Each system's error code enum (`ModelErrorCode`, `PaymentErrorCode`, `AuthErrorCode`, …) is defined in that system's `<name>_types.h`, together with its `Error<>` alias (`using ModelError = Error<ModelErrorCode>;`) — one header, one include, never split across headers. Library error enums belong to their base lib: `ConfigErrorCode` lives in `ws-config` (`<ws/config/config_error.h>`); a system's `config_types.h` may alias it, never redefine it. The error types are strongly typed structs over those enums, not `int` or `std::string`. The full catalog — every code, its meaning, its typical recovery — is maintained in `project_understanding.md`; when adding an error code, update both places in the same change.

## 7. System Contract in C++23

Realizes base_tech_spec.md §6 and system_architecture_spec.md §6. Every system implements the same contract at `include/system/isystem.h`:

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

    // Health
    virtual auto health() const -> HealthStatus = 0;
};

} // namespace ws::systems
```

**System internal structure** (realizes system_architecture_spec.md §6.1). Every system follows the same layout:

```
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

**System communication** (realizes system_architecture_spec.md §6.2). A system subscribes to commands and events it cares about, emits events when state changes or work completes, and never calls another system — in C++23 that surface is `bus_->subscribe<ProcessPayment>(...)` and `bus_->publish(PaymentCompleted{...})` on the `ws::core::bus` handle every system receives at construction. The C++ Good/Bad pair is collected in §15.3.

**Error catalog placement** (realizes system_architecture_spec.md §6.3). The code enum and its `Error<>` alias live in the system's `<name>_types.h` — exactly one header, per §6; library error enums (`ConfigErrorCode`) are aliased from their base lib, never redefined.

**Testing** (realizes base_tech_spec.md §13 and system_architecture_spec.md §6.4). The standalone-testability rule is language-neutral and is not restated here; its only C++23 consequence is mechanical: a system's unit tests link the system's own target plus base libs against an in-process bus — never another system's implementation.

## 8. App Layer in C++23

Realizes base_tech_spec.md §6 and system_architecture_spec.md §7. The app layer has four artifacts, each with a clear role.

### 8.1 include/user/user_api.h — the public contract

The only authored header that user-facing code may include. It declares `ws::App` with a minimal high-level interface and includes the generated `user_types.h` (§8.5), which assembles the type headers from each system so user code can refer to types like `ModelHandle`, `CacheStats` without any system header being on its include path.

```cpp
// include/user/user_api.h
#pragma once
#include <expected>
#include <string>
#include <optional>
#include <cstddef>

#include <ws/error/error.h>   // Error<Code> (§6) — ws-error is on the user target's path (§8.6)

// All system types, assembled from the systems' *_types.h headers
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
    auto start(std::string const& config_path) -> std::expected<void, AppError>;
    auto stop()                                -> std::expected<void, AppError>;

    // Status
    auto status() const -> AppStatus;
};

} // namespace ws
```

Project-specific status detail (e.g. which model is active) is surfaced through events observed by the app implementation and mapped into `degraded_detail`-style generic fields, or defined as project-specific extensions in `project_understanding.md`. `AppStatus` stays domain-free.

### 8.2 src/app/app_api.cpp — the implementation (hidden from user)

Implements `ws::App`. This file is not in any public include path; it is compiled into the final executable but its source is invisible to user code. It does the wiring once at startup, then orchestrates only through the bus.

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
// move ctors omitted for brevity

auto App::start(std::string const& config_path) -> std::expected<void, AppError> {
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

### 8.3 app/main.cpp — the user-written entry point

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
| include/user/user_api.h | The architecture (the contract) | stdlib + `<ws/error/error.h>` + generated user_types.h | Declares the user-facing API. Stable across refactors. |
| <build>/generated/.../user_types.h | The build (from systems' *_types.h) | stdlib + `<ws/error/error.h>` only (enforced) | Re-exports system types to user code without exposing include/system/. |
| src/app/app_api.cpp | The architecture team (internal) | user_api.h + system behavioral headers + base lib headers | Implements the API. Refactors freely without affecting user code. |
| app/main.cpp | The user | only user_api.h | The user's entry point. Adding a system never requires changing it. |

Good — adding a new system is contained:

- Add the system's `*_types.h` to the generation list in `cmake/generate_user_types.cmake` (§8.5).
- Add the system's wiring to `src/app/app_api.cpp`.
- `app/main.cpp` does not change.

Bad — adding a system requires editing user code:

```cpp
// app/main.cpp — user shouldn't have to touch this when a system is added
auto agent_system = std::make_unique<AgentSystem>(bus);
app.add_system("agents", std::move(agent_system));
// This couples user code to the existence of a specific system.
```

### 8.5 Generating user_types.h

Realizes base_tech_spec.md §6 (generated artifacts are build-owned: regenerated when their sources change, dependency-wired so nothing compiles against a missing artifact, coexisting safely with their sources). `user_api.h` must re-export system types without exposing `include/system/` to user code. This is solved with a build-time generated header: a CMake list names the type headers; a custom command assembles them into `<build>/generated/include/user/user_types.h`, which is the only include directory added to the app executable target alongside `include/user/`. The header is regenerated whenever a listed type header changes.

```cmake
# cmake/generate_user_types.cmake
# Single source of truth: add one line per system here.
set(WS_USER_TYPE_HEADERS
    ${CMAKE_SOURCE_DIR}/include/system/systems/config/config_types.h
    ${CMAKE_SOURCE_DIR}/include/system/systems/model/model_types.h
    ${CMAKE_SOURCE_DIR}/include/system/systems/cache/cache_types.h
)

set(WS_USER_TYPES_OUT ${CMAKE_BINARY_DIR}/generated/include/user/user_types.h)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/generated/include/user)

add_custom_command(
    OUTPUT ${WS_USER_TYPES_OUT}
    COMMAND ${CMAKE_COMMAND}
        -DOUT=${WS_USER_TYPES_OUT}
        -DHEADERS=${WS_USER_TYPE_HEADERS}   # semicolon-separated list; the script splits on ';'
        -P ${CMAKE_SOURCE_DIR}/cmake/assemble_user_types.cmake
    DEPENDS ${WS_USER_TYPE_HEADERS}
    COMMENT "Generating user_types.h"
    VERBATIM
)

# Nothing may compile against the generated header before it exists:
# an explicit target makes that dependency real, and every target that
# consumes user_types.h declares it.
add_custom_target(user_types DEPENDS ${WS_USER_TYPES_OUT})
add_dependencies(app user_types)

# app_api compiles user_api.h's consumers and gains the generated dir PRIVATELY;
# the app executable gains include/user/ + the generated dir — nothing else.
```

The assembly script (`cmake/assemble_user_types.cmake`) concatenates the listed headers and emits a banner ("generated — do not edit; source: cmake/generate_user_types.cmake"). Each header's **named `#ifndef` guard is preserved** — never `#pragma once`, never guard-stripping: the generated copy must be able to coexist with the original header in one translation unit, and stripped guards turn that into a redefinition wall. The generation step fails loudly on a listed header that lacks a named guard.

Rules for type headers (the generation step fails loudly when violated):

- Self-contained: include what they use — the stdlib, plus `<ws/error/error.h>` and nothing else (§6's single exception: the error alias belongs in the same header as its code enum). Never another system's header; never another base lib header.
- Types and `constexpr` helpers only — no functions with linkage, no static state.
- If the owning system targets Stage 3+, payload types must satisfy §9.

### 8.6 Enforcement

Realizes base_tech_spec.md §6 (the split is enforced by construction) and system_architecture_spec.md §7.5. The app executable target's include path contains exactly **three roots**: `include/user/`, `<build>/generated/include/user/` (the generated types root), and the `ws-error` base lib's include. It does not contain `include/system/` or any other root. The `app_api` library target (where `app_api.cpp` is compiled) has PRIVATE access to `include/system/` and all base-lib/system include dirs. Any attempt to `#include <systems/model/model_system.h>` from `app/main.cpp` fails at compile time with a clear "header not found" error — the header is simply not on the path.

**Fallback (no codegen).** A project may skip generation by having `user_api.h` include the type headers directly and exposing `include/system/` as a PUBLIC include dir of `app_api`. This is acceptable for small projects (D7) — with the explicit understanding that the "main.cpp cannot include system headers" guarantee becomes convention, not compile error. The generated-header approach is the default.

## 9. Wire Types & Serialization in C++23

Realizes base_tech_spec.md §5 (serialization by stage) and system_architecture_spec.md §5.8. Whether a system's payloads must be serializable is determined by its target deployment stage, declared at planning time and recorded in `project_understanding.md`:

- **Target Stage 1–2 (in-process): no constraint.** Payloads may use `std::string_view`, `std::span`, and other non-owning views freely.
- **Target Stage 3+ (IPC/network): every event and command payload that system sends or receives must be serializable.** Value semantics only — no pointers, no references, no non-owning views (`string_view`, `span`) in payload fields. Registered with the transport library's schema registry so the bus segment can encode/decode.
- The universal header fields (`type`, `source`, `timestamp`, `correlation_id`) are always serializable, in every system, regardless of stage.
- **Promotion triggers an audit.** Moving a Stage-1 system to Stage 3+ requires a payload audit before the transport switch. This cost is the trade-off for keeping Stage-1 systems simple — accept it knowingly.

The `type` field carries a **static-storage rule**: it must point to static storage (a string literal or interned name) — the bus never copies or owns it. It applies to event and command `type` fields alike (see the tables below).

**Event structure (C++23):**

| Field | Type | Notes |
|---|---|---|
| type | `std::string_view` | e.g. "model.loaded" or "order.created". Must point to static storage (string literal or interned name) — the bus never copies or owns it |
| source | `std::string` | system name |
| timestamp | `std::chrono::time_point` | when the event was emitted |
| payload | typed struct | event-specific data (serialization rules above) |
| correlation_id | `std::optional<std::string>` | matches a command's correlation id |

**Command structure (C++23):**

| Field | Type | Notes |
|---|---|---|
| type | `std::string_view` | e.g. "LoadModel" or "ProcessPayment". Same static-storage rule as events |
| source | `std::string` | system or app name |
| target | `std::optional<std::string>` | addressing: the name of the system that must handle this command. Absent ⇒ the type's single registered handler |
| timestamp | `std::chrono::time_point` | when the command was sent |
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

## 10. Dependency Manifest — deps.json & CMake

Realizes base_tech_spec.md §8 (manifest discipline: every dependency in one strict manifest with pinned refs; anything not in the manifest does not exist) and system_architecture_spec.md §13. `deps.json` is a root-level build manifest declaring where third-party dependencies and our exported base libs live. CMake reads it at configure time; coding agents read it before adding any dependency. This file is build-time only — it has no runtime counterpart and no relationship to the `config/` runtime hierarchy.

### 10.1 The schema — owned by the architecture spec

The manifest's schema and discipline are defined once, in `system_architecture_spec.md` §13.1: the file shape, the field reference, the entry types (`submodule` / `git` / `fetchcontent`), strict-JSON validation against `schemas/deps.schema.json`, the workshop rule (only consumed, promoted libraries are listed), and the pin policy. None of it is repeated here — that is the manifest's language-neutral contract, and duplicating it would let the two copies drift. This section owns only what C++23/CMake adds: how each entry is obtained (§10.2) and how agents act on the manifest in CMake terms (§10.3).

### 10.2 How CMake uses it

`cmake/Dependencies.cmake` reads `deps.json` at configure time. For each entry:

- `type: "submodule"` — assumes the lib is already cloned at path (via `git submodule update --init`). CMake `add_subdirectory(path)`.
- `type: "git"` / `type: "fetchcontent"` — `FetchContent_Declare` + `FetchContent_MakeAvailable` with the given url + ref/tag.
- `system_packages` — tries `find_package(name)`; if not found and a fallback is set, falls back to FetchContent using the fallback fields.
- `search_paths` — added to `CMAKE_PREFIX_PATH` so `find_package` can locate system-installed libs.

### 10.3 How agents use it

When a coding agent (or developer) needs a library for this project: read `deps.json` first. If the lib is listed under `external_libs`, `downloaded_libs`, or `system_packages`, it is already accounted for — use the existing CMake target name. If not listed, consult `project_understanding.md`'s third-party library catalog; if listed there, add an entry to `deps.json` under the appropriate category. If still not listed, follow the library decision tree (base_tech_spec.md §8).

> **Good** — agent reads deps.json before adding a dependency:
> ```text
> Agent needs an HTTP client.
> Agent reads deps.json → sees cpp-httplib under downloaded_libs.
> Agent uses the existing target `cpp-httplib::cpp-httplib`.
> ```
>
> **Bad** — agent adds a new dependency without checking:
> ```cmake
> # CMakeLists.txt
> FetchContent_Declare(cpr GIT_REPOSITORY https://github.com/libcpr/cpr ...)
> # Now the project has two HTTP clients (cpr AND cpp-httplib) — for no good reason.
> ```

## 11. Base Libraries in C++23

Realizes base_tech_spec.md §8 (workshop → publish → consume) and system_architecture_spec.md §14.3, §16.7. Each base library has a three-stage lifecycle: **creation in the workshop → promotion at first use → consumption as a third-party lib**.

**Pre-creation GitHub org & `$WS_ROOT` check (mandatory).** Before creating any new `libs/base/ws-<name>-cpp23/` workshop copy — once during project planning, and again with explicit lead sign-off before authoring any mid-project base library — enumerate both `$WS_ROOT/ws-libs/` **and** `gh repo list ws-base-libs` (checking both `-cpp23`-suffixed and legacy un-suffixed C++23 repos such as `ws-error`, `ws-eventbus`, `ws-config`). Reuse or extend an existing repo upstream whenever it fits; create a new workshop lib only after confirming no suitable repo exists (base_tech_spec.md §8).

**Creation — the workshop.** A new base lib is developed under `libs/base/ws-<name>/` with the canonical layout:

```text
libs/base/ws-<name>/                    ← workshop copy — never consumed by the project
├── include/ws/<name>/                  ← public headers — THIS PATH IS PERMANENT
├── src/                                ← implementation
├── src/details/                        ← internal headers
├── tests/                              ← standalone, zero project deps
├── CMakeLists.txt                      ← builds the lib standalone
└── README.md
```

`libs/base/` is a workshop, not an include path. The project's build never `add_subdirectory()`s it, no target links against it, and it never appears in `deps.json`. While a lib lives there it is built and tested **standalone** — its own CMakeLists, its own build directory, its own third-party dependencies fetched by its own build.

**Promotion — at first use.** The moment the project needs the lib, it is promoted: pushed to the `ws-base-libs` organisation as its own repository, `ws-base-libs/ws-<name>`, tagged (e.g. `v0.1.0`), added to `deps.json` as a `git` entry with the tag pinned, and fetched into `third_party/` exactly like any third-party lib. The workshop copy is then removed — the GitHub repository is the single source of truth from the first consumed commit onward. Promotion is not deferred until "maturity": a lib that is good enough for this project to consume is good enough to live in its own repo.

**Modification — the workshop again.** To change a base lib (ours, or an existing third-party lib that needs a project-specific extension): stage a clone under `libs/base/<name>/`, make the change on a branch, run the lib's standalone tests, then either upstream it (PR to the lib's main branch — preferred, benefits every consumer) or branch it (a project-specific branch on the lib's repo, consumed via a git branch ref in `deps.json`, with intent to upstream; recorded in the project understanding's branch-ref register). Never copy-paste lib code into a system, and never consume the workshop copy directly — there is no path from `libs/base/` into the project build.

**The permanent convention.** Every base library, at every stage of this lifecycle: is self-contained and knows nothing about systems, the app, or the domain; carries documentation (README with purpose, usage examples, API reference, extension points; header comments explaining design decisions; unit tests); and keeps the layout above permanently, so consumers write `#include <ws/<name>/<name>.h>` and link `ws-<name>` identically before and after promotion, and across every later version bump. A lib-creating task must get exactly two facts right, because consumers rely on them: the public header path and namespace match the layout above, and the CMake target name is `ws-<name>`, linkable when fetched via `deps.json`.

> **Good** — consume the promoted copy like any third-party lib. **Bad** — reach into the workshop mid-development:
> ```cpp
> #include <ws/eventbus/eventbus.h>   // Good: fetched into third_party/ws-eventbus/; link ws-eventbus
> #include "../../../libs/base/ws-eventbus/include/ws/eventbus/eventbus.h"
>                                     // Bad: no include-path scoping, no pin, no standalone-test gate
> ```

## 12. Project Layout in C++23

Realizes base_tech_spec.md §3 (the project root is the app; paths are relative to it) and system_architecture_spec.md §16.3. The concrete entries this language layer adds to the neutral layout are `include/`, `cmake/`, `CMakeLists.txt`, and `deps.json`. The tree as it appears in the canonical layout:

```
<project-root>/
├── docs/
│   ├── project_understanding.md   # idea, features, per-system decisions, error catalog
│   ├── base_tech_spec.md          # 1a — shared rules, assembled into the set
│   ├── cpp23_tech_spec.md         # 1b — this document
│   ├── system_architecture_spec.md # 1c — architecture spec(s) the project matches
│   ├── project_plan.md            # phased plan with stage + task briefs
│   ├── testing_spec.md            # when to test, how to test, CI gates (per project)
│   ├── git_workflow.md            # git/GitHub conventions (per project)
│   ├── agent_workflow.md          # agent-specific conventions (optional, per project)
│   ├── api_projection.md          # optional — browser API projection, when the UI companion's D10(b) applies
│   └── worklog.md                 # append-only execution log, one entry per Task ID
├── include/
├── src/
├── libs/
├── third_party/
├── tests/
├── ui/                            # operator console SPA (Vite + React + TypeScript) — Phase 7 onward; ui/dist/ served by the transport system
├── cmake/
├── config/
├── tmp/                           # ephemeral agent working files — gitignored, never a deliverable
│   ├── handoff/                   # handoff files: tmp/handoff/<task-id>.md
│   └── scratchpad/                # planning scratchpads: tmp/scratchpad/planning/<doc>.md
├── deps.json
├── CMakeLists.txt
└── README.md
```

**Absolute paths are forbidden in the spec, in the plan, and in any brief.** Every path is relative to the project root. A path like `src/app/app_api.cpp` means `<project-root>/src/app/app_api.cpp`; a path like `docs/project_plan.md` means `<project-root>/docs/project_plan.md`. This rule exists because sub-agents clone the repo into an environment-dependent location and cannot assume any absolute path; absolute paths in a brief silently break the sub-agent's reproduction steps. The one exception is `search_paths` in `deps.json` (`system_architecture_spec.md` §13.1), which are absolute because they refer to system-level locations on the build host, not to project files.

The remaining occupants and their lifetimes (`docs/` as the durable audit trail, `tmp/` as gitignored ephemeral state, `build/` gitignored per D2) are fixed by base_tech_spec.md and system_architecture_spec.md §16.3; this spec fixes only the C++23/CMake entries named above.

## 13. Worked Example — Stage 2.1 ws-eventbus

This worked example demonstrates brief structure using the C++23 realization; the briefs' structure is fixed by base_tech_spec.md §9 and system_architecture_spec.md §16. Section numbers appearing inside the example (Refs fields and inline pointers) are `system_architecture_spec.md`'s.

**Stage brief 2.1 — ws-eventbus base library**

| Field | Value |
|---|---|
| Stage ID | 2.1 |
| Goal | Create the typed pub/sub + command dispatch base library that every system will use to communicate. |
| Delivers | `libs/base/ws-eventbus/` (workshop copy during the stage: `include/ws/eventbus/eventbus.h`, `src/eventbus.cpp`, `tests/eventbus_test.cpp`, `CMakeLists.txt` building target `ws-eventbus` standalone), then on promotion: org repo `ws-eventbus` tagged `v0.1.0`, a `deps.json` entry, `third_party/ws-eventbus/` fetched, workshop copy removed. |
| Depends on | Stage 1.4 (scaffold closed). |
| Stage context | Namespace `ws::core::bus`; CMake target `ws-eventbus`; header `<ws/eventbus/eventbus.h>`. The bus is a typed pub/sub + command dispatcher: events are broadcast, past-tense, fire-and-forget; commands are directed, imperative, request/response via correlation ids. Type registration is static (compile-time). Concurrency: single-threaded dispatch in this stage; the queue-per-system threading model arrives with the systems that use it. Errors are values (`Error<Code>` structs). All paths relative to project root. `libs/base/` is a workshop: the lib is built and tested standalone there and is never linked by the project; Task 2.1.5 promotes it at stage close, after which it is consumed via `deps.json` into `third_party/` exactly like a third-party lib. |
| Stage gate | 1. Standalone build of `ws-eventbus` with `-Wall -Wextra -Werror`. 2. `eventbus_test.cpp` passes (pub/sub, command dispatch, correlation ids). 3. After promotion (2.1.5): the stub consumer `tests/eventbus_consumer_test.cpp` builds and passes against the fetched copy. 4. User test: user runs `scripts/test.sh debug` and confirms the suite passes. |

**Task 2.1.1 — pub/sub core** (extract of brief, abridged)

| Field | Value |
|---|---|
| Task ID | 2.1.1 |
| Goal | Implement typed publish/subscribe: any callable can subscribe to an event type, and `publish(event)` delivers to all subscribers. |
| Context | Task-specific slice (stage brief above carries the rest): events are `std::variant<Ev1, Ev2, ...>`; subscribers are `std::function<void(EventT const&)>`; dispatch is synchronous; subscription returns a `Subscription` RAII handle that unsubscribes on destruction. Header `libs/base/ws-eventbus/include/ws/eventbus/eventbus.h`; namespace `ws::core::bus`; CMake target `ws-eventbus`. |
| Inputs | Stage 1.4 closed (scaffold exists; `libs/base/` directory is in place). |
| Outputs | `libs/base/ws-eventbus/include/ws/eventbus/eventbus.h`, `libs/base/ws-eventbus/src/eventbus.cpp`, `libs/base/ws-eventbus/tests/eventbus_test.cpp`, `libs/base/ws-eventbus/CMakeLists.txt`. |
| Files touched | `libs/base/ws-eventbus/include/ws/eventbus/eventbus.h` (create), `libs/base/ws-eventbus/src/eventbus.cpp` (create), `libs/base/ws-eventbus/tests/eventbus_test.cpp` (create), `libs/base/ws-eventbus/CMakeLists.txt` (create). |
| Steps | 1. Create the canonical lib layout under `libs/base/ws-eventbus/` (inlined: `include/ws/eventbus/eventbus.h`, `src/eventbus.cpp`, `tests/eventbus_test.cpp`, `CMakeLists.txt`). 2. Define `ws::core::bus::EventBus` with `subscribe<EventT>(std::function<void(EventT const&)>)` returning `Subscription`, and `publish(EventT const&)`. 3. Implement `Subscription` as RAII. 4. Write `CMakeLists.txt` building `ws-eventbus` as a STATIC library with `C++23`, `-Wall -Wextra -Werror`, public include dir `include/`. 5. Build and test **standalone** in the workshop (`cmake --preset debug` inside `libs/base/ws-eventbus/`, its own build dir) — the project's build does not reference the workshop copy. |
| Tests | `eventbus_test.cpp`: subscribe to a test event, publish, assert handler invoked once. Subscribe twice, publish, assert both invoked. Destroy a `Subscription`, publish, assert handler not invoked. |
| Refs | §5.1, §5.2, §14.3. |
| Depends on | 1.4.2 (scaffold complete; Stage 1.4 closes at its phase gate). |
| Handoff note | Stage 2.1 continues with task 2.1.2 (command dispatch) — adds `dispatch<CmdT>(cmd)` returning `Result<T>` and correlation-id machinery to the same `eventbus.h`. Task 2.1.2 modifies `eventbus.h` and `eventbus.cpp`; do not start 2.1.2 in parallel with this task. At execution time, this task writes `tmp/handoff/2.1.1.md` with the actual API shape and stub locations; 2.1.2's sub-agent reads it first. |

**Tasks 2.1.2–2.1.5** — follow the same template; not shown here for brevity. Task 2.1.2 (command dispatch) depends on 2.1.1 and modifies `eventbus.h`/`eventbus.cpp` (serial — not parallel). Task 2.1.3 (eventbus facade) depends on 2.1.2 and is additive (new file `eventbus_facade.h`). Task 2.1.4 writes the stage's integration-test asset against the workshop copy — the test gate 3 runs at stage close; gate execution itself belongs to the main agent (§16.10), never to a task sub-agent. Task 2.1.5 (promotion) depends on 2.1.4: dispatch the version-control sub-agent to push the lib to the `ws-base-libs` GitHub org and tag `v0.1.0`, add the `deps.json` entry, verify FetchContent builds the target, remove the workshop copy, and prove consumption with a stub consumer test under `tests/`.

The example shows the rules working together:
- **Conflict avoidance**: 2.1.2 modifies the same files as 2.1.1, so it serialises after 2.1.1, not in parallel. The Handoff note flags this, and the execution-time handoff file (`tmp/handoff/2.1.1.md`) carries the detail.
- **Additive over growth**: 2.1.3 creates a new file rather than growing `eventbus.h`, so it could run in parallel with anything else (though it depends on 2.1.2's content).
- **Stage brief as system prompt**: the stage brief above carries the bus contract, namespace, and the workshop/promotion model once; every task brief below it executes under that without repetition.
- **Libs uniform to consumers**: after 2.1.4, `ws-eventbus` is a repo + tag + `deps.json` entry — indistinguishable from `nlohmann_json` to every Phase 3 consumer.
- **Self-contained brief**: each task inlines the spec slices it needs. A sub-agent on 2.1.1 does not read §5.1 — the brief inlines the contract. The Steps list the decisions (paths, names, signatures); the sub-agent fills in implementation detail to industry standards.

## 14. Planning-Time Question Catalog

This section consolidates every toolchain decision point this spec defers (§3, plus the C++23 mechanics that carry a choice). It is the ask-the-user centerpiece for this language layer: used during the questioning rounds for `project_understanding.md` (doc 2) whenever the project contains C++23 code, so those rounds stay short — accept the recommended default, or override with a reason.

- **Targeted, not exhaustive** (base_tech_spec.md §2): one round covers D1–D6; D7–D9 close in a second pass or fall to their defaults.
- **Stack acceptance comes first** (base_tech_spec.md §2): the accepted C++23/CMake stack is the premise of every question here.
- **Unanswered items default to the recommendation and are flagged** `assumed default` in `project_understanding.md` — visible assumptions, never silent ones.

| ID | Question | Options (condensed) | Recommended default | Recorded in |
|---|---|---|---|---|
| D1 | CMake presets | `CMakePresets.json` with named presets / raw `cmake` flags per surface | Named presets (e.g. `debug`, `release`, `asan`, `tsan`) as the only configure/build vocabulary | `project_understanding.md` — toolchain answers |
| D2 | Build directory layout | One dir per preset under `build/` / single shared build dir | `build/<preset>` (`build/debug/`, `build/release/`) so cleaning one preset never touches another | `project_understanding.md` — toolchain answers |
| D3 | Task automation scripts | `scripts/` wrappers (clean, build, test, format, lint) / raw commands | Scripts under `scripts/`; briefs, checklists, and CI invoke only the scripts | `project_understanding.md` — toolchain answers |
| D4 | Docker | Dev container / build container / none | None — unless the cost buys something concrete (reproducible toolchain, isolated GPU runtime, onboarding) | `project_understanding.md` — toolchain answers |
| D5 | Compiler pin | GCC / Clang + exact minimum version; second compiler as CI cross-check; libstdc++ / libc++ | One pinned compiler + minimum version and one standard library, recorded and changed only deliberately | `project_understanding.md` — toolchain answers |
| D6 | README surface | Full canonical command set / minimal / none | Full canonical set (build, test, run) used verbatim — the README never invents invocations | `project_understanding.md` — toolchain answers |
| D7 | `user_types.h` generation | Generated header (default) / fallback no-codegen | Generated header; the fallback is for small projects only and drops the compile-time include guarantee | `project_understanding.md` — toolchain answers |
| D8 | Internal modules | Plain headers everywhere / named modules inside implementations only | Headers everywhere; internal modules only if a measured build-time win exists — never on a public API | `project_understanding.md` — toolchain answers |
| D9 | Warning policy | `-Wall -Wextra -Werror` on all targets / relaxed | `-Wall -Wextra -Werror` everywhere — it is gate 1's spelling of "build passes" | `project_understanding.md` — toolchain answers |

## 15. Good vs Bad — C++23 Reference

The C++-flavored example pairs of `system_architecture_spec.md`, collected here so that the language-agnostic architecture spec can drop them. Names in every snippet are normative (§4).

### 15.1 Layer-rule includes (system_architecture_spec.md §1)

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

### 15.2 Handler dispatch (system_architecture_spec.md §5.7)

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

### 15.3 System communication (system_architecture_spec.md §6.2)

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

### 15.4 Error handling (system_architecture_spec.md §11)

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

### 15.5 Application layer rows (system_architecture_spec.md §12)

| Good | Bad |
|---|---|
| #include <user_api.h> + app.start("config.json") | App includes 5 system headers and wires each one manually |
| app/main.cpp is ~15 lines | app/main.cpp is ~200 lines of orchestration |
| app.status() returns high-level summary | App polls individual systems for status |
| app.stop() — one call: the app drains the loop and stops systems in reverse order (§8.2) | main.cpp stops systems one by one, or the app stops a system mid-stream outside the lifecycle |
| Adding a system never requires changing app/main.cpp | Adding a system means rewriting main.cpp |
| App communicates with systems only via bus after startup | App calls model_system_->load(...) directly |
| app_api.cpp is the only file that knows about system internals | main.cpp directly instantiates Bus and systems |

---

## Change Log

| Change | Where |
|---|---|
| Initial version — C++23/CMake material extracted from system_architecture_spec.md (formerly system-architecture-spec.md) in the language split; realizes base_tech_spec.md and system_architecture_spec.md in C++23 | §0 Document Map; §1 Scope & Boundaries; §2 Language & Standards; §3 Toolchain, Presets & Automation; §4 Naming & Namespace; §5 Include Mechanics; §6 Error Values in C++23; §7 System Contract in C++23; §8 App Layer in C++23; §9 Wire Types & Serialization in C++23; §10 Dependency Manifest — deps.json & CMake; §11 Base Libraries in C++23; §12 Project Layout in C++23; §13 Worked Example — Stage 2.1 ws-eventbus; §14 Planning-Time Question Catalog; §15 Good vs Bad — C++23 Reference |
| Added mandatory pre-creation GitHub org (`gh repo list ws-base-libs`) + `$WS_ROOT/ws-libs/` reuse/extend check across both `-cpp23`-suffixed and legacy un-suffixed repos (realizing base_tech_spec.md §8) | §11 |

# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

d2bsng (D2 Botting System Next Generation) is a Windows DLL that exposes JavaScript scripting capabilities via Google's V8 engine for Diablo II automation. The JS API is implemented against Diablo II 1.14d (LoD): the game layer reads live game state through a typed imports layer built on D2MOO. Versions start at 2.x (legacy d2bs topped out at 1.6.x) so scripts can tell the two apart.

## Simulator

`d2bs-sim.exe` is a kolbot simulator built from a separate, private repository: it links this repo's `runtime` and `lod114d` backend and runs the 1.14d `Game.exe` in a console process on a virtual clock. Nothing of it is built or kept here; `src/contract/host/` (`docs/host_hooks.md`) is the extension point it hosts the frontend and backend through. Release assets: `d2bs.dll` (+ `.pdb`), `api.json`, `d2bsng.d.ts`, and the simulator's `d2bs-sim.exe` and `sim.json` (its switches, environment variables and guide, which the docs site renders in a Simulator tab).

## Documentation

Design docs live in `docs/`. Read the one(s) covering whatever you are about to touch before changing it, and update them in the same change rather than duplicating their content here:

- `docs/coords.md` - the two D2 coordinate spaces (subtiles vs game coords) and where the subtile -> game-coord conversion lives (game-layer stubs only).
- `docs/game_thread_safety.md` - identity-based handles, per-frame pointer caching (`HandleCache`), and the game read/write lock model.
- `docs/window_message_handling.md` - the `WH_GETMESSAGE` input hook (block / dispatch / injected-input tagging), the game-window WndProc subclasses, and the console raw-input summon.
- `docs/inspector.md` - the V8 inspector (Chrome DevTools) attachment: the ixwebsocket transport, the InspectorServer / InspectorTarget / ScriptInspector split, the inbound-queue threading model, and releasing game locks during a breakpoint pause.
- `docs/compatibility.md` - the scripting compatibility-flag system: the `CompatibilityFlags` registry, the framework flag catalog, the `game::GetCompatibilityFlags()` extension point, the `Compatibility` JS object, the per-flag gating sites, and why the BOM strip and `delay` wrapper stay un-flagged.
- `docs/realms.md` - custom Battle.net gateways: the `RealmRegistry` store, the `-realm` launch option, in-memory injection into D2's gateway list by detouring the Storm registry read/write helpers (no registry persistence), realm enumeration (`game::GetRealms`) exposed as the global `getRealms()`.
- `docs/stash_tabs.md` - stash tabs: the game-agnostic `game::StashTab` identity handle (`game/StashTab.h`; backend-implemented `Type` / `RemoveOnly` / `Season` / `Name` / `Gold` / `GetItems` / `Click` / `MoveGold` / `Withdraw` / `Deposit`, `game::GetStashTabs`, `Unit::StashTab`), exposed as the `StashTab` JS class via `getStashTabs()` (with `depositGold` / `withdrawGold` wrapping `MoveGold`, and `withdraw` / `deposit`, mainly for advanced tabs), `Unit.stashKind` / `Unit.stashIndex` naming the tab an item is on, the per-tab gold attribution rule, why there is no "select tab", the character-state `pages` feed, and the `GoldActionMode` dialog codes.
- `docs/plugy_stash.md` - PlugY's multi-page stash on 1.14d, the backend behind `docs/stash_tabs.md` when PlugY is present: how PlugY pages the stash (only the shown page lives in the inventory; the rest hang off a `PYPlayerData` tail appended to the player data, parked items are stored-mode with no parent inventory), the version-allowlisted detection in `backends/lod114d/game/PlugY.cpp`, running PlugY's `Init` from `Bridge::Init` when PlugY.dll was injected without PlugY.exe, the patch-site overlap check against d2bs's hooks, the blocking swap-in / click / ack-wait / swap-back sequence over PlugY's 0x3A channel, the shared gold pool, and how to remove the PlugY code again.
- `docs/belt_pickup_race.md` - the 1.14d halt (line 3166) when a belt drink and a pickup into the same column land in one server frame: D2Game's queued column moves going out after the pickup's put-in-belt, the client's silent placement failure, and the receive intercept that compacts the client's column first.
- `docs/baal_progression.md` - the 1.14d client caching 5 + 4 x difficulty as the progression after an expansion Baal (the server stores 5 + 5 x difficulty), which keeps Hell disabled in the lobby after Nightmare Baal until a re-select, and the in-place patch at 0x44F6DB that makes it 5 / 10 / 15.
- `docs/packet_log.md` - the 1.14d packet log behind the dev console's Packets tab: the P3 / P4 calls into `packet_inspector::Capture`, the bounded packet queue with lazy decoding, the tab's direction-aware id filters and defaults / hex view / log mirroring, the `packets/` classes (one per id, layouts from D2MOO's `D2PacketDef.h`, sizes checked against D2MOO's struct and the game's 1.14d size table, the 1.14d system-packet renumbering), the `scripts/gen_packet_registry.py` registry table, adding a packet, the `-nopacketlog` launch option and the cost.
- `docs/code_cache.md` - the script code cache: why per-script isolates make V8's own compilation cache useless across scripts, the memory + opt-in disk tiers of `runtime::script::CodeCache`, how it hooks into `CompileSource` (eager on a miss / consume on a hit / drop on a rejected blob), the key (post-transform source + origin + V8 build tag), the header-less on-disk entries and cross-instance sharing, and the `CodeCachePath` / `CodeCacheMemoryLimit` / `CodeCacheDiskLimit` settings.
- `docs/analytics.md` - anonymous usage analytics (Aptabase): the `Analytics` component, the `session_start` / `profile_active` events (the latter carrying a per-install `profileHash`, never the profile name) and exactly what they do / do not collect, the compile-time app key (build-time only; no key is committed - release builds get it from the `APTABASE_APP_KEY` secret, other builds set it via `-p:D2bsAnalyticsKey` / gitignored `d2bs.local.props` / `D2BS_ANALYTICS_KEY`, and no key compiles analytics out), the per-launch opt-out (`-noanalytics`), the backend-agnostic `features` tag list via `game::GetActiveFeatures()`, the anonymous `installId` (derived per launch, never stored), and the `game::GetFrontendLaunchOptions()` / `game::GetBackendVersion()` contract accessors.
- `docs/host_hooks.md` - extension points for a program that hosts the frontend and a backend itself (`src/contract/host/Host.h`, `d2bs::host`): link-time functions every executable defines once - `src/core/host/DefaultHost.cpp`, the in-process host (plain script threads, real-time waits) d2bs.dll and `js_tests` compile, which inlines under LTO (the disassembly check against main) - the seven hooks with their call sites and why each must be one, what a host gets from outside instead (its own `game/GameCallbacks.cpp` / `game/Ipc.cpp` in place of the backend's, `-noconsole`, V8 flags), and the plain embedding APIs (`SetGameModuleBase`). Also the one JS-visible change they brought: scripts enumerate by path.

## Build Commands

`build.ps1` (PowerShell) is the build entry point. The actual build is MSBuild over `d2bsng.slnx`; the script just locates the toolchain and dispatches.

```bash
# From Cygwin/bash, invoke via PowerShell:
powershell.exe -NoProfile -ExecutionPolicy Bypass -File build.ps1 Release

# Available targets:
#   Release        - Release build (default, recommended)
#   Debug          - Debug build
#   format         - Format source files with clang-format
#   check-format   - Check formatting (fails if files need formatting)
#   lint           - clang-tidy analysis (delegates to scripts/lint.ps1)
#   fix            - Auto-fix clang-tidy violations
#   test           - Build and run the test suite (js_tests.exe)
#
# Switches:
#   -Platform Win32|x64 - Win32 (default) builds the 1.14d backend into Release\js-v8-lod114d\d2bs.dll;
#                  x64 builds the platform-independent libraries into x64\Release\
#   -NoProfiling   - Compile the profiling counters (utils/Profiling.h) and the console's
#                    Profiling panel out (MSBuild -p:D2bsProfiling=false; see Directory.Build.props)
```

The build script auto-detects the Visual Studio installation via vswhere and works from any directory. You can also build directly with MSBuild or in Visual Studio.

## Tests

The test project (`tests/runtime/js_tests.vcxproj`) is a standalone console exe using [doctest](https://github.com/doctest/doctest). It compiles the real `src/runtime/components/navigation/Pathfinder.cpp` with fake game layer implementations (no DLL, no V8, no game). Tests do not link any static libs - they compile sources directly alongside test fakes.

```bash
# Build and run all tests:
powershell.exe -NoProfile -ExecutionPolicy Bypass -File build.ps1 test

# Run specific tests by name filter:
Release/js_tests.exe -tc="Walk A*"

# List all test cases:
Release/js_tests.exe -ltc

# Verbose output (show all assertions + benchmark messages):
Release/js_tests.exe -s

# Run only benchmarks:
Release/js_tests.exe -tc="Benchmark*,Kurast*,Real*" -s
```

### What the tests cover

Currently tests only cover the **pathfinding engine** (`src/runtime/components/navigation/`):

- **Unit tests** (`tests/runtime/pathfinding/tests/`): CollisionLookup queries, walk A*, teleport A*, walk reduction, point mutation, edge cases, penalty avoidance
- **Reference comparison** (`tests/runtime/pathfinding/tests/comparisons/`): exact-match and cost-equivalence tests comparing our A* output against an adapted reference A* implementation on identical collision grids
- **Benchmarks**: synthetic 2000x2000 grids and real game collision data (`.d2col` fixtures in `tests/runtime/fixtures/maps/`) comparing walk and teleport modes against the reference
- **Fixture system** (`tests/runtime/fixtures/`): binary `.d2col` loader for collision grids dumped from the game via `tools/dump_collision.js`

### Adding real game data for benchmarks

1. Load `tools/dump_collision.js` in d2bs while in-game - dumps `.d2col` files per level
2. Copy `.d2col` files to `tests/runtime/fixtures/maps/`
3. Run `.\build.ps1 test` - real-world benchmarks auto-discover and use them

**Requirements**: Visual Studio 2022 with ClangCL toolchain, Windows SDK 10.0.26100.0

## API Documentation

The script-visible JS API is documented by a generator pipeline under `scripts/`. The bindings in `src/runtime/api/` carry structured `///` doc comments (`@description`, `@signature`, `@param`, `@returns`, `@throws`, `@callback`, `@event`, `@type`, `@mode`); their exact vocabulary lives at the top of `extract_api.py`. The `{type}` fields may be object literals / unions / generics (`{x:number,y:number}`, `Unit|null`, `Array<{x:number}>`) - the parser is brace-balanced.

**Enumerations as option sets**: a `{type}` that names a C++ `enum class` (libclang-parsed from `game/Types.h` / `game/Constants.h`) or a constant namespace (e.g. `ProfileType`) is rendered as a value table, not prose. `extract_api.py` reads the enumerators with libclang - plus the compatibility flags from `CompatibilityFlags::RegisterDefaults()`'s documented `Register("name")` calls - into an `enums` map (only sets referenced by some `{type}` are emitted); `gen_api_docs.py` renders an Enums section and auto-links the type; `gen_dts.py` emits a literal-union alias (`type Difficulty = 0 | 1 | 2 | 3`; bitfields and constant namespaces map to `number`). A bitfield enum is typed `number` (a value is an OR-combination) by marking it `/// @flags`. An enumerator documented `/// @internal` stays C++-only and is left out of the docs and the d.ts, for a value no script can ever receive. The set's own description is the `///` block directly above the `enum class` (beside `/// @flags`; for the compatibility flags, the `///` block above the `RegisterDefaults()` definition): say what a value means to a script and where it appears. It heads the set's table in the docs and the alias's JSDoc. A plain `//` comment above the enum stays C++-only, but an enumerator's own comment - a `///` line above it or a trailing `//` on its line - is published as that value's description, so write it for scripts, and only where the name alone is ambiguous or needs a caveat. So document an enum-valued member as `@type {Difficulty}` and keep the values in the C++ enum, not in the description.

**Launch options and backend flags**: the command-line switches are documented from the backends' own option tables - the `///`-documented `builder.Add("-name", "<syntax>", ...)` calls in each `BuildSpecs()` - and a backend's compatibility flags from the documented `{.name = "x", ...}` entries its `game::GetCompatibilityFlags()` returns. `LAUNCH_OPTION_BACKENDS` / `COMPAT_FLAG_BACKENDS` in `extract_api.py` map each backend key to those sources, its display label / short name / DLL, and the extra include roots + defines its TU needs; a backend whose source is missing or unparsable warns and is skipped. Launch options are merged by switch name into `launch_options` (one entry per switch with the `backends` that accept it and a `sources` entry per backend), `launch_backends` names those backends, and backend flags join the `CompatibilityFlag` set with their `backends`. A switch shared by several backends is meant to be documented identically: on a divergence the first backend in the mapping wins and the difference is reported on stderr. `gen_api_docs.py` badges each row per backend. A backend kept in another repository is added with `--backend <spec.json>` (format in `docs/compatibility.md`).

| Script | Flow | Notes |
|--------|------|-------|
| `extract_api.py` | `src/runtime/api/**` + the backends' `LaunchOptions.cpp` -> `api.json` | Walks the V8 bindings with **libclang**, emitting the full surface (classes, globals, constants, the `me` object, events, enums, launch options). Needs the same vcpkg + V8 + MSVC/SDK include set the build uses. The only script that needs libclang. |
| `gen_dts.py` | `api.json` -> `d2bsng.d.ts` | Ambient TypeScript declarations (JSDoc on every member, typed `addEventListener` overloads) for editor completion. Pure-stdlib. |
| `gen_api_docs.py` | (`api.json`) -> `index.html` | Emits the static docs **shell**: an embedded JS renderer + CSS, no CDN. An optional baked-in `api.json` is the offline / instant-paint dataset. Pure-stdlib. |
| `build_docs_site.py` | releases -> `site/` | Deploy-time assembler: pulls every release's `api.json` server-side (via `gh`) into `data/<tag>.json` + a `versions.json` manifest, then wraps the shell. A release that also carries a `sim.json` asset (the kolbot simulator's options, environment variables and guide) gets its public part (entries marked `internal` dropped) under `simulator` in its `data/<tag>.json`, rendered in a Simulator tab of that version (guide, switches by category with a command filter, environment variables); a release without one has no Simulator tab. `--sim <tag>=<path>` attaches a local `sim.json` for an offline build. Pure-stdlib + `gh`. |

```bash
python scripts/extract_api.py -o api.json
python scripts/gen_dts.py api.json -o d2bsng.d.ts
python scripts/gen_api_docs.py api.json -o api.html   # offline single-version page
```

### Versioned docs site (GitHub Pages)

`release.yml` ships `api.json` + `d2bsng.d.ts` as release assets, then a `deploy-docs` job (after the release is published, so the new asset exists) runs `build_docs_site.py` to gather **every** release's `api.json` into a same-origin bundle and publish it to Pages. The page is static and makes **no runtime GitHub API calls** (no rate limits / CORS / visitor auth): it reads `versions.json` + `data/<tag>.json`, offers a version selector, and a Changelog tab showing the release notes plus an auto API-surface diff (added / removed / changed symbols) against the previous version.

**One-time setup**: enable Pages with **Settings -> Pages -> Source = "GitHub Actions"**, or `deploy-docs` fails (it does not block the binary release).

## Development Setup

```cmd
# Setup git hooks (format checking on commit)
git config core.hooksPath .githooks
```

## Worktrees

Creating a git worktree needs a couple of extra steps because of the heavy,
out-of-tree dependencies:

- `dependencies/D2MOO` is a submodule and is not populated by `git worktree
  add`. Point it at the main checkout with a directory junction (not a copy or
  re-fetch).
- `dependencies/v8/<version>/` (the V8 headers and monolith) is gitignored, so
  it is not populated either - but the build downloads what it needs, so a
  worktree builds without doing anything. Junctioning `dependencies/v8` to the
  main checkout is worth it anyway: it reuses archives that are already on disk
  instead of pulling a few hundred megabytes per worktree.

Recipe (PowerShell, from the main checkout root):

```powershell
$main = (Get-Location).Path
$wt   = "$main\.claude\worktrees\<name>"
git worktree add -b <branch> $wt <base-ref>
$v8ver = ([xml](Get-Content "$main\Directory.Build.props")).SelectSingleNode('//V8Version').InnerText.Trim()
# V8 headers + monolith (gitignored) - junction from main to skip the download
New-Item -ItemType Junction -Path "$wt\dependencies\v8\$v8ver" -Target "$main\dependencies\v8\$v8ver"
# D2MOO submodule (empty placeholder) - remove, then junction from main
# (alternatively: git -C $wt submodule update --init dependencies/D2MOO)
[System.IO.Directory]::Delete("$wt\dependencies\D2MOO", $false)
New-Item -ItemType Junction -Path "$wt\dependencies\D2MOO" -Target "$main\dependencies\D2MOO"
```

`build.ps1` does `Set-Location $PSScriptRoot`, so run the *worktree's* `build.ps1`
to build the worktree. Its output stays under the worktree's `Release\`, so it
won't collide with a running game that loaded the main checkout's `d2bs.dll`.

Removing a worktree - **detach the junctions first**. Any recursive delete that
follows them (`git worktree remove`, `rm -rf`, `Remove-Item -Recurse`) walks into
the junction targets and deletes the *main* checkout's V8 tree (gitignored, slow
to re-download) and D2MOO submodule contents. A non-recursive delete removes the
junction itself and leaves the target intact - and fails harmlessly on a
`dependencies\v8\<version>` the worktree's own build populated, which is a real
directory that goes with the tree:

```powershell
$main = (Get-Location).Path
$wt   = "$main\.claude\worktrees\<name>"
# Detach the junctions BEFORE deleting anything - the target stays intact.
[System.IO.Directory]::Delete("$wt\dependencies\v8\$v8ver", $false)
[System.IO.Directory]::Delete("$wt\dependencies\D2MOO", $false)
git worktree remove $wt        # --force if the tree has uncommitted changes
# git branch -D <branch>       # optional: also drop the worktree's branch
```

If `git worktree remove` refuses with "'.git' is not a .git file" - a worktree
whose internal links were written by Cygwin git (`/cygdrive/...` paths that
Git-for-Windows can't parse) - detach the junctions as above, then remove the
tree and its admin entry by hand and prune. Delete from a Cygwin / Git-Bash
shell (`rm -rf "$wt"`) if the fetched V8 headers - deeply nested under an
already-long worktree prefix - overflow MAX_PATH for `Remove-Item`:

```powershell
Remove-Item -Recurse -Force $wt
Remove-Item -Recurse -Force "$main\.git\worktrees\<name>"
git worktree prune
```

Either way, confirm `dependencies\v8\<version>` and `dependencies\D2MOO` in the
main checkout still hold their files afterward.

## Git

Commits should not be GPG signed:
```bash
git commit --no-gpg-sign -m "message"
```

Never put a Claude Code session link (`https://claude.ai/code/session_...`, a
`Claude-Session:` trailer, or any equivalent) in a commit message, PR title or
body, review reply, or anything else that lands in the repository or on GitHub.
A `Co-Authored-By` trailer is fine; the session URL is not.

## Architecture

### Project Structure

The codebase is split into six build targets (five static libs + one DLL) under `src/`, plus a test project. A frontend (JS) and a backend (1.14d) both compile against a shared `contract`, and a thin DLL project under `dlls/` links one of each into the injectable DLL. `utils`, `contract`, `core` and `runtime` hold no game-version-specific code and build for both Win32 and x64; the backend, its DLL and the tests are Win32 only (the `.slnx` maps them).

```
d2bsng/
├── build.ps1               Build entry: build / Debug / format / check-format / lint / fix / test
├── vcpkg.json              Single shared vcpkg manifest (all deps)
├── dependencies/
│   ├── v8/                 V8 engine (headers + monolith, fetched per version at build time)
│   └── D2MOO/              D2MOO submodule - game struct/function reference
├── docs/                   Design docs (coords, thread-safety, window messages, inspector)
├── scripts/                Maintainer tooling (lint.ps1, fetch_v8.ps1, API extraction + docs/d.ts/site generators, table generators)
├── src/
│   ├── utils/              utils.lib - standalone utilities (crypto, threading, stackwalker, profiling counters)
│   ├── contract/           contract.lib - the boundary both frontends and backends compile against
│   │   ├── game/               Game interface headers + framework-owned utilities (GameLock.cpp and Common.cpp are compiled)
│   │   ├── config/             Shared DTOs: ProfileData, ScriptPaths
│   │   └── host/               Host hooks (Host.h; docs/host_hooks.md)
│   ├── core/               core.lib - shared infrastructure (depends on contract)
│   │   ├── config/             AppConfig, IniConfigStore, CompatibilityFlags, Version, OptionParser (launch-option parsing, and removing those switches from the command line afterwards)
│   │   ├── detour/             Typed Detours slots + batched attach/detach transactions (every Detours hook in the tree)
│   │   ├── speedhack/          Global game-time scaling
│   │   ├── host/               DefaultHost.cpp: the in-process host hooks each injectable DLL and js_tests compile (not in core.lib)
│   │   ├── input/              WH_GETMESSAGE input hook + WM_COPYDATA subclass + injected-input tagging
│   │   ├── proxy/              SOCKS5 connect hook + bypass scope for script sockets
│   │   ├── http/               WinHTTP request engine (takes the proxy bypass above)
│   │   └── analytics/          Aptabase event post + the derived installId (docs/analytics.md)
│   ├── runtime/            runtime.lib - JavaScript scripting frontend (V8); depends on contract + core
│   │   ├── api/                V8 bindings: classes/ (game, io, scripting, drawing), globals/, core/
│   │   ├── components/         Frontend internals, one directory each:
│   │   │   ├── script/         Script engine (V8 isolate mgmt) + compat shims
│   │   │   ├── engine/         V8 host initialization
│   │   │   ├── events/         Event system
│   │   │   ├── gameloop/       Per-frame game-thread loop + lock release
│   │   │   ├── console/        ImGui dev console (log/REPL/scripts/stacktraces/threads/profiling/settings)
│   │   │   ├── inspector/      V8 inspector (Chrome DevTools) debug server
│   │   │   ├── drawing/        Screen-hook drawables (Box/Frame/Line/Text/Image)
│   │   │   ├── navigation/     A* pathfinder + collision grids, level-exit finder + ExitInfo (contract + utils only)
│   │   │   ├── analytics/      Anonymous usage analytics (Aptabase)
│   │   │   ├── characterstate/ Character-state snapshot -> D2BotNG manager (WM_COPYDATA)
│   │   │   ├── dde/            DDE service
│   │   │   ├── profile/        ProfileService (profile lookup/switch logic)
│   │   │   ├── update/         GitHub-release update checker (6h poll -> version-banner marker)
│   │   │   └── Host.h/.cpp     Frontend lifecycle (d2bs::runtime::Host) + GameCallbacks wiring
│   ├── backends/           One directory per game-version backend
│   │   └── lod114d/        lod114d.lib - 1.14d game backend (implements contract); depends on contract + core
│   │       ├── game/           1.14d implementation (.cpp + internal .h)
│   │       ├── imports/        Typed game func/var registry + 1.14d offsets + extras/ structs
│   │       ├── hooks/          Inline / IAT hooks, realm injection, intercepts
│   │       ├── asm_thunks/     Hand-written ABI thunks
│   │       ├── console/        Port console host (window + GL + ImGui glue) + the Packets tab
│   │       └── packets/        1.14d packet classes + generated registry (docs/packet_log.md)
│   └── dlls/               One directory per frontend+backend combo (the injectable DLLs)
│       └── js-v8-lod114d/  d2bs.dll - DllMain + wiring; links runtime + lod114d + contract + core + utils
│           ├── dllmain.cpp     DLL entry point (Bridge::Init -> InstallAll -> runtime::Host::Initialize)
│           └── version.rc      DLL version resource
└── tests/
    └── runtime/            js_tests.exe - doctest suite (pathfinding) + fakes
```

### Build Targets

| Target | Type | Output | Contents |
|--------|------|--------|----------|
| **utils** | Static lib | `Release/utils.lib` | `src/utils/` - crypto, threading, stackwalker |
| **contract** | Static lib | `Release/contract.lib` | `src/contract/` - game interface headers (`game/*.h`) + framework-owned utilities + shared DTOs (`config/ProfileData.h`, `config/ScriptPaths.h`). The boundary both frontends and backends compile against. Depends on utils. |
| **core** | Static lib | `Release/core.lib` | `src/core/` - shared infra: config (AppConfig/Ini/CompatibilityFlags/Version/OptionParser), detour, speedhack, input, proxy. Depends on contract + utils. |
| **runtime** | Static lib | `Release/runtime.lib` | `src/runtime/` - JavaScript scripting frontend (api/, components/ - including navigation and the bot's background services). Depends on contract + core + utils + V8. Has unresolved game:: symbols. |
| **lod114d** | Static lib | `Release/lod114d.lib` | `src/backends/lod114d/` - 1.14d game backend implementing the contract (Win32 only). Depends on contract + core + utils. No frontend dependency. |
| **d2bs** | DLL | `Release/js-v8-lod114d/d2bs.dll` | `src/dlls/js-v8-lod114d/` - DllMain + version.rc. Links runtime + lod114d + contract + core + utils, resolves all symbols. |
| **js_tests** | Console EXE | `Release/js_tests.exe` | `tests/runtime/` - doctest tests with fake game layer |

### How Linking Works

```
utils.lib       <- fully resolved, standalone
     v
contract.lib    <- game interface headers (game/*.h) + shared DTOs. Depends on utils.
     v              (declares game::Unit::Pos() etc.; impl lives in a backend)
core.lib        <- config / speedhack / proxy. Depends on contract + utils.
     v
     +----------------------------+
     v                            v
runtime.lib                     lod114d.lib    <- frontend and backend are mutually blind:
(JS/V8 frontend)              (1.14d backend)   js has UNRESOLVED game:: symbols;
has UNRESOLVED game::         implements them    lod114d implements them and calls UP only
symbols; depends on          ; depends on        through the GameCallbacks function table
contract + core              contract + core
     v                            v
     +-------------+--------------+
                   v
               d2bs.dll   <- DllMain + wiring. Links runtime + lod114d +
                             contract + core + utils + v8_monolith.lib. LTO
                             inlines the thin game:: wrappers across all libs.
```

### Game Interface vs Implementation

The game abstraction is split across two directories:

- **`src/contract/game/`** - Interface headers plus two sources: `GameLock.cpp`, which only holds the two thread-local lock definitions that cannot be inline under LTO, and `Common.cpp`, the out-of-line shared helpers declared in `Common.h`. Defines the wrapper classes (`Unit`, `Room`, `Level`, etc.) with method declarations using opaque `void*` pointers. Part of `contract.lib`. No game-version-specific code. Both the frontend and the backend compile against it.

- **`src/backends/lod114d/game/`** - 1.14d implementation (12 `.cpp` files + internal headers like `RoomData.h` / `DrlgHelpers.h`). Part of `lod114d.lib`. The version-specific game-function/variable bindings, structs, and hooks live alongside it under `src/backends/lod114d/imports/` (typed import registry + per-DLL declarations), `src/backends/lod114d/imports/extras/` (structs not in D2MOO), `src/backends/lod114d/asm_thunks/`, and `src/backends/lod114d/hooks/`.

To add support for a different game version: create a new backend lib (a sibling of `backends/lod114d/`) with its own `game/` implementation and vcxproj, depending on `contract` + `core` + `utils`, then a DLL project under `dlls/` that links it with a chosen frontend. To add a different frontend (a non-JS scripting host, or a C-ABI bridge that re-exports the contract for other languages): create a sibling of `runtime/` over the same `contract` + `core`; `runtime/components/navigation/` and the service components depend on nothing engine-specific, so split them back out into their own library for the two frontends to share rather than copying them. Frontend and backend never reference each other - only the DLL projects do.

### Include Path Strategy

Each project has specific include directories that make cross-project includes work. `$(D2bsngRoot)` is the repository root (defined in `Directory.Build.props`), so the projects build from any solution that includes them, not only `d2bsng.slnx`:

| Project | Include Directories |
|---------|-------------------|
| **utils** | `$(ProjectDir)` ; `$(D2bsngRoot)src` |
| **contract** | `$(ProjectDir)` ; `$(D2bsngRoot)src` |
| **core** | `$(ProjectDir)` ; `$(D2bsngRoot)src\contract` ; `$(D2bsngRoot)src` |
| **runtime** | `$(ProjectDir)` ; `$(D2bsngRoot)src\contract` ; `$(D2bsngRoot)src\core` ; `$(D2bsngRoot)src` ; V8 include |
| **lod114d** (backend) | `$(D2bsngRoot)src\contract` ; `$(D2bsngRoot)src\core` ; `$(D2bsngRoot)src` ; `$(ProjectDir)` ; `$(ProjectDir)game` ; D2MOO include roots ; V8 include |
| **d2bs** (DLL) | `$(D2bsngRoot)src\runtime` ; `$(D2bsngRoot)src\contract` ; `$(D2bsngRoot)src\core` ; `$(D2bsngRoot)src\backends\lod114d` ; `$(D2bsngRoot)src` |
| **js_tests** | `$(ProjectDir)fakes\shims` ; `$(D2bsngRoot)src\contract` ; `$(D2bsngRoot)src\core` ; `$(D2bsngRoot)src\runtime` ; `$(D2bsngRoot)src` ; `$(ProjectDir)` |

All includes use project-root-relative paths - never use relative paths like `../`:
```cpp
#include "game/Unit.h"                    // Interface header (from contract)
#include "api/core/Class.h"             // Frontend internal (js)
#include "config/AppConfig.h"             // Config (from core)
#include "config/ProfileData.h"           // Shared DTO (from contract)
#include "components/navigation/Pathfinder.h"  // Frontend component (from runtime)
#include "utils/utils.h"                  // Cross-project utils include
#include "RoomData.h"                     // Same-dir include (in backends/lod114d/game/)
```

Same-directory includes use quotes without path: `#include "ClassRegistry.h"`

### Load-bearing includes (do not strip in "unused include" cleanups)

Some `#include`s name no symbol directly in the including file yet are required
to compile or link it. A "remove unused includes" pass (ReSharper's unused-include
cleanup, clang-tidy IWYU, etc.) cannot see why they are needed and will strip
them, breaking the build in non-obvious ways. When an include is genuinely
load-bearing but looks unused, guard it with a suppression comment on the line
directly above it:

```cpp
// ReSharper disable once CppUnusedIncludeDirective
#include "D2MOOConfig.h"
```

The recurring categories in this codebase:

- **Macro-configuration headers.** `imports/D2MOOConfig.h` defines the
  `*_DLL_DECL` macros (`STORM_DLL_DECL`, `D2COMMON_DLL_DECL`, ...) and the D2
  version-selection macros that the vendored D2MOO headers expand. Every
  `imports/*.h` that transitively pulls in a D2MOO header includes it first
  (above `ImportTypes.h`); without it you get `unknown type name 'STORM_DLL_DECL'`.
  It names no symbol used by the including header, so it always looks unused.
- **Macro-driven implementation.** `tests/runtime/test_main.cpp` is the one TU
  that defines `DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN` and then includes
  `<doctest/doctest.h>`; that include is what emits doctest's runner, registry,
  and `main()`. Drop it and every test file's static registrar fails to link
  (`undefined symbol: doctest::detail::TestCase::operator*`).
- **Complete type for an out-of-line defaulted dtor/ctor.** A `.cpp` that defines
  `= default` ctor/dtor for a class holding `std::unique_ptr<T>` of a
  forward-declared `T` must include `T`'s full definition (e.g. `AppConfig.cpp`
  includes `ConfigStore.h`) - the implicit `~unique_ptr` instantiation needs the
  complete type. The include looks unused because no member of `T` is named in
  the `.cpp`. (See also the unique_ptr entry under "Common clang-tidy Pitfalls".)
- **Transitive type providers (fix by IWYU, not by re-adding to the intermediary).**
  When a header stops handing a type to a transitive consumer, add the include to
  the file that actually uses the type rather than restoring it in the
  intermediary. Example: `GameHelpers.cpp` dereferences `D2InventoryGridInfoStrc`
  (`entry->layout->...`), whose full definition lives in `DataTbls/InvTbls.h`;
  `D2Common.h` only forwards `D2Inventory.h` (a forward declaration of that type),
  so the consumer includes `InvTbls.h` directly. Do not re-add such an include to
  a header that does not use the type - that re-introduces the redundancy the
  cleanup removed. (Conversely, `D2Constants.h` / `LevelsTbls.h` / `ObjectsTbls.h`
  / `D2BitManip.h` are correctly reached through `D2Common.h`, which includes and
  uses them, so their removal from other files is fine.)
- **Inline definitions split from their declaration.** `game/Finders.h` holds the
  inline bodies of the handle classes' `Find*` / `Get*` methods, while the
  declarations live in `Unit.h` / `Control.h` / `Level.h` / `Party.h`. A `.cpp`
  that calls one of these compiles against the declaration alone, so the call site
  looks like it needs only the handle header - but without `Finders.h` the inline
  body is emitted in no TU and you get a link-time `undefined symbol` (e.g.
  `Control::Find`, `Unit::FindFirst`, `Level::GetPresetUnits`). Any TU that calls
  a `Finders.h` method must include it.

After any unused-include cleanup, build both the DLL (`build.ps1 Release`) and the
tests (`build.ps1 test`) - the compiler and linker are the only reliable check
that a stripped include was actually unused.

### Dependency Rules

These are the intended dependencies. A few deliberate exceptions are noted inline - each one lets a layer reuse an existing type or helper instead of duplicating it, which is the cheaper trade-off than the indirection that removing the edge would require.

- **utils/** depends on: standard library, Windows headers, third-party libs (spdlog, stackwalker).
- **contract/** (the boundary) depends on: utils + standard library only. NEVER on core, the frontend, V8, or any backend. Holds the game interface (`game/*.h`), the framework-owned utilities (Finders/GameLock/GameThread/HandleCache/Types), the shared DTOs (`config/ProfileData.h`, `config/ScriptPaths.h`) and the host hooks (`host/Host.h`, defined per executable - see docs/host_hooks.md). `game/Menu.h` includes `config/ProfileData.h` (same project) so `Login()` takes the profile struct by const-ref.
- **core/** (shared infra) depends on: contract + utils. Holds config (AppConfig/Ini/CompatibilityFlags/Version/OptionParser), detour (the Detours slot/batch API every hook in the tree goes through), speedhack, proxy (SOCKS5 hook), http (the WinHTTP request engine, which takes the proxy bypass), input (the game-window input hook). NEVER on the frontend or a backend.
- **runtime/** (JavaScript frontend) depends on: contract + core + utils + V8. Reaches the game only through `game::` contract symbols (resolved at the DLL link) and pushes its hooks down through the `GameCallbacks` table; it NEVER references a concrete backend.
  - **runtime/api/** depends on: contract (game/ interface + DTOs), core, components/, utils/, V8.
  - **runtime/components/** depends on: contract, core, utils/, V8. Exception: `components/script/` includes `api/` - the script engine is the JS-API composition root (it owns V8 isolate setup and registers the `api/` ClassRegistry + globals), and a few components reuse `api::convert`.
  - **runtime/components/navigation/** (map algorithms) depends on: **contract + utils, and nothing else**. Not core, not another component, not `api/`, not V8 or any other engine header - the `#include` list is `game/*`, `utils/*` and the standard library. It holds the derived, game-version-agnostic algorithms over the contract's primitives: the A* pathfinder and the level-exit finder (`navigation::GetExits` + `ExitInfo`). Anything that needs a setting, a log sink, a script callback or an engine value belongs in the component that calls it. The test project compiles `Pathfinder.cpp` without V8 or the rest of the frontend on its include path, which keeps the rule honest.
  - **The service components** - `analytics/`, `characterstate/`, `dde/`, `profile/`, `update/` - depend on: contract + core + utils. They are the bot's own background features - anonymous analytics, the character-state snapshot sent to the D2BotNG manager, the DDE service, profile lookup/switching, and the GitHub-release update checker. None is frame-driven or script-driven, and none names an engine type: they never include `api/`, V8, or the script / engine / console components. `Host` starts and stops them.
- **backends/lod114d/** (1.14d backend) depends on: contract + core + utils, plus sibling port headers (imports/, hooks/, asm_thunks/). Implements the `game::` contract symbols and calls UP into the frontend ONLY through the `GameCallbacks` pointers it is handed at init (`hooks::GetActiveCallbacks()`). NEVER on the frontend, api/, or V8. Config reads go through `core`; console output and rendering go through the `onConsoleMessage` / `onConsoleDrawFrame` callbacks.
- **dlls/js-v8-lod114d/** (DLL) depends on: runtime + lod114d + contract + core + utils. The only project that sees both a frontend and a backend; owns `DllMain` and the bring-up wiring.

### Key Design Decisions

- **Platform**: the 1.14d backend and `d2bs.dll` are Win32, because the game is 32-bit. `utils`, `contract`, `core` and `runtime` carry no game-version-specific code and build for both Win32 and x64, so a 64-bit target can reuse them; the test project is Win32.
- **ClangCL compiler**: Uses LLVM/Clang with MSVC compatibility
- **Static linking**: VCPKG dependencies and CRT statically linked (MT/MTd runtime)
- **C++23**: Uses latest C++ standard
- **LTO enabled**: the projects set `WholeProgramOptimization=true` in Release, and `Directory.Build.props` turns that into `-flto` for clang-cl (the ClangCL toolset ignores the property on its own), so objects are bitcode and lld-link optimises the whole program - wrapper methods inline across TUs and static libs.
- **Parallel builds**: `Directory.Build.props` sets `MultiProcessorCompilation` for every project and `build.ps1` passes MSBuild `-m`, so sources compile across all cores and independent projects (lod114d, js, js_tests) build concurrently; `EnforceProcessCountAcrossBuilds` caps the total compiler process count at the core count.

### Dependencies (via VCPKG)

Single `vcpkg.json` at solution root, shared by all main projects:
- spdlog + fmt: Logging
- stackwalker: Stack traces (DbgHelp-backed; reads PDB symbols)
- sqlite3: Database support
- detours: Microsoft Detours - function hooking
- imgui (opengl2 + win32 bindings): dev console UI

V8 (JavaScript engine) is not a vcpkg dependency, and none of it is in the repository. The `FetchV8` target in `Directory.Build.props` (which declares the version, repo and asset name) downloads one published archive and unpacks its headers *and* monolith into `dependencies/v8/$(V8Version)/$(V8Arch)-$(V8Flavor)/` (`x86` or `x64` after the platform), before anything compiles against them - only when that directory is absent, and only for the platform and configuration being built. The directory is the unit: the archive is extracted to a staging sibling and renamed into place in one move, so it is either complete or not there. Both the include path and the library path are derived from `$(V8Version)`, so a version bump repoints every path and re-fetches rather than silently reusing the old library. Projects opt in with `<V8Required>true</V8Required>` (js, lod114d, d2bs); `js_tests` does not, so it fetches nothing. `build.ps1 deps` runs just that target.

The test project (`tests/runtime/`) has its own `vcpkg.json` with just `doctest` (header-only test framework).

## Game Abstraction Layer

The game layer decouples the JS API from direct game memory access, enabling multi-version support.

### Design Principles

1. **No V8 dependency**: The game interface uses only standard C++ types. No V8 headers, no API layer headers.
2. **Thin wrappers**: Each wrapper class is `sizeof(void*)` - one pointer, no vtable. Zero overhead with LTO.
3. **Gaps marked with TODO**: Methods read live game state; the few unimplemented spots are marked `TODO(implement)` with comments describing what is needed.
4. **Opaque pointers**: Wrappers hold a single `void*`. The framework interface stays game-version-agnostic; typed D2MOO structs are used only inside the implementation layer (`src/backends/lod114d/`), never at the framework boundary.

### File Organization

`src/contract/game/` hosts **two kinds** of headers (plus the shared DTOs in `src/contract/config/` - `ProfileData.h`, `ScriptPaths.h`):

1. **Abstraction interfaces** - declarations implemented per-game under `src/backends/lod114d/game/` (or future ports like 1.13c, D2R). Port authors must provide `.cpp` files for these: `Unit.h`, `Room.h`, `Level.h`, `Party.h`, `Control.h`, `Sprite.h`, `Menu.h`, `Console.h`, `Bridge.h`, `GameCallbacks.h`, and the game-specific declarations in `GameHelpers.h`.

2. **Shared utilities** - fully implemented in `contract` (header-only / inline, or out of line in `Common.cpp`), operate on the interfaces above, have no game-specific counterpart. Port authors implement nothing here; they get these for free: `Finders.h`, `Common.h`, `Types.h`, `HandleCache.h`, `GameLock.h`, `GameThread.h`, `Constants.h`.

Within each handle header (`Unit.h`, `Room.h`, etc.), a comment separator marks the bucket-1 (game-impl required) and bucket-2 (framework-impl, inline in `Finders.h` or out of line in `Common.cpp`) sections of the class.

**Interface** (`src/contract/game/`):

| File | Purpose |
|------|---------|
| `Bridge.h` | Static `Init()`/`Shutdown()` interface |
| `Unit.h` | `game::Unit` wrapper - 80+ methods covering all unit operations |
| `Room.h` | `game::Room` wrapper (Room2/D2DrlgRoomStrc) |
| `Level.h` | `game::Level` wrapper (D2DrlgLevelStrc) |
| `Control.h` | `game::Control` wrapper (D2WinControlStrc) |
| `Party.h` | `game::Party` wrapper (D2RosterUnitStrc) |
| `Sprite.h` | `game::Sprite` wrapper |
| `Menu.h` | Out-of-game menu state classification + OOG actions (Login, CreateGame, ...) |
| `Console.h` | Port-chosen `console::OnMessage` sink + color-code split helpers |
| `GameHelpers.h` | Free functions: game state queries, drawing, network, trade, OOG actions |
| `GameCallbacks.h` | Function pointer struct for game -> framework event callbacks |
| `Finders.h` | Framework-owned filtered searches / composed walks (inline method defs on handle classes) |
| `Common.h` | Shared game-version-agnostic helpers that are not finders - data-table compositions (`PricingNpcClassId`, `IsWaypointLevel`, `SkillNameStringId`) and composed handle methods (`Unit::Prefix` / `Prefixes` ...); defined out of line in `Common.cpp` |
| `Types.h` | Shared 2D geometric primitives (`Point`, `Position`, `Size`) |
| `HandleCache.h` | Per-frame pointer cache for identity-based handles |
| `GameLock.h` | `GameReadLock` / `GameWriteLock` primitives |
| `GameThread.h` | `GameThread::Execute()` - post work to game thread |
| `Constants.h` | Game-layer shared constants / enums |

**Implementation** (`src/backends/lod114d/game/` - 1.14d specific):

| File | Purpose |
|------|---------|
| `game/*.cpp` | Implementations of all interface methods |
| `imports/ImportTypes.h` | Typed import registry: `GameFunc<Cc,Sig>` / `GameVar<T>`, resolved against the module base in `Bridge::Init()` |
| `imports/*.h` (D2Client, D2Common, D2Game, D2Win, ...) | Per-DLL game function / variable declarations with their 1.14d offsets |
| `imports/extras/*.h` | Game structs NOT in D2MOO, with `static_assert` size checks |
| `imports/D2MOOConfig.h` | Selects the 1.14d D2MOO build |
| `asm_thunks/*`, `hooks/*` | Hand-written ABI thunks and inline / IAT hooks |

### Framework vs Game Separation

| Belongs in backends/lod114d/game/ (impl) | Belongs in core/config/ | Belongs in js frontend |
|---|---|---|
| Game memory reads (ping, fps, unit stats) | Bot settings (chickenHp, blockKeys) | Console UI (ShowConsole, HideConsole) |
| Game function calls (draw, click, trade) | Profile name | Skill name tables (Game_Skills[]) |
| Game UI controls (findControl, clickControl) | Script base path | IPC (SendCopyData) |
| OOG actions (login, createGame via controls) | | Timers/events (setTimeout, addEventListener) |
| Coordinate transforms (ScreenToAutomap) | | Profile management (addProfile, d2bs.ini) |

### TODO Tag Convention

| Tag | Location | Meaning |
|-----|----------|---------|
| `TODO(implement)` | (any) | Functionality not yet implemented (none at present) |

## Reference Implementation

The `reference/d2bs/` directory contains the original d2bs implementation (SpiderMonkey-based) used for cross-referencing when implementing the V8 API. Key files:

- `JS*.cpp` / `JS*.h` - JavaScript API implementations (JSUnit, JSControl, JSFile, etc.)
- `D2Structs.h` - Game structure definitions
- `D2Ptrs.h` - Game function pointers and offsets (source of truth for `Offsets.h`)
- `D2Helpers.cpp` - Helper functions (GameReady, SetSkill, GetSkill, etc.)
- `Constants.h` - Game constants and enums
- `JSGlobalFuncs.h` - Master function registration table

When implementing functionality marked with `TODO(implement)`, reference the corresponding file for the original implementation logic.

**Don't silently "fix" reference quirks scripts work around.** Some reference behaviors are genuinely buggy, but existing JS scripts can compensate for them, so quietly changing one can break the bots. Default to preserving the reference behavior with a comment explaining the quirk, and treat any deliberate fix as a JS API change requiring explicit sign-off.

## Code Style Conventions

### ASCII for text the dev console renders

The dev console renders via ImGui's default font (basic Latin only), so any string that reaches it - log messages, on-screen / drawn text, and console UI labels - must be plain ASCII; em-dashes (U+2014), en-dashes (U+2013), curly quotes (U+2018/U+2019/U+201C/U+201D), and other non-ASCII glyphs render as missing-glyph boxes and clip the surrounding line. Use a plain ASCII hyphen `-` for em/en dashes and straight quotes `'` / `"` for curly ones in those runtime strings.

That rendering limit is the ONLY reason for the rule, so it does not apply to text ImGui never shows: source comments, documentation, Markdown, and tooling scripts may use non-ASCII where it helps. ASCII is a reasonable default for commit messages and PR/reply bodies but is not required there.

### No migration / history comments

The codebase has not been released. Do not leave comments describing what was renamed, what moved, what replaced what, or "this used to be X" - nobody needed the old symbol, nobody will search for it. Just delete the old thing and write the new thing.

**Bad:**
```cpp
// === Console ===
// Port contract moved to a dedicated header (src/contract/game/Console.h)
// and implementation file (src/backends/lod114d/game/Console.cpp). Not redeclared here.
```

**Bad:**
```cpp
// Replaces the previous low-level game::SendKeyPress(msg, key, extra).
void SendKey(uint32_t key);
```

**Good:** no comment at all (or a comment that describes what the current thing *is*, not what it *used to be*).

The same applies to the doc strings: don't mention that `Message` "was previously called X" or that `SplitByColor` "used to live in framework/components/". Current behavior only.

### Comment only when it adds meaning

Add a comment only when it explains something the code cannot say on its own - a non-obvious *why*, a subtle invariant, a gotcha, a pointer to an external source. A comment that restates what the code plainly does is noise.

In particular, when asked to do X, do not add or rewrite comments that narrate X. That the change implements the request is obvious from the code and the diff; a comment announcing it just outlives the request and clutters the next reader's view. Comment for the next reader, not for the task you were handed.

**Bad** (asked to "shift the banner left and show the available version" - the comments narrate exactly the request):
```cpp
// Shift the version banner left to make room for the notice.
const game::Point bannerPos{.x = noticePos.x - spaceWidth - bannerWidth, .y = baselineY};
// Draw the available-version notice on the right.
game::DrawGameText(noticeText, noticePos, NOTICE_COLOR, BANNER_FONT);
```

**Good** (no comment where the code speaks for itself; a comment only where it earns its place):
```cpp
// D2 draws text up from the baseline, so the last row keeps glyphs on-screen.
const int32_t baselineY = static_cast<int32_t>(screen.height) - 1;
```

### Redundant qualifiers, casts, access specifiers, and includes

Write the minimal form. Cleanups (including ReSharper) routinely strip these, so
writing them minimal up front makes a cleanup a no-op rather than a diff.

- **Namespace qualifiers.** Qualify only as far as name lookup needs from the
  current scope. Inside `namespace d2bs::runtime::api`, write `game::Unit`, not
  `d2bs::game::Unit`; inside a member of `d2bs::game::Control`, write `FromPtr`,
  not `Control::FromPtr`. Reach for a fully-qualified name only to disambiguate.
- **Casts.** Drop a `static_cast<T>(x)` when `x` is already a `T` or converts to
  one implicitly without narrowing - `DWORD n = request.body.size();`, not
  `static_cast<DWORD>(request.body.size())`; a single cast, not nested casts that
  funnel the same value through (`static_cast<unsigned char>(*p)` when assigning to
  a `wchar_t`, not `static_cast<wchar_t>(static_cast<unsigned char>(*p))`). Keep a
  cast that marks a real narrowing or a signed/unsigned flip the reader should see,
  or that a clang-tidy check requires - e.g. `static_cast<void*>` on a multi-level
  pointer (`const uint8_t**`) passed to `memcpy`, which
  `bugprone-multi-level-implicit-pointer-conversion` rejects when left implicit.
  Such a cast looks redundant to the compiler and to ReSharper but is not; guard it
  against re-removal with `// ReSharper disable once CppRedundantCastExpression`.
- **Access specifiers.** Drop a redundant access label: a leading `private:` in a
  `class` (already private) or `public:` in a `struct` (already public), and any
  later label that repeats the current access.
- **Includes.** Remove genuinely unused includes - but an include that is needed
  for macros, linkage, an inline definition, or a complete type yet names no symbol
  in the file is *load-bearing*: keep it and guard it with
  `// ReSharper disable once CppUnusedIncludeDirective`. See "Load-bearing includes"
  under Include Path Strategy.

### Constants: look for the existing one before declaring a new one

Most game magic numbers are already named somewhere. Search before you type a
literal, in this order:

1. **The header that owns the value.** In a backend, D2MOO is the source of truth:
   `D2Constants.h` (`D2C_UIvars` - `UI_CUBE`, `UI_NPCSHOP`, ...), `D2StatList.h`
   (`D2C_ItemStats` - `STAT_HITPOINTS`, `STAT_STATPTS`, ...), `Units/Units.h`
   (`D2C_UnitTypes`), `D2Monsters.h` (`D2C_MonTypeFlags`). Most are already in scope
   through `imports/D2Common.h`. Platform values likewise: `WM_LBUTTONDOWN`, not `0x201`.
2. **`src/contract/game/`** - `Constants.h` and the enums in `Types.h` (`UnitType`,
   `Stat`, `State`, `Skill`, `StatListFlags`, `ItemLocation`, ...). The frontend and the
   contract cannot see D2MOO, so these mirror the values the JS API needs; use them there
   instead of re-typing the literal. A backend takes the contract enum in its typed
   imports and `static_assert`s it against D2MOO's constant where the two meet.
3. **The backend's shared headers** - e.g. `SUBTILE_SCALE` in
   `backends/lod114d/game/DrlgHelpers.h`.

When a value genuinely has to be restated, derive it from the canonical definition
rather than repeating the literal:

```cpp
constexpr uint32_t UNIT_TYPE_NPC = UNIT_MONSTER;
```

**Scope it to its use.** A constant used by one function lives in that function, declared
next to its first use. One used by several functions of a file stays in that file's
anonymous namespace - no shared header, no namespace qualification at the call site.
Promote it further only when a second file needs the same value, and then delete every
copy. Large lookup tables, and constants whose address must outlive the call, keep file
scope even when one function reads them.

### Enum names

Every enumeration defined at namespace scope in a `src/` header prints by name: pass
the value straight to `std::format` / `std::format_to` or an spdlog / fmt call, or call
`EnumName(value)` (found by argument-dependent lookup - no qualifier) where a
`std::string` is needed. Don't write a switch or a lookup table for it, and don't
`static_cast` an enum to print it unless you want the number.

The names come from `scripts/gen_enum_names.py`, which parses the headers with libclang
and writes one checked-in pair per project at its root, named after it
(`contract/ContractEnumNames.h` / `.cpp`): the header forward-declares the project's
enumerations and declares their `EnumName` / `format_as`, the `.cpp` holds the name
tables. It adds the pair's include to every header that defines an enumeration and
lists the pair in the `.vcxproj`; `.gitattributes` marks the pairs generated, so GitHub
collapses them in diffs. The shared lookup and the `std::formatter` live in
`utils/EnumNaming.h`.
An enumeration marked `/// @flags` (the same marker the API docs read) also gets `constexpr`
`|`, `&`, `^`, `~`, `|=`, `&=`, `^=` and `HasFlag(value, flag)` (every bit of `flag`) /
`HasAnyFlag(value, flag)`, in its own namespace so argument-dependent lookup finds them; they
forward to `utils/EnumFlags.h`. A flag set so stays its enumeration type - test bits with
`HasFlag`, not `std::to_underlying(a) & std::to_underlying(b)`. Only scoped enumerations may
be marked (operators on an unscoped one would change what existing expressions mean).
**Rerun the script after adding, removing or changing an enumeration** (`pip install
libclang` once); CI's `--check` fails otherwise. A repository that builds its own
projects against this one generates their pairs with the same script: `--src <dir>` names
its project directories in place of `src/`, and `--define Name=<dir>` resolves a `$(Name)`
property of its own in their include directories. A covered enumeration must be
forward-declarable - scoped, or unscoped with a fixed underlying type - and that type
must be a builtin or standard integer type. Enumerations nested in a class or declared
in a `.cpp` get no names.

### Namespaces

A namespace says where its code lives: **`d2bs::<project>::<subdirectory>`**, where the
project is the library (`utils`, `core`, `runtime`, `lod114d`, ...) and the subdirectory is
the directory under the project root holding the file.

| Code in | Namespace |
|---|---|
| `src/core/config/` | `d2bs::core::config` |
| `src/runtime/components/profile/` | `d2bs::runtime::profile` |
| `src/runtime/api/classes/` | `d2bs::runtime::api::classes` |
| `src/backends/lod114d/imports/extras/` | `d2bs::lod114d::imports::extras` |
| a project's root (`utils/Profiling.h`, `runtime/components/Host.h`) | `d2bs::utils`, `d2bs::runtime` |

- **Grouping directories don't appear.** The frontend's `components/` only groups its
  components, so `components/profile/` is `runtime::profile`, not
  `runtime::components::profile`. A backend is named by its own directory
  (`lod114d`), never by `backends/`.
- **The contract is the exception.** It is the vocabulary every project shares, so it keeps
  short names: `d2bs::game` (`game/`), `d2bs::config` (`config/`) and `d2bs::host` (`host/`). A backend's `game/`
  directory is its implementation of that contract, so it is `d2bs::game` as well - the member
  definitions (`game::Unit::Pos`) have to be, and the helpers beside them serve only those
  (`game::plugy`, `game::RoomDataGuard`). A contract function implemented elsewhere in a
  backend (`game::GetRealms` in `hooks/`) is `d2bs::game` too; every other directory of a
  backend follows the rule (`d2bs::lod114d::imports`, `d2bs::lod114d::hooks`).
- **Deeper is fine, shallower is not.** A directory may split its code into sub-namespaces
  named for what they hold (`api::convert`, `navigation::collision`, `console::theme`); code
  never sits in a parent's namespace (a component's types go in `d2bs::runtime::script`, not
  `d2bs::runtime` or bare `d2bs`).
- **File-local code** goes in an anonymous namespace; header-private helpers in a nested
  `detail`.
- **Qualify minimally** from where you are (see "Redundant qualifiers" above): inside `d2bs::runtime::gameloop`,
  write `profile::Switch`, not `runtime::profile::Switch`; from another project, `runtime::`
  is as far as lookup needs.

### Naming

- **Methods/Functions**: PascalCase (e.g., `Start()`, `GetState()`, `RemoveAllForIsolate()`)
- **Local variables**: camelCase (e.g., `stackTrace`, `threadId`, `codePage`)
- **Function parameters**: camelCase (e.g., `threadId`, `codePage`)
- **Private class members**: trailing underscore (e.g., `path_`, `mutex_`, `isolate_`)
- **Public struct members**: no underscore (e.g., `x`, `width`, `isVisible`)
- **Singletons**: `Instance()` method (e.g., `ScriptEngine::Instance()`)
- **Boolean variables**: `isX` or `hasX` prefix (e.g., `isOpen`, `hasRow`, `isConnected`)
- **Constants**: UPPER_SNAKE_CASE for macros and constexpr (e.g., `D2BS_VERSION`)

#### Method prefix convention

Game-layer handle methods follow a three-bucket prefix convention that signals *what kind of operation* the method performs:

- **(bare)**: identity lookups, static factories, data reads - `Unit::Find(id)`, `Unit::Player()`, `Pos()`, `Name()`
- **`Get`**: iteration primitives, bulk collects, and resolved-reference reads (dispatch internally then resolve to a handle) - `GetFirstItem()`, `GetNextInGame()`, `GetItems()`, `GetPresetUnits(...)`, `GetOwner()`, `GetMerc()`
- **`Find`**: filtered search / composed walk - `FindFirst`, `FindNext`, `FindInvItem`, `FindRoomAt`

### Integer Types

Use sized integer types from `<cstdint>` instead of unsized types:
- Use `int32_t`, `int64_t` instead of `int`, `long`
- Use `uint32_t`, `uint64_t` instead of `unsigned int`, `unsigned long`
- Use `size_t` for sizes and indices when interfacing with STL
- Exceptions: V8 API callbacks may require `int` in their signatures

### Arrays

Use `std::array` instead of C-style arrays. This applies everywhere including game structs in `src/backends/lod114d/imports/extras/` - `std::array` has identical memory layout to C arrays (`sizeof(std::array<T,N>) == sizeof(T[N])`) so binary compatibility is preserved. All struct sizes are verified by `static_assert`.

### Globals and Static Members

Use `inline` for any variable defined in a header to avoid ODR violations across translation units. No performance penalty - `inline` is purely a linkage directive:
```cpp
// Class static members - inline static in the header
class Foo {
    inline static std::jthread thread_;
    inline static int32_t counter_ = 0;
};

// Non-member globals in headers - inline prevents duplicate symbols
inline uint32_t* Ping = nullptr;
```

### V8 Value Creation

Prefer `api::convert::ToJS(isolate, value)` over direct V8 factory calls (`v8::String::NewFromUtf8`, `v8::Integer::New`, `v8::Number::New`, `v8::Boolean::New`). `ToJS` provides consistent error handling and supports: `const char*`, `std::string`, `std::string_view`, `std::filesystem::path`, `int32_t`, `uint32_t`, `double`, `bool`. Also has overloads for `Point` / `Position` / `Size` that emit `{x, y}` / `{width, height}` v8 objects.

### Geometric Primitives

The shared 2D types live in `src/contract/game/Types.h`:
- `Point { int32_t x, y; }` - signed; map / pathfinder / drawing coords
- `PointF { float x, y; }` - fractional; draw-call positions and precise unit positions (`Unit::PrecisePos()`; a `Point` converts to it implicitly, `ToPoint()` floors back)
- `Position { uint32_t x, y; }` - unsigned; game grid / world coords
- `Size { uint32_t width, height; }` - unsigned dimensions
- `Rect { Position origin; Size size; }` - rectangle with `Contains(Point/Position)` overloads

All of them default-construct to zero (default member initializers) and provide `operator==` (defaulted).

**Rectangle-shaped game types (`Room`, `Level`, `Control`) expose a single `Bounds()` accessor** returning `Rect`, not separate `Pos()` / `Size()` methods. One resolve per call, and callers use `r.origin` / `r.size` directly (no `Rect::Pos()` wrapper). Point-shaped types (`Unit`, `Party`) keep `Pos()`.

**Use the `::Zero` constants for explicit zero values** - clearer than `Point{}` / `{.x = 0, .y = 0}`:
```cpp
// Good
auto p = extract::Point(args, 0).value_or(d2bs::game::Point::Zero);
return d2bs::game::Position::Zero;

// Avoid
auto p = extract::Point(args, 0).value_or(d2bs::game::Point{});
return {.x = 0, .y = 0};
```

**Use the operators for arithmetic** - `Point` has `operator+/-`; `Position` has `operator+/-` (Point is signed, Position is unsigned - caller responsible for not underflowing Position):
```cpp
// Good
auto offset = roomPos - grid.rect.origin;
Point np = cur + dir;

// Avoid
auto offsetX = roomPos.x - grid.rect.origin.x;
auto offsetY = roomPos.y - grid.rect.origin.y;
Point np{.x = cur.x + dir.x, .y = cur.y + dir.y};
```

**Use the conversion methods** between Point and Position rather than manual `static_cast` pairs:
```cpp
// Good
auto p = unit.Pos().ToPoint();              // Position -> Point (signed)
auto pos = p.ToPosition();                  // Point -> Position (after non-negative guard)

// Avoid
Point p{.x = static_cast<int32_t>(unit.Pos().x), .y = static_cast<int32_t>(unit.Pos().y)};
Position pos{.x = static_cast<uint32_t>(p.x), .y = static_cast<uint32_t>(p.y)};
```

**Use `Size::Area()` for `width * height`** - handles the cast to `size_t` correctly:
```cpp
// Good
data.resize(size.Area(), fill);

// Avoid
data.resize(static_cast<size_t>(size.width) * size.height, fill);
```

### V8 Class Bindings

All classes use `ClassBase<T>` CRTP pattern with inline lambdas:

```cpp
class JSExample : public ClassBase<JSExample, ExampleData> {
public:
    static constexpr std::string_view ClassName = "Example";
    V8_CLASS_NOT_CONSTRUCTABLE(Example)  // or provide New()
    static void ConfigureTemplate(v8::Isolate* isolate, v8::Local<v8::FunctionTemplate> tpl);
};
```

**Method/Property registration** uses `+[]` lambdas:
```cpp
Method(isolate, proto, "methodName", +[](const v8::FunctionCallbackInfo<v8::Value>& args) { ... });
Property(isolate, inst, "propName", +[](v8::Local<v8::Name>, const v8::PropertyCallbackInfo<v8::Value>& info) { ... });
```

### Class Ownership Model

Every wrapper's native lives in a cell on the isolate's C++ heap (cppgc), attached with `v8::Object::Wrap`; `Unwrap` finds it by the cell's class tag. There are no internal fields and no weak handles.

| Category | Classes | Cell | Constructor |
|----------|---------|------|-------------|
| Game Data | Room, Party, Unit, Area, Exit, PresetUnit, Control, StashTab | Owns the handle / value (`CreateInstance`) | NOT_CONSTRUCTABLE |
| Script-Owned | File, Directory, SQLite, DBStatement, Profile, Socket, Sandbox, Script | Owns the native (`CreateInstance`, or `Attach` in a constructor) | Factory/CONSTRUCTABLE |
| Static namespaces | FileTools, HttpClient, Compatibility, TxtTables | None (never instantiated) | NOT_CONSTRUCTABLE |
| Screen Hooks | Frame, Box, Line, Text, Image | Borrowed (`Borrow`; owned by the script's DrawableRegistry, which clears the cell when it drops the drawable) | CONSTRUCTABLE |

An owned cell's native is destroyed when cppgc sweeps the dead cell: on the script thread between tasks, inside a V8 garbage collection (which finishes cppgc's sweep first), inside any wrapper allocation (`MakeGarbageCollected` sweeps to make room), or at isolate disposal, where the C++ heap is detached from the torn-down isolate and finalized on whichever thread drops the last isolate reference. (The concurrent sweeper hands every object with a destructor back to the heap's thread, so it never runs one.) So a native's destructor must not call into V8 - no handles, `HandleScope`s, `Get()`, allocation or script: V8 is mid-collection, mid-allocation or gone - and must not take a game lock or read game state: it runs at a point no binding chose, possibly on a non-script thread, where blocking on the lock would block the GC or the teardown. Its `v8::TracedReference` members need no cleanup: they have no destructor, and V8 reclaims a dead holder's nodes itself (`Reset()` there is tolerated but pointless). Dead cells are destroyed in no defined order, so a native reaches another only through a link both destructors clear, whichever runs first (DBStatement / SQLite). Where live code can still follow that link before the sweep reaches the dying side - `SQLite.statements` walking its statement set - the dying side also leaves it in a `PreFinalize`, which runs in the GC pause before any destructor and may touch other cells, but must not allocate or call into V8.

A native that holds V8 values keeps them in `v8::TracedReference` members and defines `void Trace(cppgc::Visitor*) const`. A native that owns a resource is constructed in place from it and is neither copyable nor movable.

### Game Thread Safety

Game types are identity-based handles with per-frame pointer caching (`HandleCache`). See `docs/game_thread_safety.md` for full details.

- **GameReadLock** - the one read lock; shared and recursive, scripts never block each other. `ResolvePtr()` takes none and asserts (debug) that the caller holds the game lock; a backend accessor reads through `Resolved<T>` (`HandleCache.h`), which takes the lock before the resolve and holds it for its lifetime. V8 callbacks that iterate game data or do multi-step traversals hold one `game::GameReadLock` across the whole walk - taken right before the first game read (after argument checks) and released after the last, with V8 value creation outside it where that is easy.
- **LockedHandle** - for the game handle natives (Unit, Room, Level/Area, Party, Control, StashTab; the `GameHandle` concept in `api/core/LockedHandle.h`), `ClassBase::Unwrap` returns a `LockedHandle<T>` that holds a `GameReadLock` for its lifetime, so a binding's `if (!data || !*data)` and its `data->...` reads see one game state. Other classes still get a raw pointer. While one is alive: convert V8 arguments before it, never run script or wait (`WaitForGameReady` goes first; waiting actions such as `Move` / `Click` / `Reveal` run on a copy of the handle after the guard's scope), and build large arrays and instances after it.
- **GameWriteLock** - game thread only. Held continuously across the frame body; released during `GameLoop::OnSleep`'s drain loop in `idleSleepInterval` slices so script readers can acquire `GameReadLock`, then reacquired before returning to the game's frame work. Bootstrap via `firstSleep_` first-tick handling.
- **GameThread::Execute()** - post work to game thread from scripts. For menu operations requiring game thread (login, createGame, etc.).

When implementing stubs: read through `const auto u = Resolve<D2UnitStrc>();` (not `ResolvePtr()`; `u->field` for members, `u` itself where a game function wants the raw pointer), and end its scope before any `GameThread::Execute` / `PollUntil` / sleep - a lock-releasing wait invalidates it (debug builds assert via the release epoch), so re-resolve after the wait or inside posted work. Validity tests and static factories that read game memory hold an explicit `GameReadLock guard;`. Iterating game linked lists or mutating game state needs a `GameReadLock` across the walk. Menu UI operations need `GameThread::Execute()`.

### Game Abstraction Patterns

**JS API -> Game Layer delegation:**
```cpp
// Property getter pattern: the LockedHandle keeps the test and the read in one lock
const auto data = Unwrap(info.GetIsolate(), info.Holder());
if (!data || !*data) return;
info.GetReturnValue().Set(data->Pos().x);

// Method that allocates or waits: copy out under the guard, then work outside it
game::Unit unit;
{
    const auto data = Unwrap(args.GetIsolate(), args.This());
    if (!data || !*data) return;
    unit = *data;
}
unit.Move(target);

// Method with WaitForGameReady
if (!d2bs::game::WaitForGameReady()) {
    v8_exception::ThrowError(args.GetIsolate(), "Game not ready");
    return;
}

// Control methods require menu state
if (d2bs::game::GetGameState() != d2bs::game::GameState::Menu) return;
```

**Backend accessor pattern** (lock held from resolve to last dereference; see `docs/game_thread_safety.md`):
```cpp
uint32_t Unit::Mode() const {
    const auto u = Resolve<D2UnitStrc>();
    return u ? u->dwAnimMode : 0U;
}
```

**MyUnit::Resolve() sentinel for `me` object:**
```cpp
// unitId=0, type=0 resolves to the current player unit
if (unitId == 0 && type == 0) return d2bs::game::Unit::Player();
```

**PrivateType values** (match reference bitmask: `PRIVATE_ITEM & PRIVATE_UNIT == PRIVATE_UNIT`):
- `PrivateType::Unit = 0x01` - regular units from `getUnit()` and `getItems()`
- `PrivateType::Item = 0x03` - inventory items from `getItem()` (uses `InvUnit` with owner info)

**Where search/filter logic lives:**

The game layer owns only **identity lookups** (`Find(id)`, `Level::Get(no)`, etc.), **iteration primitives** (`GetFirstInGame(type)` / `GetNextInGame()`, `GetFirstItem()` / `GetNextItem()`, `GetFirst()` / `GetNext()` on Room/Party/Control, etc.), **per-handle game-memory reads** (`Pos()`, `Name()`, etc.), and the small number of game-specific dispatchers that can't be expressed as primitive composition (e.g. `Unit::GetOwner()` which branches on `Type()` between `GetMonsterOwner` and the dwOwnerId field). Any operation that composes primitives + match logic (filtered searches, cross-entity walks, bulk collects) lives in `src/contract/game/Finders.h` as inline method definitions on the relevant handle class. Port authors reimplement primitives, accessors, and dispatchers only; filter logic is shared across all game versions.

**Import type alignment (cast elimination):**

When you see narrowing/widening `static_cast` at call sites of `imports::*` functions, suspect the import declaration has the wrong type - usually `uint32_t` where the game actually uses `int32_t` / `uint16_t` / a real struct pointer. Source of truth for 1.14d signatures is `reference/d2bs/D2Ptrs.h` (FUNCPTR / VARPTR macros); D2MOO's typed structs in `dependencies/D2MOO/source/` are the source for pointer types. Fix the import declaration first, then drop the casts. Width-change casts (`uint32_t` <-> `uint16_t`) need verification that no caller relies on the upper bits; same-bit-pattern signedness flips are safer.

Prefer narrow fixes (just the import + d2bs callers) over wide ones (touching the framework `game/*.h` contract). The framework game contract is consumed by every port and by JS bindings - changing it has wide blast radius. Only widen the fix when the JS API surface already wants the more-specific type AND no port works around the current one.

**Bridge initialization contract:**

`game::Bridge::Init()` returns `bool`. The d2bs port's implementation pops a `MessageBoxW(MB_OK | MB_ICONERROR, "d2bsng init failure", ...)` at each distinct failure point (module-base resolution, import registry mismatch, asm-thunk resolve, hook install, per-import probes) and returns `false`. `DllMain`'s `DLL_PROCESS_ATTACH` returns `FALSE` on Init failure to abort DLL load. New version ports MUST keep this shape - silent failures lead to "the bot stopped working" with no diagnostic.

**Port-chosen message sink:**

`d2bs::game::console::OnMessage` is the port-chosen sink. The backend routes to the frontend console window through the `onConsoleMessage` callback in the `GameCallbacks` table (the frontend registers it to `d2bs::runtime::console::OnMessage`); the symmetric `onConsoleDrawFrame` callback lets the port console host render the frontend panels. Routing through callbacks keeps the backend free of any frontend dependency - the port still chooses the sink, it just resolves it via `hooks::GetActiveCallbacks()` instead of including the frontend directly. See `src/backends/lod114d/game/Console.cpp`.

**JS API stability:**

The JS-visible surface lives in `src/runtime/api/` (`globals/*.cpp` for free functions, `classes/*.cpp` for V8-exposed classes). When refactoring C++ helpers consumed by these adapters (e.g. changing `GetTradeInfo` from a struct return to `std::optional<std::string>`), audit the adapter for any output-shape change. Internal C++ evolution (struct -> optional, int -> bool, helper inlining) is fine; observable JS behavior changes are not, unless explicitly approved. When in doubt, `git diff -- src/runtime/api/` after a refactor and read every JS-visible Set/SetNull/SetReturnValue path.

### Native Data Structs

Each V8 class has a corresponding `*Data` struct:

```cpp
struct SQLiteData {
    sqlite3* handle = nullptr;
    std::filesystem::path path;
    bool isOpen = false;
    void Close();      // Idempotent cleanup
    ~SQLiteData() { Close(); }
};
```

### Global Functions

Organized by category in `src/runtime/api/globals/`:
- `CoreFunctions.cpp` - print, delay, getTickCount, include, load, sendPacket, sendClick, setSpeed/getSpeed, etc.
- `GameFunctions.cpp` - getUnit, getPath, getRoom, clickMap, acceptTrade, etc.
- `MenuFunctions.cpp` - login, createGame, joinGame, getLocation, timers, events
- `HashFunctions.cpp` - md5, sha1, sha256, sha384, sha512 (with file variants)
- `Constants.cpp/h` - JS-visible constants (FILE_READ, FILE_WRITE, FILE_APPEND, ProfileType)
- `TxtTables.h` / `TxtLookup.h` - generated Diablo II .txt table/column schema (data behind getBaseStat)

## Style Enforcement

### clang-tidy

The `.clang-tidy` file starts with `Checks: '*'` (all checks enabled) and selectively disables checks. Disabled checks are documented inline in the `.clang-tidy` file.

```powershell
.\build.ps1 lint     # clang-tidy analysis
.\build.ps1 fix      # Auto-fix violations
```

### clang-format

Code formatting enforced via `.clang-format` (Google style, 120 column limit, 4-space indent):

```powershell
.\build.ps1 format        # Format all source files
.\build.ps1 check-format  # Check without modifying
```

Pre-commit hooks check formatting. Install: `git config core.hooksPath .githooks`

**Enforced naming conventions** (treated as errors via `WarningsAsErrors`):
- Functions/Methods: PascalCase
- Variables/Parameters: camelCase
- Private members: camelCase with trailing underscore
- Constants/Macros: UPPER_SNAKE_CASE
- Classes/Structs/Enums: PascalCase

### Common clang-tidy Pitfalls

All clang-tidy checks are enabled (`Checks: '*'`) with `WarningsAsErrors`. Code that compiles fine will still fail lint. Watch for these:

**`constexpr` variables must be UPPER_SNAKE_CASE** - This applies to ALL constexpr variables, including local ones inside functions. clang-tidy enforces this strictly:
```cpp
// BAD: constexpr int32_t maxRetries = 5;
// GOOD: constexpr int32_t MAX_RETRIES = 5;
```

**Designated initializers** - All aggregate types must use designated initializers:
```cpp
// BAD: {5, 10} or Point{5, 10}
// GOOD:
Point{.x = 5, .y = 10}
return {.width = 0, .height = 0};
FindPathOnGrid(coll, {.x = 5, .y = 5}, {.x = 45, .y = 45}, ...);
```

**No C-style arrays** - Use `std::array` for all local/member arrays:
```cpp
// BAD:
v8::Local<v8::Value> argv[] = {arg1, arg2};
func->Call(context, recv, 2, argv);
// GOOD:
std::array<v8::Local<v8::Value>, 2> argv = {arg1, arg2};
func->Call(context, recv, argv.size(), argv.data());
```

**`unique_ptr` with forward-declared types** - If a header forward-declares a type and holds it in `std::unique_ptr`, the destructor must be defined in the `.cpp` file where the type is complete:
```cpp
// Header: forward decl + unique_ptr
class Foo;
struct Bar {
    ~Bar();  // declared here
    std::unique_ptr<Foo> ptr;
};
// .cpp: include full definition + default destructor
#include "Foo.h"
Bar::~Bar() = default;
```

**Third-party macro casts** - Macros like `SQLITE_TRANSIENT` contain C-style casts that trigger `cppcoreguidelines-pro-type-cstyle-cast`. Suppress with NOLINT:
```cpp
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-cstyle-cast) - C-style cast in sqlite3 macro
sqlite3_bind_text(handle, col, str.c_str(), len, SQLITE_TRANSIENT);
```

**`const_cast` in test fakes** - Test fakes that cast const test data to match non-const game API signatures need NOLINT:
```cpp
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast) - test fakes cast const test data to match game API
return Room(const_cast<void*>(static_cast<const void*>(ptr)));
```

**Container data access** - Use `.data()` instead of `&container[0]`:
```cpp
// BAD: &vec[0]
// GOOD: vec.data()
```

**Non-constant array subscripts** - `cppcoreguidelines-pro-bounds-constant-array-index` fires on `std::array` access with runtime indices. Use NOLINTBEGIN/END blocks for unavoidable cases (e.g., algorithm loops):
```cpp
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-constant-array-index)
auto val = area[ai][aj] | area[ai + 1][aj];
// NOLINTEND(cppcoreguidelines-pro-bounds-constant-array-index)
```

**Math operator precedence** - `readability-math-missing-parentheses` requires explicit parentheses around mixed `*` and `+`:
```cpp
// BAD: y * width + x
// GOOD: (y * width) + x
```

**Union access disabled globally** - `cppcoreguidelines-pro-type-union-access` is disabled in `.clang-tidy`. D2 / D2MOO game structs use C unions for memory layout (e.g. `D2DrlgRoomStrc::pMaze` / `pOutdoor` share a slot), and we can't refactor the ABI to `std::variant`. Don't re-enable the check or NOLINT every union access - the global disable is the right answer for this codebase.

**Optional access after doctest `REQUIRE`** - clang-tidy's `bugprone-unchecked-optional-access` doesn't understand that `REQUIRE(opt.has_value())` guarantees the optional is valid. Use NOLINT blocks:
```cpp
REQUIRE(loaded.has_value());
// NOLINTBEGIN(bugprone-unchecked-optional-access) - REQUIRE above guarantees has_value
CHECK(loaded->field == expected);
// NOLINTEND(bugprone-unchecked-optional-access)
```

**Multi-level pointer to `void*` needs an explicit cast** - `bugprone-multi-level-implicit-pointer-conversion` flags passing a pointer-to-pointer (e.g. `const uint8_t**`) straight to a `void*` parameter such as `memcpy`'s. The implicit conversion is legal C++, so both the compiler and ReSharper see the `static_cast<void*>` as redundant - but clang-tidy requires it. Keep the cast and guard it:
```cpp
// ReSharper disable once CppRedundantCastExpression - clang-tidy needs the explicit void*
std::memcpy(static_cast<void*>(outBase), src, sizeof(*outBase));
```

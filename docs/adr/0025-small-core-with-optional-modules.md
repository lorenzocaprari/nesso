---
status: "proposed"
date: "2026-12-07"
decision-makers: Lorenzo Caprari
---

# Keep a small core and add features as optional modules

## Context and Problem Statement

nesso is an offline, deterministic CLI search engine for local text. Its core is indexing, templates, ranking, the cache, and determinism ([ADR 0003](0003-byte-identical-determinism.md), [ADR 0005](0005-offline-local-data.md), [ADR 0010](0010-corpus-format-v3.md), [ADR 0011](0011-hybrid-search-and-identifier-routing.md), [ADR 0016](0016-embed-each-text-alone.md), [ADR 0017](0017-embed-the-log-message-without-its-header.md), [ADR 0020](0020-local-corpus-and-embedding-cache.md), [ADR 0023](0023-retrieve-by-template-and-gate-ranking-changes.md)). Around it sit features of another kind: input sources, record formats, the MCP server ([ADR 0021](0021-compact-overview-for-mcp.md), [ADR 0022](0022-slim-the-mcp-tool-surface.md)), and watch mode, proposed as ADR 0024 in [#432](https://github.com/lorenzocaprari/nesso/pull/432). No earlier ADR decides how such features are added, whether as plugins, modules, or parts of the one binary.

Three kinds of user depend on the same core: a person at a terminal, an MCP agent, and someone who wants nesso's findings next to the dashboards they already run. Each needs a different thin layer on the same results.

What exists today:

* The code is split into static libraries: `nesso_platform`, `nesso_core`, `nesso_parser`, `nesso_embed`, `nesso_lib`, `nesso_mcp`, and `nesso_cli` (`src/*/CMakeLists.txt`).
* `nesso_mcp` is its own library, but `nesso_cli` links it unconditionally, so MCP is always built.
* `src/embed/include/embed/embedder.hpp` declares an abstract `Embedder` class with `identity()`, `embed()`, and `EmbedBatch()`.
* The only CMake options are `NESSO_WERROR`, `NESSO_BUILD_TESTS`, and `NESSO_BUILD_BENCH`. `conanfile.py` exposes `tests` and `bench` as Conan options and copies them into the last two. No module option exists.
* `grep` and `search` print JSON Lines with a `schema_version` key only when invoked with `--json`; without it they print text. [ADR 0009](0009-command-line-contract-and-json-lines.md) lists what counts as a breaking change.
* The CLI registers `grep`, `index`, `search`, and `mcp` (`src/cli/cli_parser.cpp`). It does not look for other `nesso-<name>` programs.
* `docs/usage.md` says that `nesso mcp` has no daemon, no port, and no network listener.

How should features outside the core be added so that the core stays small, offline, and deterministic, and so that a feature a user does not want costs that user nothing?

## Decision Drivers

* The same input, binary, and model give the same stdout and exit status ([ADR 0003](0003-byte-identical-determinism.md), [ADR 0009](0009-command-line-contract-and-json-lines.md)).
* The default build opens no connection on its own ([ADR 0005](0005-offline-local-data.md)). `packaging/scripts/check-network-free` is the release check for that: it inspects linked libraries, symbols, and strings, and fails the release build if it finds a denied one. It does not detect a connection opened through a raw `syscall`.
* The release is one `nesso` binary with ONNX Runtime, zlib, libarchive, and xz linked statically (`conanfile.py`), checked by `scripts/check-abi-baseline` and `packaging/scripts/check-network-free` ([ADR 0008](0008-glibc-2-34-release-baseline.md)).
* The code is C++26 (`CMakeLists.txt`) and is built with GCC and Clang ([ADR 0006](0006-supported-platforms-and-toolchains.md)), so a promise of a stable C++ ABI would be a promise across both.
* One maintainer keeps the code, the CI, and the releases.
* Code that is not built or not installed cannot fail, leak, or be attacked.

## Considered Options

* A. Status quo: add features to the one binary as they come.
* B. Build-time modules only: every feature is compiled into the one binary through options.
* C. Runtime plugins loaded with `dlopen` now.
* D. Separate programs for every feature, including the input side.
* E. Modules by kind: in-process modules are build-time options, front ends are separate programs that use the CLI.

## Decision Outcome

Chosen option: "E. Modules by kind", because the two kinds of feature touch determinism differently, and each gets the delivery that fits it. It keeps the core and the release binary as they are, lets a feature be left out at no cost, and needs no stable ABI.

* **Core.** Indexing, templates, ranking, the cache, and determinism, as decided in the ADRs listed above. The core does not depend on any module.
* **In-process modules** (sources, extractors, embedders). They sit on the search path, so they are compiled in through CMake options, exposed as Conan options in `conanfile.py` the way `tests` and `bench` are, behind small internal interfaces, and statically linked. The official `.deb` and container image ship one default set. Another set comes from building with other options. A component registry for those types waits until a second in-process module of one of those kinds exists; until then the options are enough.
* **Front-end modules** (an exporter, later watch mode or a network server). Each is a separate executable, in the manner of git: `nesso <name>` runs `nesso-<name>` from `PATH` when `<name>` is not a built-in subcommand. A front end reaches the core only through the CLI and its versioned JSON contract. It ships as its own optional package, depending on the same nesso version, so removing it never touches the core. The first work is that dispatch alone, and it lands with the first accepted front end, not before. Signed apt and dnf repositories for the core package and these module packages come later. The `nesso` binary gains no listener, no port, and no daemon.
* **The CLI is always built.** MCP stays part of the default build and release binary until a module ADR says otherwise.
* **Versioned output contract.** The JSON and JSON Lines output from `--json`, with its `schema_version` and the breaking-change rules of [ADR 0009](0009-command-line-contract-and-json-lines.md), is a core guarantee, because MCP agents and exporters depend on it. A front end must not need anything the contract does not carry.
* **Hard rule.** A module must not change core results. With a front end installed or not, running or not, the same input, binary, and model give the same stdout and exit status as the plain CLI. With an extra in-process module compiled in or not, the same holds for every input the default build already accepts; inputs only that module accepts are outside the comparison. An in-process module may extend what can be indexed or ranked, but it must not change results on the default path. A module that cannot guarantee this falls back to the plain path, or it is not added.
* **Audiences.** One core and a thin layer for each: the CLI for a person, MCP for an agent, and for observability an opt-in exporter that pushes template groups and hits, as NDJSON, into stacks such as Grafana or Loki. nesso does not serve an API for them to query.
* **Scale.** Scale means one machine handling a large bundle: streaming indexing ([ADR 0004](0004-streaming-batch-pipeline.md)), bounded memory, and a fast cold start. It does not mean a cluster. The core must still not rule out scale-out. The corpus stays written once and read-only ([ADR 0010](0010-corpus-format-v3.md); the reader maps it with `PROT_READ` and `MAP_PRIVATE` in `src/platform/file.cpp`), and index data stays in immutable pieces that can be merged. This is a constraint on the core, not a plan.
* **Watch mode.** Deferred until the index is stored as an immutable memory-mapped structure, which a later ADR will decide. ADR 0024 in [#432](https://github.com/lorenzocaprari/nesso/pull/432) records watch mode as deferred until then, and re-evaluates it as an optional `nesso-<name>` front end.
* **Remote logs.** Recipes may use the system's `ssh`, so the user's keys, config, and jump hosts keep working. A front end that runs `ssh` itself is built only if users ask. The core does not take on an SSH library or an `ssh://` source.
* **Deferred until a user asks.** A network server, an HTTP API, an OpenSearch-compatible read API, and clustering are deferred until a user asks for one. They have no ADR and no code. The default build has no daemon, no listener, and no port. Deferred means not decided here, not banned.
* **Runtime plugins.** Option C is deferred. If it is ever built, plugins are signed and pinned to the core version. The trigger is third parties who want to ship in-process extractors or embedders. Until then there is no stable C++ ABI to promise.
* **One ADR per module.** Each module gets its own ADR. Modules land in order of evidence, measured need or user demand. A module ADR states its cost, how it keeps the hard rule, how it is built and packaged, and how it is checked. A front end that needs a socket may need an exception to `packaging/scripts/check-network-free`; that exception belongs in its ADR.

### Consequences

* Good, because the core, its determinism, and its offline behavior do not change, and the release binary keeps its feature set.
* Good, because a build or install without a module carries none of its code, dependencies, or attack surface.
* Good, because a front end that crashes cannot corrupt a search, and it can have its own release cycle.
* Good, because each module is decided on its own evidence, with its cost and its check written down.
* Good, because most of the in-process split already exists as static libraries and the `Embedder` interface.
* Bad, because each interface, option, and package is upkeep, and the CI matrix grows with every module, for one maintainer.
* Bad, because a user who wants an in-process module the release does not include must build from source.
* Bad, because `nesso <name>` dispatch does not exist yet, so it has to land with the first accepted front end, and each module ADR still has to say how that module is built and packaged.
* Neutral, because MCP stays always built until a module ADR turns it into an option.

### Confirmation

These checks are what a module ADR must provide or extend. Only the determinism gate and the network-free check exist today.

* The determinism gate (`scripts/check-determinism`) passes on the default build and on each module build.
* A functional test per module runs inputs the default build already accepts, with the module on and off, and compares stdout and exit status. None exists yet.
* The CI build matrix covers the default build and each in-process module build. Today it covers no module option, because none exists.
* `packaging/scripts/check-network-free` passes on the default release binary, with any exception named in the module ADR that needs it.
* A front end uses only the documented CLI and JSON contract, and a change to that contract follows ADR 0009.

Each module ADR defines its own check in addition to these.

## Pros and Cons of the Options

### A. Status quo: add features to the one binary as they come

* Good, because there is nothing new to build or test: one binary and no new build variants.
* Bad, because every feature ships to every user, with its code and its attack surface, whether the user wants it or not.
* Bad, because a network front end would end up in the default binary and conflict with [ADR 0005](0005-offline-local-data.md).
* Bad, because without boundaries a feature can reach into the core and change results unnoticed.

### B. Build-time modules only

* Good, because a module left out adds no code, and the build already has the option pattern.
* Bad, because a front end with a socket would still be in the same binary when compiled in, and the release check on that binary would have to allow it.
* Bad, because every front end adds build variants of the one binary to the CI matrix.

### C. Runtime plugins loaded with `dlopen` now

* Good, because users could add features without rebuilding nesso.
* Bad, because it needs a stable C++ ABI across releases and compilers, and versioned, signed plugin binaries.
* Bad, because [ADR 0008](0008-glibc-2-34-release-baseline.md) notes that static glibc breaks `dlopen` and NSS, and the release checks inspect the release binary, not code loaded at run time.
* Bad, because there is no demand for it yet.

### D. Separate programs for every feature

* Good, because each feature has its own release cycle and cannot change the core binary.
* Bad, because an in-process module such as an embedder cannot be a separate program without a new protocol between the programs, and that protocol would sit on the search path.
* Bad, because a result could then depend on which programs are installed.

### E. Modules by kind

* Good, because in-process modules stay inside one statically linked binary where determinism is tested, and front ends stay out of it.
* Good, because the contract between a front end and the core is the CLI and JSON output, which exist and are versioned.
* Bad, because there are two mechanisms, build options and separate programs, to explain, test, and package.
* Bad, because a front end depends on the CLI contract, so a change to it costs more.

## More Information

Watch mode waits for an immutable memory-mapped index. ADR 0024 in [#432](https://github.com/lorenzocaprari/nesso/pull/432) records watch mode as deferred until then, and re-evaluates it as an optional `nesso-<name>` front end. Revisit option C when third parties want to ship in-process extractors or embedders; if plugins are built, they are signed and pinned to the core version.

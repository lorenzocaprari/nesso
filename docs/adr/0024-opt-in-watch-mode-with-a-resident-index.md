---
status: "deferred"
date: "2026-12-07"
decision-makers: Lorenzo Caprari
---

# Add an opt-in watch mode with a resident index as an accelerator

## Context and Problem Statement

Every nesso command is a fresh process. `grep` and `index` read their input, embed what is new, rank, print and exit. `nesso mcp` is one process per client, started over stdio: it takes no query and no files, and the model loads on the first `grep` or `search` call (`docs/usage.md`). `overview` never loads it. Nothing a process computes survives it, except a corpus written by `index`, the opt-in embedding cache [ADR 0020](0020-local-corpus-and-embedding-cache.md) lets `grep` and `index` keep on disk, and the model digest an embedding `search` may write under the state directory, including from `nesso mcp` (`docs/usage.md`).

The cost of that shows up in latency. On a 100,000-line input, loading the corpus and index dominates warm query time; process start and loading the model add to that floor. Ranking and embedding the query are small by comparison. [#434](https://github.com/lorenzocaprari/nesso/pull/434) already skips the per-run model hash and skips the model for a lexical query with a hit, but a process that exits still pays to start, to load the model when it is needed, and to read the corpus. [ADR 0023](0023-retrieve-by-template-and-gate-ranking-changes.md) records a keyword-index server answering a warm query in 1.3 ms by keeping its index in memory between queries. The gap is that nesso has nothing resident, not that a nesso query is expensive to rank.

A resident process raises a second question: what should it hold? A model alone saves the model load. It saves nothing on the corpus read, because `grep` still parses the files on every call. A process that also keeps the parsed, deduplicated, embedded lines of the files a user cares about must find out when those files change. That is a watch.

Facts in this repository that bound the first-version design, checked against `main` after the cache ([#426](https://github.com/lorenzocaprari/nesso/pull/426)) and the lexical and model-hash work ([#434](https://github.com/lorenzocaprari/nesso/pull/434)) landed:

* **The release binary may not open a socket.** `packaging/scripts/check-network-free` fails the release build on an undefined dynamic symbol from `socket`, `socketpair`, `bind`, `listen`, `accept`, `accept4`, `connect`, `sendto`, `sendmsg`, `recvfrom`, `recvmsg`, or the name-resolution calls, and its allow list (`check-network-free.allow`) is empty. A Unix-socket server and its client both need `socket` and `connect`, and the server needs `bind`, `listen` and `accept4`. This decision cannot be implemented without changing that check, and the change has to keep the rest of it.
* **The documentation promises no listener.** `docs/usage.md` says of `nesso mcp` that there is "no daemon, no port, no network listener", and that nesso "talks only over the stdin and stdout of the client that started it". [ADR 0005](0005-offline-local-data.md) says the process does not open a connection on its own.
* **A corpus is written once.** `index` writes a v3 file, the reader maps it read-only (`MAP_PRIVATE`, `PROT_READ`, `src/platform/file.cpp`), and nothing appends to one ([ADR 0010](0010-corpus-format-v3.md)). An index that grows is a new in-memory structure and not a corpus file kept open.
* **Ranking depends on the whole set.** The hybrid score is `0.8·z(dense) + 0.2·z(bm25)·coverage²` ([ADR 0011](0011-hybrid-search-and-identifier-routing.md), as quoted in ADR 0023). The z-scores and BM25 statistics are properties of all indexed lines, so a new line changes the score of old ones. The determinism claim for a live index is therefore about a whole snapshot and not about a line.
* **What is embedded can change when an earlier file grows.** A key's vector is the embedding of the message of its first raw line in input order ([ADR 0017](0017-embed-the-log-message-without-its-header.md)), and a text's vector depends only on that text ([ADR 0016](0016-embed-each-text-alone.md)). Input order is the arguments as given, and the files of a directory in byte order of the path ([docs/usage.md](../usage.md)). An appended line either joins an existing key and embeds nothing, or adds one new text. But a line appended to an earlier file comes before the lines of later files, so it can become a key's first occurrence across files and change which text that key embeds. The live index must then recompute that key's vector, or build its snapshot in the order a cold run would use.
* **The limits are fixed.** A corpus holds at most 10,000,000 lines, 1,000,000 distinct texts and 1,000,000 sources (`src/core/corpus_detail.hpp`). A vector is 1536 bytes, so 1,000,000 distinct texts are about 1.43 GiB of vectors alone ([ADR 0020](0020-local-corpus-and-embedding-cache.md)). A resident index has to stay inside the same limits and report the same error a cold run reports.
* **Sessions are costly to keep.** [ADR 0014](0014-int8-session-and-thread-policy.md) measured four single-thread int8 sessions holding 2,189,332,480 bytes on a 100,000-line index on a 4-vCPU host, and records the layouts that shrink the arena. Output is byte-identical for any `--threads` value ([ADR 0003](0003-byte-identical-determinism.md)), so a smaller budget for a long-lived process changes speed and memory, not results.
* **A directory is walked recursively at read time.** `ExpandInputs` replaces a directory by the regular files under it, sorted by byte order of the path, does not enter directory symlinks, and keeps a file symlink passed as an argument (`src/parser/input_walk.cpp`). A live index has to answer for the same file set.
* **The package ships no service.** The `.deb` installs `/usr/bin/nesso`, the two model files, and the copyright and notice files (`packaging/scripts/package-deb`). There is no unit file and no maintainer script.
* **The cache is opt-in and a run still parses.** Under ADR 0020, `grep` and `index` write the embedding cache only with `--cache` or `NESSO_CACHE=1`. `nesso mcp` never uses it. A cache hit skips inference, and every run still reads, parses, and ranks its input ([docs/usage.md](../usage.md)). Persisting a per-source corpus, which would also skip parsing, is ADR 0020's option A2 and waits for a measurement.

How can nesso answer a query without paying for process start, the model load and a corpus read, without becoming a service, and with the answer a cold run would give?

## Decision Drivers

* **A result is the same with or without a resident process.** stdout and the exit status of a query equal what a standalone run over the same bytes prints and returns ([ADR 0003](0003-byte-identical-determinism.md), [ADR 0009](0009-command-line-contract-and-json-lines.md)). A wrong answer is worse than a slow one.
* **The standalone CLI stays the primary interface and works alone.** Nothing needs the new mode to run, and a user who never starts it sees no change.
* **Offline and private.** Log text can contain secrets ([ADR 0005](0005-offline-local-data.md)). No network, no path nesso guesses, and no wider read access than the user already has.
* **Latency is the reason.** The target is removing the per-query model load and corpus read from the work that answers the query. A CLI `grep` client still starts. It is not a throughput service.
* **Light on the machine.** A background process must not slow the work whose logs it reads, and it must have a memory bound.
* **Cache and ADR 0020 are kept as decided.** The cache stays opt-in, and `nesso mcp` stays read-only.
* **Testable.** The equality claim has to be a check that fails a build, in the way the determinism gate does.

## Out of Scope for This Decision

Nesso is a log-specific local tool. It collapses lines into templates, deduplicates them, reads rotated and gzip files and archives in place, answers cause and symptom queries ([ADR 0023](0023-retrieve-by-template-and-gate-ranking-changes.md)), and prints deterministic output an agent can read. General search servers, such as Elasticsearch-compatible ones, cover a different use case: ingest from many producers and one shared index for many users. This record does not turn nesso into one. It also does not rule out that nesso grows some of those capabilities later.

**One hard constraint.** The watch mode is an optional accelerator, and every query returns the same stdout and exit status with it as without it. When the instance cannot guarantee that, the query runs standalone. Every option below is held to this, and so is every later change to the watch mode. A change that cannot keep it is not a change to this mode.

**First version.** This record decides a first version with a deliberately small surface: a local Unix socket only, files and directories the user lists as the only input, and the standalone CLI as the primary interface.

**Not decided here.** The following are out of scope for this record. They are not ruled out for good. Each would need its own record, with evidence of user demand or a measured need, that states what it costs and how it keeps the constraint above:

* **A network listener** (TCP or HTTP, or access from another machine). It brings authentication, TLS and key handling, and a much larger attack surface than a socket that only the user's own processes can reach. It also changes what [ADR 0005](0005-offline-local-data.md) says about not opening a connection.
* **An ingest or push API**, so that other programs send lines. Nesso would then store and look after data it did not read from a file, and would start to become a log pipeline, with retention, back-pressure and loss to answer for.
* **Clustering or sharing an index between machines.** It needs replication, a consistency model and an operating story, which is a large and continuing effort.
* **A query language.** The queries today are the `grep` options. A language is a contract to version, document and keep byte-stable ([ADR 0009](0009-command-line-contract-and-json-lines.md)).
* **Dashboards or a user interface.** It is a surface to build, test, secure and maintain on its own schedule.

## Considered Options

**A. Shape**

* A0. Nothing: a user runs `grep` and `search` as today.
* A1. Reduce the cost inside the process only: what #434 did, and a faster corpus read.
* A2. A resident server that holds the model and nothing else; each query still sends or names the files and the server parses them.
* A3. A resident server that watches user-listed paths and keeps a live index (chosen).
* A4. A3, with the server also accepting lines pushed by other programs.

**B. How changes are found**

* B1. inotify, with a bounded rescan when its queue overflows.
* B2. fanotify.
* B3. Polling `stat` on a timer.

**C. Where it lives**

* C1. A subcommand of `nesso`, `nesso watch`.
* C2. A separate daemon binary.

**D. How a query reaches it**

* D1. Only when the user asks (`--live`), over the whole watch set.
* D2. Automatically, for a query whose files the instance can answer exactly, and standalone otherwise.

**E. What survives a restart**

* E1. Nothing but the embedding cache (ADR 0020), and the files are read again.
* E2. A per-source corpus on disk (ADR 0020 option A2), with the byte offsets of the sources.

## Decision Outcome

**Deferred.** This record keeps the first-version design below as a proposal, not a commitment to implement it now.

Most of the benefit of a resident index is avoiding the per-query cost of loading the corpus and index. A memory-mapped immutable index removes most of that cost from a standalone run, so a long-lived process is the wrong next step.

**Revisit when** that memory-mapped immutable index has shipped. Then re-evaluate a watch front end as an optional `nesso-<name>` executable, as [ADR 0025](0025-small-core-with-optional-modules.md) describes for front ends. If it is built, it is a separate `nesso-watch` front end with its own explicit client, `nesso watch grep ...`. The first-version proposal below chose a subcommand in the core binary (C1) and a transparent client in `nesso grep` (D2); as ADR 0025 records, neither is taken.

Following a growing file or a pipe in one process, without a resident index or a socket, is a separate question and is not decided here.

The first-version proposal chose **A3, with B1 (and B3 as the fallback), C1, D2 and E1**, under the constraint and the first-version scope above.

* **A3: a watch with a live index.** `nesso watch` runs in the foreground, so a supervisor such as a systemd user service can own it. It watches only the files and directories named with `--watch PATH` (repeatable) or in a configuration file the user writes; it never adds a path on its own, including the parent of a log or a rotated sibling that was not listed. It keeps the loaded model and an in-memory index of what it has read. A0 and A1 are kept and are not excluded: A1 work lands anyway and the standalone path stays. A2 saves the model load only, and leaves the corpus and index read, which dominates warm query time on a large input. A4 is out of scope for this record (see above).
* **What the index is.** A set of per-source records equal to what `index` would build from the same bytes: lines, dedup keys, distinct texts and vectors, and the lexical postings. A query ranks over an immutable snapshot, built from those records in the order a cold run would have used, so ranking does not depend on the order in which lines arrived. The instance uses the same parser, masks, embedder and fusion code as the CLI, and not a second implementation.
* **D2: the instance is a transparent accelerator.** When a `grep` is run, the client looks for the socket path. If it does not exist, nothing else happens and the run is standalone, as today. If it exists, the client sends its working directory, the query, its options and its file arguments. The instance expands the arguments with the same walk as `ExpandInputs`, and answers only when every file of that set is in its watch set and was parsed with the same options that change what a source yields (`--json-field`, the archive limits and the like; the same list ADR 0020 keys on). Otherwise the client falls back to a standalone run and prints nothing about it. Before it answers, the instance brings the files of that query up to date: it re-reads the changed tail of each file, embeds the new texts through the resident model, and rebuilds the snapshot. A result is never from a state older than the arrival of the query. If this takes longer than a bounded wait, the client falls back. The line a writer has not finished (no trailing newline) is read as the last line, as a cold run reads it, and is read again when it grows. The decision does not add a flag for the user to remember.
* **`nesso mcp`** stays a stdio process. It never uses the embedding cache and never writes log text; an embedding `search` may still write the model digest under the state directory (`docs/usage.md`). Its `grep` tool is a client in the same way: a call over watched files is answered by the instance and returns the same text block. The tool list (`overview`, `grep`, `search`) does not change, so the 2,700-byte budget in `AGENTS.md` is not touched. `search` over a corpus file and `overview` are not accelerated by this record.
* **B1: inotify.** It is available to an unprivileged user and needs no mount-wide mark. A watch is added for each listed directory and each directory under it, because a cold directory read is recursive. If the kernel queue overflows, or a watch cannot be added because the user's inotify limits are reached, the instance rescans the affected sources by `stat` and reports the condition on stderr. B3 is also the behaviour on a file system inotify does not report on (for example some network file systems); there the instance polls, and that is documented as slower to notice a change, not as less correct, because the query-time catch-up above is what makes the answer exact. B2 is declined: fanotify's mount- and file-system-wide marks need elevated privilege, and the unprivileged form is restricted, so it would not run as a user service.
* **Rotation and truncation.** A source is identified by device and inode, the size read so far, and a digest of its first bytes. A rename (`app.log` to `app.log.1`) is the same source under a new name: the instance updates the path it prints and reads nothing again. A shrink, or a first-bytes digest that changed, starts the source again (copy-truncate). These checks miss an in-place rewrite that keeps the size at or above the offset already read and leaves the first bytes unchanged. Tail-only catch-up does not guarantee equality there, so the instance must detect such a rewrite, for example by an mtime or ctime change without size growth, or by a digest of the region already read, or else re-read the source or fall back to a standalone run. A new `.gz` is read once when it is complete, as the CLI reads it, and the cache makes the lines of the plain file it replaced hits for the inference. A cold run of a directory reads `app.log.1` and `app.log.2.gz` as separate files, so the instance keeps them as separate sources to print the same paths.
* **C1: a subcommand.** One binary, one version, one source digest and one cache namespace ([ADR 0020](0020-local-corpus-and-embedding-cache.md)). A second binary would need its own release asset, notices and checks, and the client side needs the socket code in `nesso` anyway.
* **E1: restart reads the files again.** The offsets are kept in memory. A persisted offset is of use only with a persisted index, and the index is not persisted: ADR 0020 keeps the per-source corpus as option A2, "only after a measurement". With `--cache`, a restart skips inference and still parses. Without it, a restart embeds again, as `grep` does. `nesso watch` takes the same `--cache` and `--cache-max-bytes` as `grep` and does not turn the cache on by itself; the example unit sets `NESSO_CACHE=1`. A measured parse cost that hurts is the signal to revisit E2.
* **Staying light.** The watching and ingesting threads run in the idle scheduling class (`SCHED_IDLE`, and the idle I/O class), and the thread that serves a query does not, so a query is not slowed by a busy machine and a log's writer is not slowed by indexing. `--threads` and an explicit memory bound (`--max-memory`) cap the sessions; the defaults are smaller than the CLI's, which the byte-identical rule allows. When the bound is reached the instance stops adding sources, says so on stderr, and every query over a source it does not hold falls back to a standalone run. It does not answer from a partial index, and it does not evict a source to make room, because both would break the equality above. Any limit of the corpus format (lines, distinct texts, sources) is reported as the cold run reports it.
* **Socket and permissions.** The socket is `$XDG_RUNTIME_DIR/nesso/watch.sock`, in a directory created 0700 with the socket at 0600. If `XDG_RUNTIME_DIR` is unset, the mode does not start and a client has no socket to find; there is no fallback to `/tmp`. The server accepts a connection only when `SO_PEERCRED` reports its own user id, and it refuses a directory or socket another user owns. A client can name only files the instance already watches, and the instance reads no path on a client's behalf.

### Consequences

* Good, because a warm query no longer pays the model load, the model hash or the corpus read in the resident process. The explicit client `nesso watch grep ...` still starts, so that path does not lose process start; `nesso mcp` is already a long-lived process. No resident-query latency has been measured yet; the target is a figure to be recorded by the benchmark below, not a promise.
* Good, because a user and an agent client that run `nesso watch grep ...` share one warm index and one model in memory, instead of one model per standalone run.
* Good, because `nesso watch grep ...` gives the same answer as a standalone `nesso grep`. `nesso grep` does not look for a socket, so scripts that call it need no edit; they also do not get faster on their own.
* Good, because the cache of ADR 0020 makes rotation and restart cheap for inference without a new store.
* Bad, because it is the first long-running nesso process and the first one that opens a socket. The socket belongs to the separate `nesso-watch` binary, so only that binary's release check may allow `socket`, `bind`, `listen`, `accept4` and `connect`, each with a reason in its allow file; the core release binary keeps `packaging/scripts/check-network-free` with an empty allow list. CI adds a source check that the only socket domain in `nesso-watch` is `AF_UNIX`. The docs that promise "no daemon, no port" are rewritten, with the same wording about no network.
* Bad, because the socket makes a watched file's content readable by any process that runs as the user and can reach `$XDG_RUNTIME_DIR`. A client in a sandbox that denies it a log, but not the socket, can read the log through the instance. The mode is opt-in for that reason, and the default privacy rows of `nesso mcp` ([docs/usage.md](../usage.md#privacy-mode)) still apply to answers it returns.
* Bad, because reading `/var/log` needs the groups that allow it, such as `adm`. The user service runs with the user's own groups and cannot gain more, so it sees what that user's `grep` sees and nothing else.
* Bad, because memory is resident: the sessions, the vectors (1536 bytes per distinct text) and the postings stay allocated. The bound is explicit and the instance degrades to the standalone path, not to a partial answer.
* Bad, because the equality claim is a new surface to test: file growth, rotation, truncation, an unterminated line, `.gz` completion, a directory that gains a file, and an inotify overflow. See Confirmation.
* Bad, because a fast live index brings attention to the user's inotify limits and to file systems that do not report changes. The polling fallback bounds the damage to speed.
* Neutral, because ADR 0023's template retrieval needs nothing from this record. The live index holds the same dedup key per line, and a new line of an existing template only raises its count. A ranking change in 0023 reaches both paths because they share the code.

### Confirmation

* `scripts/check-determinism` gains a live mode. It starts `nesso watch` on a directory, waits for the first snapshot, and compares `nesso watch grep` output against a standalone `nesso grep` over the same bytes for the gate's queries, in `auto`, `lexical` and `dense` mode, and with `--threads` 1 and more. It then appends lines, appends a line without a newline, rotates by rename, rotates by copy-truncate, adds a `.gz`, adds a file to the directory, and compares again after each step, under the CPU load the script already runs. The gate fails on any byte of difference in stdout or in the exit status. A query answered by a standalone run instead of the instance is counted, and the gate fails if a case that must be answered by the instance was not. The cache is on for the live run, as in #426's gate, and the cold run is without it.
* A unit and integration suite covers the source identity rules, the partial last line, the overflow rescan and the memory bound, with an injected embedder, as the existing session tests do.
* A functional feature checks that `nesso watch grep ...` matches a standalone `nesso grep` on stdout and exit status, that `nesso grep`, which does not look for a socket, behaves as today whether or not a `nesso-watch` instance runs, and that the `nesso-watch` front end refuses a socket owned by another user.
* `packaging/scripts/check-network-free` runs on the core release binary with an empty allow list. Any allowance for the five socket calls above applies only to the `nesso-watch` binary, with a reason in its allow file, and a new check fails the build when `nesso-watch` creates a socket of any domain except `AF_UNIX`.
* `python3 scripts/bench` gains a resident-query case on the needle input that records the warm latency of a lexical, a semantic and an identifier query through the instance against a standalone run.

If this work is taken up after the revisit trigger above, these checks apply. The record moves to accepted only when they exist and pass.

## Pros and Cons of the Options

### A0. Nothing

* Good, because no new code, process or surface.
* Bad, because the per-query floor of a fresh process stays, whatever #434 and later work remove.

### A1. Cheaper inside the process

* Good, because it helps every user with no mode to start.
* Good, because it is needed anyway, and #434 is this.
* Bad, because process start, the model load and the corpus read cannot go to zero in a process that exits.

### A2. Resident model only

* Good, because it is small and holds little memory.
* Bad, because the corpus and index read, which dominates warm query time on a large input, stays.
* Bad, because it is still a socket, a lifecycle and a client for a part of the gain.

### A3. Watch and a live index

* Good, because it removes the model load and the corpus read from the answering process, and the instance can reuse the rest of nesso unchanged.
* Good, because the files are the single source of truth. There is no second copy that can disagree after a restart.
* Neutral, because it holds the index in memory, bounded by an option.
* Bad, because it is the largest change: a daemon-like lifecycle, a socket, inotify, a live-index equality gate, and a service for packages.

### A4. A3 and a push API

* Good, because a program could feed lines that never touch a file.
* Bad, because it makes nesso an ingest endpoint, which is a general log store. It is out of scope for this record, and the security, storage and retention questions it raises need a record of their own.

### B1. inotify

* Good, because it is cheap, per user, unprivileged and in every supported kernel.
* Neutral, because it needs a watch per directory, for a recursive tree.
* Bad, because the queue can overflow and the per-user limits can be reached. Both are handled by a rescan and a message.
* Bad, because it does not report changes on some network file systems.

### B2. fanotify

* Good, because one mark can cover a mount.
* Bad, because the broad marks need elevated privilege and the unprivileged form is restricted.

### B3. Polling

* Good, because it works everywhere and is simple.
* Bad, because it costs `stat` on every source each interval and is slow to notice. Query-time catch-up makes the answer exact either way, so polling is a fallback and not the plan.

### C1. Subcommand

* Good, because one binary, one version and one cache namespace.
* Bad, because every `nesso` carries the code of a server it may never run.

### C2. Separate binary

* Good, because the CLI binary stays free of server code.
* Bad, because a second artifact to build, sign, package and scan, and the client still needs `connect`.

### D1. Explicit `--live`

* Good, because no query changes meaning by accident.
* Bad, because it asks every user and every agent configuration to opt in per command, and a run over some other files is a different query. It is not an accelerator then.

### D2. Transparent when exact

* Good, because the same command is faster and prints the same bytes, which is the hard constraint above.
* Bad, because it adds a stat of the socket path to every run, and the equality check has to be right. The path test is one `stat`, and the gate tests the rest.

### E1. Cache only

* Good, because no new persisted state.
* Bad, because a restart parses everything again.

### E2. Persisted per-source corpus

* Good, because a restart would skip parsing too.
* Bad, because it is the store ADR 0020 deferred until a measurement asks for it. It would hold log text and paths on disk.

## More Information

* **Open questions for review.** (1) The bounded wait before a client falls back, and the default `--max-memory` and `--threads` of a watch, both want a measurement and are not set here. (2) Whether D2 should have an environment variable that turns the client off. The decision as written has none; a user who wants no accelerator does not start `nesso watch`. (3) The name: `watch` says what it does, and `serve` would suggest a general service, which this first version is not.
* **Out of scope.** The journal is not read: nesso reads journald exports as files ([docs/usage.md](../usage.md)), and a watch of the journal needs its own decision. Windows ([#400](https://github.com/lorenzocaprari/nesso/pull/400), closed) is not affected.
* **Already on main.** The embedding cache ([#426](https://github.com/lorenzocaprari/nesso/pull/426)) and the lexical and model-hash work ([#434](https://github.com/lorenzocaprari/nesso/pull/434)) have landed. The first-version design still depends on the cache.
* **Builds on** [ADR 0003](0003-byte-identical-determinism.md), [ADR 0005](0005-offline-local-data.md), [ADR 0009](0009-command-line-contract-and-json-lines.md), [ADR 0014](0014-int8-session-and-thread-policy.md), [ADR 0016](0016-embed-each-text-alone.md), [ADR 0017](0017-embed-the-log-message-without-its-header.md), [ADR 0020](0020-local-corpus-and-embedding-cache.md), [ADR 0022](0022-slim-the-mcp-tool-surface.md) and [ADR 0023](0023-retrieve-by-template-and-gate-ranking-changes.md). It supersedes none of them. The implementation amends ADR 0005 (the one opt-in local socket) and ADR 0009 (the subcommand and its options) when it lands.

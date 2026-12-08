---
status: "proposed"
date: "2026-12-08"
decision-makers: Lorenzo Caprari
---

# Keep prepared grep input in memory for the life of an MCP session

## Context and Problem Statement

`nesso mcp` is one process per client, started over stdio ([docs/usage.md](../usage.md)). It answers one request at a time: the stdio loop reads a message, answers it, and reads the next (`Serve`, `src/cli/mcp_serve.cpp`). It keeps the loaded model between calls (`Nesso::LoadEmbedder`, `src/nesso/nesso.cpp`), but its `grep` tool keeps nothing else. Every `grep` call expands and reads the files, parses and deduplicates the lines, and, in a mode that embeds, embeds every distinct text (`Nesso::Grep`, `src/nesso/nesso_grep.cpp`). In hybrid and lexical mode it also keeps every line and builds a BM25 index over all of them from scratch (`BuildGrepBm25Scores`). The tool description says so: "Embeds the files on every call; use search to repeat queries" (`src/cli/mcp_tools.cpp`). An agent that asks several questions about the same log in one session pays for that work on every call.

The committed agent reports in [nesso-bench](https://github.com/lorenzocaprari/nesso-bench) show that the repetition is common. In the hard-set reports ([#65](https://github.com/lorenzocaprari/nesso-bench/pull/65), [#68](https://github.com/lorenzocaprari/nesso-bench/pull/68)), most of the `grep` calls a nesso arm makes are second or later `grep` calls in the same session. There, each session has one MCP server, `nesso mcp`, over one dataset file (`scripts/eval-agent-llm`).

Most of that repeated work does not depend on the query. The query is embedded on every call that ranks densely (`EmbedGrepQuery`), and BM25 scores, dense scores, fusion and the top-k rows depend on the query. Everything before that (the read, the parse, the deduplication, the BM25 index and the vectors of the distinct texts) depends only on the files and the options that change what they yield. An identifier query under `auto` ranks with BM25 and loads the model only when nothing matches (`src/nesso/nesso_grep.cpp`), so for those calls the lexical build is the repeated work.

Two measurements show where that time goes and that none of it is reused today:

* [#440](https://github.com/lorenzocaprari/nesso/pull/440) adds the `lexical` and `rank` stages to a `grep` trace ([docs/benchmarks.md](../benchmarks.md)). The `lexical` stage is the BM25 index build over every line plus its scoring; `rank` is the fusing, sorting, top-k cut and row building. On the 1,000,000-line window, the `lexical` stage takes most of a hybrid `grep` call, and `rank` is small. The repeated work a prepared state can remove is therefore the read, the parse and the BM25 build, not the ranking.
* The MCP session probe in [nesso-bench #83](https://github.com/lorenzocaprari/nesso-bench/pull/83) (`scripts/mcp-session-probe`) plays a scripted sequence of `grep` and `search` calls inside one `nesso mcp` process and the same calls each in a fresh process. Today a repeated `grep` inside one session costs about as much as the same call in a fresh process, so nothing of the earlier call is reused, and the resident memory of the server is higher than that of a fresh process.

Facts in this repository that bound the design:

* **Output is byte-identical.** The same input, binary and model give the same output ([ADR 0003](0003-byte-identical-determinism.md)). Kept state must not change a single byte of a result.
* **A text's vector depends only on that text.** Since [ADR 0016](0016-embed-each-text-alone.md) a vector does not depend on its batch, so a stored vector is the one a fresh call computes, bit for bit.
* **The pipeline streams.** [ADR 0004](0004-streaming-batch-pipeline.md) embeds in fixed-size windows. Dense `grep` keeps a line only while its distinct id has occurred at most `top_k` times (once with `--group`), because a later line of the same id ties an earlier one on score and loses on ordinal (`src/nesso/nesso_grep.cpp`). Hybrid and lexical `grep` keep every line.
* **The tools are read-only and there is no daemon.** `nesso mcp` takes no `--cache` and ignores `NESSO_CACHE` ([docs/usage.md](../usage.md), [ADR 0020](0020-local-corpus-and-embedding-cache.md), amendment 2026-12-06). There is no daemon, no port and no network listener ([docs/usage.md](../usage.md)), and the source makes no socket, HTTP or curl calls ([ADR 0005](0005-offline-local-data.md)). Every tool carries `readOnlyHint` (`src/cli/mcp_protocol.cpp`).
* **The tool list has a byte budget.** The three tools stay within the budget that [ADR 0022](0022-slim-the-mcp-tool-surface.md) sets and a test fixes.
* **Stdin cannot reach the `grep` tool.** `files` cannot be `-`, because stdin carries the MCP messages (`ParseFiles`, `src/cli/mcp_tools.cpp`).
* **A file stamp already exists.** The model identity check stamps a file by device, inode, size, modification time and change time, each to the nanosecond, read with `stat` (`FileStamp` and `ReadFileStamp`, `src/nesso/nesso.cpp`). A `stat` follows a symbolic link, so a link is stamped by its target.

Should `nesso mcp` keep what a `grep` call prepared from its files, so that later calls in the same session skip that work, and how does a later call stay exactly equal to a fresh one?

## Decision Drivers

* **A warm call equals a cold one.** A `grep` call answered from kept state returns the bytes and the error a fresh process returns for the same call, except for a transient failure in work the warm call skips (see Failures; [ADR 0003](0003-byte-identical-determinism.md), [ADR 0009](0009-command-line-contract-and-json-lines.md)). A wrong hit is worse than a miss.
* **No stale read.** A file that changed between two calls is never answered from the old state, including a rewrite that restores the size and the modification time.
* **Nothing written.** No file, no daemon, no port ([ADR 0005](0005-offline-local-data.md)).
* **Bounded memory.** Kept state has a byte bound that the user can set, and the process releases it when it exits.
* **The command line is unchanged.** `nesso grep` keeps its streaming path and its memory.
* **No second ranking to maintain by hand.** Hit order, grouping and rendering are shared code, and a differential test proves the two paths equal.
* **Evidence before code.** The saving is measured on the reference laptop before the change is built, and measured again after it is built.

## Considered Options

* A0. Nothing: every `grep` call reads, parses and embeds its files, as today. An agent that repeats queries uses `index` and `search`.
* A1. Keep only the vectors of embedded texts, in memory, keyed by the SHA-256 of the text.
* A2. Keep a prepared state per source set: the parsed and deduplicated lines, the BM25 index and the vectors, keyed by file stamps.
* A3. Build a v3 corpus in memory and answer `grep` through the `search` code.
* A4. Let `nesso mcp` use the embedding cache on disk (`--cache`).
* A5. Add an `index` tool, so an agent indexes once.

Separately from these options, the cold hybrid and lexical path can be made faster without keeping any state. Since [#440](https://github.com/lorenzocaprari/nesso/pull/440), the `lexical` stage takes most of a 1,000,000-line hybrid `grep` and the `rank` stage is small, so that work targets the BM25 build: avoid a term vector and a count map per line, and build the postings in fewer passes. A top-k selection in place of sorting every hit (`ScoreHitBefore` and `LexicalHitBefore` are strict orders ending in the ordinal) can only save the small `rank` share. That work helps every command, the command line included, and shrinks what a repeat call still costs. It is done before A2, on its own evidence, and is not an alternative to it.

## Decision Outcome

**Proposed.** Chosen option: **A2, prepared state per source set**, in `nesso mcp` only, and only after the cold-path speed-up above. The state mainly keeps the parsed lines and the BM25 index, because those are the parts that dominate a repeated call; the vectors are kept too, but they are a smaller part of the saving and do not help identifier queries. The choice is conditional on measurement: the change ships only if the measured time of a repeated `grep` call in one `nesso mcp` session on the reference laptop justifies it. A1 is the fallback if that measurement shows the prepared state is too large to keep, or if a smaller and lower-risk step is preferred. A0 stays for the command line.

### Rules

* **What is kept.** A prepared state belongs to one source set. It holds every line of the source set, in input order, with its source, line number and ordinal; the distinct texts, deduplicated by masked key, with their occurrence counts, and the lexical text BM25 indexes for each line (`lexical_text`, which differs from the line text for JSON input); and the parts built on demand: the BM25 index (`Bm25Index` with its postings) once a hybrid or lexical call needs it, and the vectors of the distinct texts once a call embeds them. Today every call except an identifier query under `auto` that finds a BM25 hit embeds the distinct texts, explicit `mode: lexical` included, because a lexical call with no BM25 hit falls back to hybrid (`Nesso::Grep`, `src/nesso/nesso_grep.cpp`). The prepared path keeps that rule, so a warm call fails with the same model error a cold call gives. An identifier query under `auto` on fresh files therefore still does not load the model. The prepare step keeps every line even in dense mode, where the cold path keeps only its candidates, so any later call can rank from the state whatever its mode or `top_k`. That is where a kept state after a dense call costs more memory than the call itself did.
* **Prepare and rank.** `grep` is split into a prepare step, which does the query-independent work and returns the prepared state, and a rank step, which embeds the query, scores, fuses, selects the top-k rows, groups and renders. A warm call runs the rank step on the kept state. The leaf functions (hit order, grouping, materialising rows, rendering) are shared with the cold path.
* **The command line stays streaming.** `nesso grep` runs the prepare step and the rank step in sequence within one call and drops the state afterwards. Its prepare keeps lines as the cold path does today: in dense mode only the candidates (a line while its distinct id has occurred at most `top_k` times, once with `--group`), and every line in hybrid and lexical mode. Only `nesso mcp` prepares the every-line form for keeping. So the peak memory of `nesso grep` does not change, and `nesso grep` does not take the memory option below.
* **Key.** The key is the expanded list of input files, in order (`ExpandInputs`: the arguments keep their order, and a directory becomes the regular files under it, sorted by byte order of the path), each with its stamp (device, inode, size, modification time and change time, to the nanosecond), plus `json_field`. In `nesso mcp` the archive limits are the defaults and the line filter is empty (`RunGrep`, `src/cli/mcp_tools.cpp`); if the tool gains an option that changes what a source yields, that option enters the key. A gzip or archive container is the source, and its stamp is the key. Change time cannot be set by a user, so a rewrite that restores size and modification time still changes the stamp.
* **Lookup.** Each call expands the files as the cold path does and stats them. If the key equals a kept state's key and the state is not racy (below), the call ranks from it. Any difference (a changed file, a file gone, a file added to a directory) drops that state, and the call prepares again from the files. There is no partial or incremental reuse. A deleted file gives the error a cold call gives.
* **Racy-timestamp guard.** A file can change after it was read, within the same timestamp tick, without its stamp changing. Each file is therefore stamped before and after it is read, and a state whose two stamps differ is not kept. A state is also not kept when a file's modification or change time is too close to the time the state was built, or is later than it (a clock set back). The guard costs a miss, never a wrong answer. The margin is left to the implementation.
* **Memory bound.** The approximate bytes of all kept states (lines, BM25 postings, vectors) stay under a bound set by `nesso mcp --session-memory BYTES`. The option is accepted on `mcp` only. `0` turns keeping off, which gives today's behaviour on the same binary. There is no environment variable. When a new state would exceed the bound, whole states are evicted, least recently used first. A state larger than the whole bound is not kept, and that call is answered as today. The default is set from the measured size of a retained state and is not fixed in this record. The name `--session-memory` is chosen because the option bounds what one session keeps, and because `--max-memory` is the name [ADR 0024](0024-opt-in-watch-mode-with-a-resident-index.md) already uses for the memory bound of the deferred watch mode.
* **Lifetime.** Kept state lives in the process and goes away with it. When the embedder is replaced, for example by the first `grep` after a `search` that loaded a single session (`Nesso::LoadEmbedder`), every kept state is dropped, including one that holds no vectors. The drop is whole-state, so no state outlives the embedder it was built with.
* **One request at a time.** The stdio loop answers one request before it reads the next, so the registry of kept states needs no lock. The embedder's worker threads run inside one call.
* **Failures.** A prepare that fails (a parse error, a model error, empty input) returns today's error and keeps nothing. The one accepted difference: a warm call can succeed where a fresh call would fail with a transient error in work the warm call no longer does, such as an error while embedding texts that the kept state already holds.
* **Unchanged surface.** Tool names, arguments, schemas and descriptions do not change, so the tool list and its pinned size stay as they are. In particular the `grep` description is not reworded here, so that before-and-after comparisons of agent sessions are not confounded by a changed tool list. Once kept state exists, its sentence "Embeds the files on every call" is no longer exact; rewording it is a separate change under the tool-list budget of ADR 0022. Results, errors, exit codes, `readOnlyHint` and the read-only promise do not change.

### Out of Scope for This Decision

* **Reusing the mapped corpus between `search` calls.** Each `search` call maps its corpus again (`MapSearchCorpus`, `src/nesso/nesso_search.cpp`), which validates the whole-file checksum (`src/core/corpus_reader.cpp`). Keeping the mapped corpus across calls in a session is deferred. It needs its own decision, because a resident mapping of a corpus file truncated in place can fail with SIGBUS, and the stale-source warnings (`StaleSources`) must still be computed on every call.
* **Reuse across sessions on disk.** The embedding cache stays as [ADR 0020](0020-local-corpus-and-embedding-cache.md) decided it.

### Consequences

* Good, because a repeated `grep` call in one session skips the read, the parse, the deduplication, the BM25 build and the embedding, and pays the query-time work only.
* Good, because identifier queries, which do not embed, also skip the read, the parse and the BM25 build, which a vector store alone (A1) would not save.
* Good, because nothing is written, and no daemon, port or new process is added.
* Good, because `0` gives today's behaviour on the same binary, which makes a before-and-after comparison clean.
* Good, because the command line keeps its streaming dense path and its memory.
* Bad, because `nesso mcp` holds memory up to the bound until the process exits, and does not release it when idle. It comes on top of the transient peak of a call that prepares.
* Bad, because there are two ways to reach one ranking: the streaming cold path and the prepared path. The shared leaf functions and the differential test below keep them equal.
* Bad, because a change to any file of a source set drops the whole state.
* Bad, because a warm call can succeed where a fresh call would fail with a transient error.
* Bad, because the racy guard and stamp checks add rules that need tests of their own.
* Neutral, because input tokens do not change: results are byte-identical, so the bytes a tool returns are the same. The gain is time.

### Confirmation

* **Differential test.** Over a matrix of inputs (plain, JSON field, directory, gzip, repeated lines, one distinct text, high cardinality), queries (natural language, identifier, no hit), modes (`auto`, `hybrid`, `dense`, `lexical`), `group`, `top_k` and `privacy`, the rank step on a prepared state equals the cold `grep` byte for byte, in every call order (dense then hybrid, lexical then dense) and across random sequences of calls and file changes (append, rewrite with the same size and modification time, delete, add a file to a directory). With a counting embedder, a second call over unchanged files embeds no text and does not read the files.
* **Stamp and racy tests.** A rewrite with the same size and modification time rebuilds. A file modified within the margin of the build is not kept. A stamp that changes between the stamp before and after the read is not kept. A directory that gains or loses a file rebuilds. A modification time in the future is not kept.
* **Bound tests.** Kept bytes never exceed the bound; a state larger than the bound is not kept and the call equals a cold one; whole states are evicted least recently used first; `0` keeps nothing; replacing the embedder destroys the states.
* **MCP and CLI.** Repeated identical calls in one session give identical results in both formats, and the tool list keeps its pinned size (`test/unit/nesso/mcp_tools_test.cpp`). Two sessions write the same bytes (`test/unit/nesso/mcp_serve_test.cpp`). `--session-memory` is accepted on `mcp` only, and an invalid value exits 2.
* **Functional.** A scenario in `test/functional/features/mcp.feature` sends the same `grep` three times in one session, then again with `--session-memory 0`, and compares stdout, at `--threads 1` and `4`.
* **Determinism.** `scripts/check-determinism` gains a session mode: one `nesso mcp` process receives several `grep` calls, and each response equals the response of a fresh process, under the default thread policy ([ADR 0003](0003-byte-identical-determinism.md)).
* **Sanitizers.** The ASan and UBSan lanes run the new tests, including one that drops the states and the embedder in both orders.
* **Measurement.** A probe in nesso-bench starts one `nesso mcp` and sends repeated `grep` calls over the 100,000-line and 1,000,000-line windows. It records per-call wall time, the effective mode, the result hash and the process peak RSS. Before the change, it runs on the current binary, which has no `--session-memory`, and that run is the control and decides whether A2 is built. After the change, it runs again on the new binary, with `--session-memory 0` as the same-binary control. Both runs are on the reference laptop. Its results are committed in nesso-bench, and the maintainer decides from them. This record sets no numeric line.

The record moves to accepted only when the after-run justifies the change and the checks above exist and pass. Changes to [docs/usage.md](../usage.md) that describe what `nesso mcp` keeps in memory land with the implementation.

## Pros and Cons of the Options

### A0. Nothing

* Good, because no new code, state or option.
* Good, because an agent can already run `index` once and repeat queries with `search`.
* Bad, because every repeated `grep` call reads, parses, builds BM25 and embeds the same files again.

### A1. Vectors only, keyed by text

* Good, because it is exact by construction: a text's vector depends only on the text ([ADR 0016](0016-embed-each-text-alone.md)).
* Good, because it is small and simple.
* Bad, because it saves the embedding only, and not the read, the parse or the BM25 build.
* Bad, because identifier queries, which do not embed, gain nothing.
* Bad, because the only reuse point in the embedding path is the disk store (`EmbedDistinct` takes the cache path only when `cache.store` is set), and the stdin flags are built only when the disk cache is on (`track_stdin = config_.cache`; `src/nesso/nesso.cpp`, `src/nesso/nesso_grep.cpp`).

### A2. Prepared state per source set

* Good, because it removes the read, the parse, the BM25 build and the embedding together.
* Good, because it helps identifier queries too.
* Good, because whole states are large and few, so evicting the least recently used whole state is simple.
* Bad, because it needs stamp-based invalidation and the racy guard to be exact.
* Bad, because it splits `grep` into two steps, and holds memory up to the bound.
* Neutral, because the command line does not use it, which keeps the CLI streaming and leaves two paths that the differential test ties together.

### A3. A corpus in memory behind `grep`

* Good, because it reuses the corpus format and the `search` code.
* Bad, because it is the largest change, and it gives ranking and deduplication a second implementation, which [ADR 0020](0020-local-corpus-and-embedding-cache.md) deferred for its per-source store until a measurement asks for it.

### A4. The disk cache in `nesso mcp`

* Good, because it reuses what exists and works across sessions.
* Bad, because it saves the embedding only.
* Bad, because it breaks "writes nothing" unless the user opts in, and it is left to a later record.

### A5. An `index` tool

* Good, because an agent indexes once and then uses `search`.
* Bad, because it adds to the tool list, which has a byte budget, and [ADR 0009](0009-command-line-contract-and-json-lines.md) chose read-only tools with no `index` tool; [ADR 0022](0022-slim-the-mcp-tool-surface.md) limits the size of the list.

## More Information

* **Order of work.** First measure repeated `grep` calls in one `nesso mcp` session on the reference laptop, with the `lexical` and `rank` trace stages of #440. Then speed up the cold BM25 build if the trace shows avoidable work. Then repeat the probe in one `nesso mcp` session with the same trace stages, and build A2 only if that measurement, taken after the cold-path change, justifies it.
* **Measured and not measured yet.** The trace of #440 shows the `lexical` stage taking most of a 1,000,000-line hybrid `grep` and `rank` little of it, and the probe of nesso-bench #83 shows a repeated `grep` in one session costing about what a fresh process costs. Both are to be repeated on the reference laptop. Still not measured: how large a retained state is, and what a warm call still costs after reuse. The probe above records the time per call and the process peak RSS. The peak RSS includes transient memory of the preparation, so it does not show what stays after a call: the retained size is measured separately, as the sum of the parts of a kept state, before the default of `--session-memory` is chosen.
* **Relation to other records.** [ADR 0024](0024-opt-in-watch-mode-with-a-resident-index.md) defers a watch mode with a resident index until the index is stored as an immutable memory-mapped structure. This record is smaller: no socket, no watching and no second process, and state lives only as long as one `nesso mcp` process. [ADR 0025](0025-small-core-with-optional-modules.md) keeps MCP in the default build; this record adds no module and no front end. It builds on [ADR 0003](0003-byte-identical-determinism.md), [ADR 0004](0004-streaming-batch-pipeline.md), [ADR 0005](0005-offline-local-data.md), [ADR 0009](0009-command-line-contract-and-json-lines.md), [ADR 0016](0016-embed-each-text-alone.md), [ADR 0020](0020-local-corpus-and-embedding-cache.md) and [ADR 0022](0022-slim-the-mcp-tool-surface.md), and supersedes none of them. The amendment of 2026-12-08 to [ADR 0020](0020-local-corpus-and-embedding-cache.md) records that memory kept inside one process is not the disk cache, and that `nesso mcp` still neither reads nor writes that cache.
* **Open for review.** The default of `--session-memory` and the margin of the racy guard.

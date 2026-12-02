---
status: "proposed"
date: "2026-12-02"
decision-makers: Lorenzo Caprari
---

# Keep a local cache of embeddings and per-source corpora

## Context and Problem Statement

`grep` embeds every distinct text of its input on every run, and nothing it computes survives the process. `grep` reads each source once, adds each line to a distinct index, and embeds whole windows of 1024 texts, most promising first (`EmbedGrepWindows`, `src/nesso/nesso_grep.cpp`; [ADR 0004](0004-streaming-batch-pipeline.md)). What it embeds is the message of the first raw line of each masked dedup key (`EmbedDistinct`, `src/nesso/nesso.cpp`; [ADR 0017](0017-embed-the-log-message-without-its-header.md)). A second `grep` of the same file pays for the same inference again. `index` followed by `search` avoids that, but only for a user who runs `index` first.

Since [ADR 0016](0016-embed-each-text-alone.md) a text's vector depends only on that text, not on its batch. That makes a per-text cache exact. Before it, a cache had to store whole batches to reproduce what a cold run computes. ADR 0016 also says vectors still depend on the CPU, because the int8 and fp32 kernels differ between AVX-512 VNNI, AVX2 and aarch64.

Four facts bound the design, and each was checked against `main` at `76239f4` and the released v0.4.0 binary:

* **A vector is 1536 bytes.** The model has 384 dimensions (`MINILM_EMBEDDING_DIMENSIONS`, `src/embed/include/embed/embed_types.hpp`) and a corpus stores them as f32 (`matrix_bytes` in `src/core/corpus_writer.cpp`). One text costs 1536 bytes of vector. A corpus stays far larger than its vectors when lines repeat, because it stores one record per line.
* **No command writes outside its output file today.** A run reads local files and writes stdout, stderr and, for `index`, the corpus ([ADR 0005](0005-offline-local-data.md)). The `nesso mcp` tools are documented as read-only (`docs/usage.md`, [ADR 0009](0009-command-line-contract-and-json-lines.md), amendment 2026-12-01).
* **`grep` does not fingerprint the model.** `identity()` hashes `model.onnx` and `vocab.txt` and is only needed by `index` and `search` (`src/embed/include/embed/embedder.hpp`, `src/nesso/nesso.cpp`). A cache key built from it makes `grep` compute it too. `sha256sum` of the 22,972,370-byte model and the vocabulary took 0.020 s on the host in [More Information](#more-information).
* **The header does not record everything that changes a vector.** The policy block holds the model, quantization, vocabulary, dimensions, prefix, text rule, token limit, truncation and batch values (`MakeCorpusPolicy`, `src/nesso/nesso.cpp`; [ADR 0015](0015-index-migration-and-the-model-header.md)). It does not record the nesso build, the ONNX Runtime version, the tokenizer code, or the CPU, and each of those can change a vector.

Should nesso keep a local cache, what should be in it, and how is a hit kept exactly equal to a cold run?

## Decision Drivers

* A hit reproduces what a cold run computes, so stdout and exit codes do not change ([ADR 0003](0003-byte-identical-determinism.md), [ADR 0009](0009-command-line-contract-and-json-lines.md)). A wrong hit is worse than a miss.
* The cache stores data derived from the user's logs, which can contain secrets ([ADR 0005](0005-offline-local-data.md)). It must not widen who can read them, and it stays on the machine.
* Cache trouble never fails or blocks a command. A command with an unusable cache behaves as if it had none, with a warning on stderr.
* The cache is disposable and its layout is versioned. Anything that cannot be rebuilt does not belong in it.
* A new flag or environment variable is additive ([ADR 0009](0009-command-line-contract-and-json-lines.md)). Changing what a command writes by default is a larger step than adding an option.
* Disk use is bounded and predictable.

## Considered Options

**A. What is cached**

* A0. Nothing. Users run `index` and `search`.
* A1. An embedding store: one vector per embedded text.
* A2. A1, and a per-source corpus store: a v3 corpus written by the existing writer, for each source.
* A3. A per-source corpus store only.
* A4. Embedding entries per planned batch, keyed by the batch contents.

**B. What a vector's key contains**

* B1. The policy block as a corpus header records it.
* B2. B1, and the facts it lacks: the nesso build, the ONNX Runtime version, the CPU class and a cache-format number.

**C. How a source is identified (A2 and A3 only)**

* C1. Path, size and modification time: the same facts a corpus already trusts for its sources (`SourceInfo`, `src/core/include/core/corpus_index.hpp`).
* C2. C1, and a digest of the whole source's bytes.

**D. Stdin**

* D1. Never read from or written to the cache.
* D2. Cached in the embedding store by text, like any other input.

**E. Where it lives**

* E1. `$XDG_CACHE_HOME/nesso`, falling back to `~/.cache/nesso`.
* E2. Next to the source or the `-o` file.
* E3. A directory named by the user, with no default.

**F. When it is used (open)**

* F1. Opt-in: off unless the user passes `--cache` or sets an environment variable.
* F2. On by default: `--no-cache` or an environment variable turns it off.

**G. How big it may grow (open)**

* G1. A fixed byte cap with a default, settable by the user, evicting the least recently used entries.
* G2. A fraction of the free space on the cache's file system.
* G3. A cap sized for one run at nesso's own limits: `MAX_DISTINCT` is 1,000,000 distinct texts, so 1,536,000,000 bytes of vectors (`src/core/corpus_detail.hpp`).
* G4. No cap. The user clears the directory.

## Decision Outcome

Chosen for A to E: **A1, with A2 only after a measurement, and B2, C2, D1 and E1.** Two points are **open** and are not decided by this record: F, whether the cache is opt-in or on by default, and G, its size cap. Each is set out below with a recommendation. The record stays proposed until both are decided, and any later decision is an amendment to it.

* **A: A1, and A2 only if a measurement asks for it.** The embedding store removes the cost that dominates on the measured host: a `grep` of the 10,000-line profile log took about as long as `index` of it (3.7 s against 3.9 s, [More Information](#more-information)), and both are embedding. The per-source corpus store saves parsing and building the lexical section, and no measurement shows that is worth a second store. So the embedding store ships first, with a benchmark that times a warm `grep`. The corpus store ships only if that benchmark shows parse and index-build time that a user would notice. It also needs a `grep` path that reads a corpus and prints the bytes a cold `grep` prints, which is a second implementation to keep equal. A4 is declined: ADR 0016 made batch-keyed entries unnecessary, and they hit less often.
* **B: B2.** The namespace of every entry is a digest of the policy keys that can change a vector (every key except `bm25`, `lexical.terms`, `dedup` and `mask`), the nesso version, the ONNX Runtime version, the CPU architecture and the instruction-set class that selects its kernels (ADR 0016), and a cache-format number. A release or a CPU change starts cold. That costs one cold run and removes the risk of a stale hit after a tokenizer or runtime change. An entry's key is the SHA-256 of the exact message text that is embedded. A unit test fails when `MakeCorpusPolicy` gains a key that is in neither list, so a new key cannot be forgotten.
* **C: C2, for A2.** A per-source entry holds a corpus whose source table names the path, so the key includes the path as given, size, modification time in nanoseconds, and a digest of the content. The digest closes the case C1 shares with every corpus today: a rewrite that keeps size and mtime. Reading the source to hash it is a sequential read that `grep` does anyway.
* **D: D1.** Piped input is the usual route for sensitive logs and has no path the user can later find and clear. Stdin is neither looked up nor stored. A gzip or archive member is cached under its container file.
* **E: E1.** The directory is created `0700` and its files `0600`. On open, a directory that another user owns, or that is group- or world-writable, disables the cache with a warning. Writing next to a source (E2) fails on read-only log directories such as `/var/log`. E3 gives no default.

Behaviour, for any option chosen on F and G:

* **Entries.** An entry holds the vector and a checksum of it. An entry that is missing, truncated or fails its checksum is a miss, and is deleted. A hit and a miss print the same stdout and exit with the same status. Cache messages go to stderr, and their wording is not stable.
* **Publishing.** A writer writes a temporary file in the same directory and renames it into place, the rename that `ReplaceFileAtomically` does for the corpus writer (`src/platform/file.cpp`). Entries are immutable, so readers take no lock. Two writers of one key write the same bytes, because a key fixes the vector.
* **Locking.** Eviction and size accounting hold an advisory lock on one file in the cache root. A process that cannot take it at once skips eviction for that run. It never waits, so a cache can slow a command only by its own I/O.
* **Failure.** A cache that cannot be created, read or written (read-only home, full disk, wrong owner) is disabled for the run, with one stderr line, and the command exits as it would without a cache. `nesso mcp` keeps its read-only promise unless started with the cache option, and `docs/usage.md` says so when the cache lands.
* **What is stored.** Hashes, vectors and, for A2, corpora. A corpus contains log text and paths. The embedding store contains no log text, but a vector is derived from a line, so it is still data from the user's logs. A SHA-256 of a short or predictable line can be confirmed by guessing the line, so the cache has the same sensitivity as the logs it came from.
* **Layout.** Entries live under a versioned directory, so the layout can change by bumping the number and starting cold. One file per vector, one file per window, and packed segment files differ in file count and in space lost to file system blocks. That choice is left to the implementation record and does not affect any decision here.
* **Out of scope.** A `clean` command, and moving `index` onto the cache. The directory is plain files that can be removed by hand.

### The two open decisions

**F. Opt-in or on by default.** Neither is decided.

| | F1. Opt-in (`--cache`) | F2. On by default (`--no-cache`) |
| --- | --- | --- |
| First run | Unchanged. | Unchanged, plus a write of the entries. |
| Repeat runs | Fast only for users who know the option. | Fast for everyone. |
| What `grep` writes | Nothing, until asked. | Files under the user's cache directory, from the first run. |
| [ADR 0005](0005-offline-local-data.md) | A user who never asks never has derived data on disk. | Derived data from every log a user greps stays on disk until cleared. |
| `nesso mcp` | Stays read-only unless started with the option. | Must be read-only by exception, or its documentation changes. |
| Compatibility | Additive. | A new default behaviour, and the flag is additive. |
| Changing later | Moving to on-by-default later changes only what the command writes, not its stdout or exit codes. | Moving back to opt-in later removes a behaviour users may rely on. |
| Cost of a mistake | A slower repeat run. | Unexpected files on disk, possibly on a shared or synced home. |

Recommendation: **F1.** The choice that is hard to undo is the default: turning it on later is a small step, and turning it off later is not. With F1 the first release of the cache can be measured on real use before it writes anything unasked. The option and environment variable names are left to the implementation record.

**G. Size cap.** Neither the form nor the value is decided. Arithmetic, not a proposal: at 1536 bytes a vector, 1 GiB holds 699,050 vectors, ignoring per-entry overhead. A run at nesso's own distinct-text limit needs 1,536,000,000 bytes, about 1.43 GiB. The profile log in [More Information](#more-information) has 9,013 distinct texts and needs 13,843,968 bytes.

| | G1. Fixed bytes | G2. Fraction of free space | G3. One run at nesso's limits | G4. No cap |
| --- | --- | --- | --- | --- |
| Predictable | Yes: the same on every machine. | No: it moves with the disk. | Yes. | No. |
| Protects a small disk | Only if the default is small. | Yes. | No: 1.43 GiB is large for some hosts. | No. |
| A run at the limits fits | Only if the cap is at least that big. | Depends on the disk. | Yes. | Yes. |
| Needs a number from Lorenzo | Yes. | Yes (a fraction). | No: it is derived from `MAX_DISTINCT`. | No. |
| Needs eviction code | Yes (LRU). | Yes (LRU). | Yes (LRU). | No. |
| Failure mode | Hot entries are evicted by a large run. | The cache shrinks without warning. | A large cache on a small disk. | The disk fills. |

Recommendation: **G1**, a fixed byte cap with least-recently-used eviction and a user setting, with the default chosen after the first implementation has measured entry counts on real logs. Until then no default is proposed, and the example above is not one. If a number is wanted now, G3 is the one that can be justified from the code, and it is generous.

### Consequences

* Good, because a repeat `grep` skips inference for every text it has seen, including after a file grows, and across files that share lines.
* Good, because a hit is exact: the key holds the text, the model, the vocabulary, the runtime and the CPU class, and a changed byte of any of them is a miss.
* Good, because the cache cannot make a command fail, and with F1 it writes nothing unless asked.
* Good, because the per-source store waits for a measurement instead of adding a second `grep` path first.
* Bad, because every release and every CPU change starts cold.
* Bad, because the cache holds derived data from the user's logs. It adds an artifact to protect, and the `0700` check protects it only on file systems that honour permissions.
* Bad, because `grep` now fingerprints the model files when the cache is on, which is a read of 22,972,370 bytes (0.020 s on the measured host) that it did not do before.
* Bad, because an extra lock file and eviction code are new state to test.
* Neutral, because an attacker who can write the user's cache directory can already replace the user's files. The checksum guards against corruption, not against that attacker.

### Confirmation

* A unit test that changes each namespace field in turn and expects a different namespace, and one that fails when `MakeCorpusPolicy` gains an unclassified key.
* `scripts/check-determinism` runs a warm and a cold `grep` and an `index` of the same input at `NESSO_THREADS=1` and at the logical CPU count, and requires identical corpus bytes and stdout.
* A fuzz target for the entry parser, next to `test/fuzz/fuzz_corpus.cpp`, with seeds for truncated and checksum-failing entries.
* Functional scenarios: a second `grep` hits; stdin does not write; a read-only cache directory warns and exits as without a cache; a directory with the wrong owner or mode disables the cache; concurrent runs on one cache print the same bytes.
* A `scripts/bench` tier that times a warm `grep`, which decides whether the per-source store ships.

## Pros and Cons of the Options

### A0. Nothing

* Good, because there is no new state or code.
* Bad, because every `grep` of the same file pays for inference again.

### A1. Embedding store

* Good, because it is exact by construction since ADR 0016, and it hits after an append or across files.
* Good, because it needs no change to the corpus format or to the output of any command.
* Neutral, because it does not skip parsing.
* Bad, because it stores data derived from the logs.

### A2. A1 and a per-source corpus store

* Good, because a repeated `grep` could skip parsing and the lexical build as well.
* Bad, because it needs a corpus-backed `grep` that prints a cold run's bytes, with its own tests, and the gain is unmeasured.
* Bad, because the stored corpus holds log text and paths.

### A3. Per-source corpus store only

* Good, because it is one store.
* Bad, because an appended file misses completely, and the embeddings are not shared between files.

### A4. Per-batch entries

* Good, because it reproduces a batch's vectors, which mattered before ADR 0016.
* Bad, because ADR 0016 removed that need, a batch changes when any text before it is added, and a hit then requires the whole window to match.

### B1. Policy block only

* Good, because the key equals what the corpus header already records.
* Bad, because the header does not record the runtime, the tokenizer code or the CPU, so a stale hit is possible.

### B2. Policy block and runtime facts

* Good, because a stale hit needs a change that none of the fields sees.
* Bad, because a release or a CPU change starts cold.

### C1. Path, size, modification time

* Good, because it is what a corpus trusts today and costs no read.
* Bad, because a rewrite that keeps size and mtime is not seen.

### C2. C1 and a content digest

* Good, because it is exact.
* Bad, because it reads the source in full before it can hit. Hashing speed is not measured.

### D1. Stdin never cached

* Good, because piped input leaves nothing on disk and there is one rule.
* Bad, because repeated runs on the same piped input pay again.

### D2. Stdin cached by text

* Good, because repeated lines hit.
* Bad, because it persists data from input the user did not choose to keep.

### E1. XDG cache directory

* Good, because it is the usual place, is private to the user, and works for read-only sources.
* Bad, because it may be on a network or synced home.

### E2. Next to the source or output

* Good, because the cache goes with the file.
* Bad, because it writes into directories that may be read-only or shared.

### E3. A directory the user names

* Good, because the user controls the location.
* Bad, because there is no default, so the cache is off until configured.

## More Information

Sizes and times below come from one host (Intel Xeon, 8 logical CPUs, `NESSO_THREADS=4`), the released v0.4.0 `amd64` binary from `scripts/fetch-released-nesso 0.4.0`, and its own model files. They are one run each, not a benchmark. The inputs are the seeded generators in `scripts/bench`: `write_profile_log(path, 10000)` for the profile log, and `generate_logdir(root, lines=N)` for the log directory. The corpus counts come from the header: distinct count at byte 56, matrix offset at byte 48.

| Input | Lines | Input bytes | Distinct texts | Corpus bytes | Vector bytes |
| --- | --- | --- | --- | --- | --- |
| Profile log | 10,000 | 391,431 | 9,013 | 15,212,032 | 13,843,968 |
| Log directory, 47 files | 20,000 | 1,565,888 | 164 | 2,848,576 | 251,904 |
| Log directory, 47 files | 100,000 | 7,834,846 | 549 | 13,734,848 | 843,264 |

The vector bytes equal the distinct count times 1536. The profile log is high-cardinality, so its corpus is mostly vectors, and an embedding store holds the same 13,843,968 bytes. The log directory repeats lines, so its corpus is mostly line records and its vectors are a small share. That is the case where a per-source corpus store would be larger than the embedding store.

On the profile log, `index` took 3.9 s and a `grep` for `connection timeout` took 3.7 s. These are single runs on a shared host. They show only that, here, `grep` is dominated by embedding and not by parsing.

This record builds on [ADR 0015](0015-index-migration-and-the-model-header.md) for the header keys, [ADR 0016](0016-embed-each-text-alone.md) for per-text exactness and the CPU caveat, [ADR 0017](0017-embed-the-log-message-without-its-header.md) for what is embedded, and [ADR 0005](0005-offline-local-data.md) and [ADR 0009](0009-command-line-contract-and-json-lines.md) for local data and the stable contract. It supersedes none of them. The implementation lands in a later release, after the two open points are decided.

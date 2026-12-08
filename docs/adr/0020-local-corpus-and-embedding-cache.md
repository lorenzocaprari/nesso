---
status: "accepted"
date: "2026-12-04"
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
* **The version string does not identify a source tree.** The build version is `NESSO_VERSION`, plus `+g` and the first 12 hex digits of `HEAD` unless `HEAD` is exactly the tag `vX.Y.Z` (`CMakeLists.txt`). The binary reports it as `VERSION_TEXT`, which is `0.0.0` when the build defines none (`src/cli/include/cli/version.hpp`). CMake reads the revision from `HEAD` and never looks at the working tree, so two builds at one commit, or at one release tag, report the same version when only one has uncommitted tokenizer, parser or embedding changes. They can produce different vectors.
* **Some options change the indexed text.** `--json-field` selects the string that is embedded, stored and printed. `--archive-max-entry-bytes`, `--archive-max-bytes`, `--archive-max-entries` and `--archive-max-ratio` decide whether an archive or gzip source is read at all (`AddArchiveLimits`, `src/cli/cli_parser.cpp`). A per-source entry that ignores them could hit where a cold run prints different text or exits 2.

Should nesso keep a local cache, what should be in it, and how is a hit kept exactly equal to a cold run?

## Decision Drivers

* A hit reproduces what a cold run computes, so stdout and exit codes do not change ([ADR 0003](0003-byte-identical-determinism.md), [ADR 0009](0009-command-line-contract-and-json-lines.md)). A wrong hit is worse than a miss.
* A build is identified by the content of its sources, not by a label. A build whose identity is unknown does not use the cache.
* Every option that changes parsing, source validation, or the embedded, stored or printed text is in a key or a namespace. An option that only changes how a result is displayed is not.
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
* B2. B1, and the facts it lacks: the nesso version string, the ONNX Runtime version, the CPU class and a cache-format number.
* B3. B2, and a digest of the nesso sources, so that a build is identified by content. A build without the digest does not use the cache.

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

**F. When it is used**

* F1. Opt-in: off unless the user passes `--cache` or sets an environment variable.
* F2. On by default: `--no-cache` or an environment variable turns it off.

**G. How big it may grow**

* G1. A fixed byte cap with a default, settable by the user, evicting the least recently used entries.
* G2. A fraction of the free space on the cache's file system.
* G3. A cap sized for one run at nesso's own limits: `MAX_DISTINCT` is 1,000,000 distinct texts, so 1,536,000,000 bytes of vectors (`src/core/corpus_detail.hpp`).
* G4. No cap. The user clears the directory.

## Decision Outcome

Chosen option: **A1, with A2 only after a measurement, and B3, C2, D1, E1, F1 and G1.** F and G were left open when this record was first written and are settled in [Amendment 2026-12-04](#amendment-2026-12-04).

* **A: A1, and A2 only if a measurement asks for it.** The embedding store removes the cost that dominates on the measured host: a `grep` of the 10,000-line profile log took about as long as `index` of it (3.7 s against 3.9 s, [More Information](#more-information)), and both are embedding. The per-source corpus store saves parsing and building the lexical section, and no measurement shows that is worth a second store. So the embedding store ships first, with a benchmark that times a warm `grep`. The corpus store ships only if that benchmark shows parse and index-build time that a user would notice. It also needs a `grep` path that reads a corpus and prints the bytes a cold `grep` prints, which is a second implementation to keep equal. A4 is declined: ADR 0016 made batch-keyed entries unnecessary, and they hit less often.
* **B: B3.** The namespace of every entry is a digest of the policy keys that can change a vector (every key except `bm25`, `lexical.terms`, `dedup` and `mask`), the nesso version, the build's source digest, the ONNX Runtime version, the CPU architecture and the instruction-set class that selects its kernels (ADR 0016), and a cache-format number. A release, a source change or a CPU change starts cold. That costs one cold run and removes the risk of a stale hit after a tokenizer or runtime change. An entry's key is the SHA-256 of the exact message text that is embedded. A unit test fails when `MakeCorpusPolicy` gains a key that is in neither list, so a new key cannot be forgotten.
  * **The nesso version** is `VERSION_TEXT` (`src/cli/include/cli/version.hpp`): `X.Y.Z` when `HEAD` is the tag `vX.Y.Z`, `X.Y.Z+g<12 hex digits of HEAD>` otherwise, and `0.0.0` when the build defines none. It labels the build and enters the namespace, but it does not identify one: it ignores uncommitted files.
  * **The source digest** identifies the build. It is the SHA-256 of every file under `src/`, taken in sorted order of the path relative to the repository root, over each path and its bytes. CMake computes it when it configures, and the files are configure dependencies, so an edit makes the next build recompute it. It is compiled into the binary next to the version. It does not call git, so it is the same for a clean checkout, a dirty one and a source tarball, and the same for two builds of the same bytes. A dirty tree with a changed tokenizer has a different digest from the clean tree at the same commit, so the two never share a namespace. It covers all of `src/` and not a list of embedding files, because the rule versions (`HEADER_RULE_VERSION`, `MASK_RULE_VERSION`) are bumped by hand and a parser or tokenizer change can miss them. A change that does not alter a vector, such as help text, still starts cold, and that is accepted.
  * **If the identity is unavailable, the cache is off.** A build with no digest (for example a plain `cmake` configure without the Conan toolchain, where the version is also `0.0.0`), or with a digest that is empty or not 64 hex digits, never reads or writes the cache. The command prints one stderr line and behaves as without a cache.
  * **What the digest does not cover:** the compiler and its flags. They are not sources. The determinism checks in [Confirmation](#confirmation) are what test them.
* **C: C2, for A2, with the options below.** A per-source entry holds a corpus whose source table names the path, so the key includes the path as given, size, modification time in nanoseconds, and a digest of the content. The digest closes the case C1 shares with every corpus today: a rewrite that keeps size and mtime. Reading the source to hash it is a sequential read that `grep` does anyway. The key also holds the options that change what the source yields, in the next bullet.
* **Options: every option that changes the text is in the key or the namespace.** A hit must reproduce the stdout and exit status of a cold run, byte for byte, for every combination of these options. The embedding store (A1) is keyed by the embedded message text, and `grep` parses its sources on every run, so every option that selects or limits text acts before the key exists and no option is added to an A1 key. A per-source entry (A2) stores what the parse produced, so these enter its key:
  * `--json-field`, as given, including the default `message`. It selects the string that is embedded, stored and printed. A source that is not read as JSON ignores it, and the key still holds it, so a hit never depends on that rule.
  * For an archive or gzip source, the four limits `--archive-max-entry-bytes`, `--archive-max-bytes`, `--archive-max-entries` and `--archive-max-ratio`. A source that exceeds a limit exits 2 and is never stored, so a hit cannot skip a limit that a cold run would fail on. A plain text source has no limit in its key.

  The namespace already holds `embed.text`, `truncate`, `tokens.max` and the model keys, which cover the header rule, the cut at 4096 code points and the model. `--model-dir` and `NESSO_MODEL_DIR` act through `model.sha256` and `vocab.sha256`. These options change only what is shown, so they are in neither: `--privacy`, `--reveal-values`, `--trace`, `--group`, `--json`, `-k`, `--mode`, `--provisional`, `--quiet` and `--threads`. A hit and a cold run give them the same parsed lines, so they render the same bytes ([ADR 0019](0019-hide-variable-values-on-request.md) stores nothing masked). `overview` loads no model and does not use the cache. A new option that changes parsing, source validation or text goes into the key or the namespace. A unit test lists every option of `grep` and `index` as keyed or display-only and fails on one it does not know.
* **D: D1.** Piped input is the usual route for sensitive logs and has no path the user can later find and clear. Stdin is neither looked up nor stored. A gzip or archive member is cached under its container file.
* **E: E1.** The directory is created `0700` and its files `0600`. On open, a directory that another user owns, or that is group- or world-writable, disables the cache with a warning. Writing next to a source (E2) fails on read-only log directories such as `/var/log`. E3 gives no default.
* **F: F1.** The cache is off unless the user passes `--cache` or sets the environment variable. A run then still writes only stdout, stderr and, for `index`, the corpus, unless the user asks for the cache ([ADR 0005](0005-offline-local-data.md)). With F1, `nesso mcp` stays read-only (`docs/usage.md`, [ADR 0009](0009-command-line-contract-and-json-lines.md)): it writes nothing unless started with the cache option, so that promise needs no exception. Common developer tools (pip, npm, cargo, ccache) cache by default under the user's cache directory; nesso does not, because the entries are vectors derived from the user's logs, which can contain secrets. A later move to on-by-default is a new record; it would change only what the command writes, not stdout or exit codes. The option and environment variable names are left to the implementation record.
* **G: G1.** A fixed byte cap, settable by the user, evicting the least recently used entries. The default is 1.5 GiB (1,610,612,736 bytes). One run at nesso's distinct-text limit needs `MAX_DISTINCT` times 1,536 = 1,536,000,000 bytes of vectors, about 1.43 GiB (`MAX_DISTINCT` is 1,000,000 in `src/core/corpus_detail.hpp`; a vector is 384 f32 dimensions, `MINILM_EMBEDDING_DIMENSIONS` in `src/embed/include/embed/embed_types.hpp`, stored as `distinct_count * dimensions * sizeof(float)` in `src/core/corpus_writer.cpp`). 1.5 GB as 1,500,000,000 bytes would fall 36,000,000 bytes short of that run, before per-entry overhead. 1.5 GiB leaves 74,612,736 bytes, about 71 MiB, for that overhead. The profile log in [More Information](#more-information) has 9,013 distinct texts and needs 13,843,968 bytes (about 13.8 MB).

Behaviour:

* **Entries.** An entry lives under its namespace, which includes the build identity, and its key is complete as set out above. An entry holds the vector and a checksum of it. An entry that is missing, truncated or fails its checksum is a miss, and is deleted. A hit and a miss print the same stdout and exit with the same status. Cache messages go to stderr, and their wording is not stable.
* **Publishing.** A writer writes a temporary file in the same directory and renames it into place, the rename that `ReplaceFileAtomically` does for the corpus writer (`src/platform/file.cpp`). Entries are immutable, so readers take no lock. Two writers of one key write the same bytes, because a key fixes the vector.
* **Locking.** Eviction and size accounting hold an advisory lock on one file in the cache root. A process that cannot take it at once skips eviction for that run. It never waits, so a cache can slow a command only by its own I/O.
* **Failure.** A cache that cannot be created, read or written (read-only home, full disk, wrong owner) is disabled for the run, with one stderr line, and the command exits as it would without a cache. With F1, `nesso mcp` keeps its read-only promise and needs no exception: it writes nothing unless started with the cache option, and `docs/usage.md` says so when the cache lands.
* **What is stored.** Hashes, vectors and, for A2, corpora. A corpus contains log text and paths. The embedding store contains no log text, but a vector is derived from a line, so it is still data from the user's logs. A SHA-256 of a short or predictable line can be confirmed by guessing the line, so the cache has the same sensitivity as the logs it came from.
* **Layout.** Entries live under a versioned directory, then under their namespace directory, so the layout can change by bumping the number and starting cold. A per-source entry (A2) holds the per-source key above, with its options, in the entry. One file per vector, one file per window, and packed segment files differ in file count and in space lost to file system blocks. That choice is left to the implementation record and does not affect any decision here.
* **Out of scope.** A `clean` command, and moving `index` onto the cache. The directory is plain files that can be removed by hand.

### Consequences

* Good, because a repeat `grep` skips inference for every text it has seen, including after a file grows, and across files that share lines.
* Good, because a hit is exact: the key holds the text, the model, the vocabulary, the runtime, the CPU class and the build's source digest, and a changed byte of any of them is a miss.
* Good, because a build with uncommitted changes never shares entries with a clean build of the same commit, and a build with no identity does not use the cache.
* Good, because every option that changes text is in a key, and the rest is display only, with one rule for a new option.
* Good, because the cache cannot make a command fail, and with F1 it writes nothing unless asked.
* Good, because a fixed 1.5 GiB cap is the same on every machine, is large enough for one run at `MAX_DISTINCT`, and the user can set another size.
* Good, because the per-source store waits for a measurement instead of adding a second `grep` path first.
* Bad, because every release, every source change and every CPU change starts cold, including a change that cannot alter a vector.
* Bad, because the configure step reads every file under `src/` to compute the digest.
* Bad, because the digest does not see the compiler or its flags.
* Bad, because the cache holds derived data from the user's logs. It adds an artifact to protect, and the `0700` check protects it only on file systems that honour permissions.
* Bad, because `grep` now fingerprints the model files when the cache is on, which is a read of 22,972,370 bytes (0.020 s on the measured host) that it did not do before.
* Bad, because an extra lock file and eviction code are new state to test.
* Bad, because opt-in means a repeat `grep` stays slow until the user passes `--cache`.
* Bad, because 1.5 GiB can be large for a small disk; the user can lower the cap.
* Neutral, because an attacker who can write the user's cache directory can already replace the user's files. The checksum guards against corruption, not against that attacker.

### Confirmation

* A unit test that changes each namespace field in turn and expects a different namespace, and one that fails when `MakeCorpusPolicy` gains an unclassified key.
* A CMake test that the source digest changes when one byte under `src/` changes, is equal for equal bytes in two directories, and is absent when it cannot be computed. A unit test that an absent or malformed digest disables the cache with one stderr line.
* A unit test that lists every option of `grep` and `index` as keyed or display-only and fails on an option it does not list.
* For `--json-field` and each `--archive-max-*` limit: a cold run, then a hit with the same value that prints the same bytes, then a run with a different value that is a miss and prints what a cold run with that value prints, including exit 2 when a limit is exceeded. For each display-only option, a hit prints the bytes of a cold run.
* `scripts/check-determinism` runs a warm and a cold `grep` and an `index` of the same input at `NESSO_THREADS=1` and at the logical CPU count, and requires identical corpus bytes and stdout.
* A fuzz target for the entry parser, next to `test/fuzz/fuzz_corpus.cpp`, with seeds for truncated and checksum-failing entries.
* Functional scenarios: a second `grep` hits; stdin does not write; a read-only cache directory warns and exits as without a cache; a directory with the wrong owner or mode disables the cache; concurrent runs on one cache print the same bytes.
* A `scripts/bench` tier that times a warm `grep`, which decides whether the per-source store ships.

## Amendment 2026-12-04

F and G are no longer open. The record is accepted.

**F. Opt-in or on by default.** Chosen: **F1**, opt-in with `--cache` or an environment variable.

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

F1 was chosen because a user who never asks never has derived data on disk, which
matches what a run writes today ([ADR 0005](0005-offline-local-data.md): stdout,
stderr and, for `index`, the corpus), and because `nesso mcp` can keep its
read-only promise without an exception ([ADR 0009](0009-command-line-contract-and-json-lines.md),
`docs/usage.md`). Developer tools such as pip, npm, cargo and ccache cache by
default under the user's cache directory; nesso departs from that because the
cache holds vectors derived from the user's logs, which can contain secrets.
Turning the cache on by default later is a new record, not an unrecorded change
of this one. The option and environment variable names remain with the
implementation record.

**G. Size cap.** Chosen: **G1**, a fixed byte cap with least-recently-used eviction
and a user setting. The default is 1.5 GiB (1,610,612,736 bytes).

| | G1. Fixed bytes | G2. Fraction of free space | G3. One run at nesso's limits | G4. No cap |
| --- | --- | --- | --- | --- |
| Predictable | Yes: the same on every machine. | No: it moves with the disk. | Yes. | No. |
| Protects a small disk | Only if the default is small. | Yes. | No: 1.43 GiB is large for some hosts. | No. |
| A run at the limits fits | Only if the cap is at least that big. | Depends on the disk. | Yes. | Yes. |
| Needs a number from Lorenzo | Yes. | Yes (a fraction). | No: it is derived from `MAX_DISTINCT`. | No. |
| Needs eviction code | Yes (LRU). | Yes (LRU). | Yes (LRU). | No. |
| Failure mode | Hot entries are evicted by a large run. | The cache shrinks without warning. | A large cache on a small disk. | The disk fills. |

Arithmetic, not a new measurement: at 1536 bytes a vector, 1 GiB holds 699,050
vectors, ignoring per-entry overhead. A run at nesso's own distinct-text limit
needs 1,536,000,000 bytes, about 1.43 GiB (`MAX_DISTINCT` is 1,000,000 in
`src/core/corpus_detail.hpp`). A default of 1.5 GB (1,500,000,000 bytes) would
not hold that run. 1.5 GiB does, with 74,612,736 bytes (about 71 MiB) left for
per-entry overhead. The profile log in [More Information](#more-information)
has 9,013 distinct texts and needs 13,843,968 bytes (about 13.8 MB).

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
* Bad, because the version string ignores uncommitted files, so two builds at one commit can share a namespace and differ in vectors.

### B3. B2 and a digest of the sources

* Good, because the build is identified by content, so a dirty tree and a clean one never share a namespace.
* Good, because it needs no git, and works for a tarball.
* Neutral, because it does not see the compiler or its flags.
* Bad, because any change under `src/` starts cold, and configure reads those files.

### C1. Path, size, modification time

* Good, because it is what a corpus trusts today and costs no read.
* Bad, because a rewrite that keeps size and mtime is not seen.

### C2. C1 and a content digest

* Good, because it is exact for the bytes of the source.
* Bad, because it reads the source in full before it can hit. Hashing speed is not measured.
* Bad, because the bytes alone do not fix what is read from them, so the options that change that are keyed with it (see Decision Outcome).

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

The build version was checked against `CMakeLists.txt` and `src/cli/include/cli/version.hpp`, and the options against `src/cli/cli_parser.cpp`, all at `76239f4`.

This record builds on [ADR 0015](0015-index-migration-and-the-model-header.md) for the header keys, [ADR 0016](0016-embed-each-text-alone.md) for per-text exactness and the CPU caveat, [ADR 0017](0017-embed-the-log-message-without-its-header.md) for what is embedded, and [ADR 0005](0005-offline-local-data.md) and [ADR 0009](0009-command-line-contract-and-json-lines.md) for local data and the stable contract. It supersedes none of them. The implementation lands in a later release.

## Amendment 2026-12-06

The embedding cache stays opt-in, and `nesso mcp` still does not use it. An embedding `search`, including from `nesso mcp`, may write the model digest under the state directory in [ADR 0005](0005-offline-local-data.md). That file is not derived from log text. A directory another user owns, or that group or others can write, is not used.

## Amendment 2026-12-08

[ADR 0026](0026-keep-prepared-grep-input-in-memory-for-the-life-of-an-mcp-session.md) (proposed) considers keeping prepared `grep` input in the memory of one `nesso mcp` process for the life of that process. That is not this cache: nothing is written, and the state goes away when the process exits. `nesso mcp` still does not use the embedding cache.

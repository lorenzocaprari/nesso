---
status: "proposed"
date: "2026-10-28"
decision-makers: Lorenzo Caprari
---

# Keep a stable command-line contract and add JSON Lines output

## Context and Problem Statement

Scripts depend on the exit status and on stdout. `src/cli/cli_parser.cpp` registers `grep`, `index`, and `search`, plus `-V`/`--version` and `--verbose`. `--json-field` is on `grep` and `index`; `-k`/`--top-k` is on `grep` and `search`; `--quiet` is on `grep` and `index`; `--threads` and `--model-dir` are on all three; `-o`/`--output` is `index`; `-i`/`--index` is `search`. Omitted `--threads` reads `NESSO_THREADS`; omitted `--model-dir` reads `NESSO_MODEL_DIR` (`src/nesso/model_paths.cpp`). No command accepts `--json`. There is no `clean` subcommand. What is stable, what does `--json` print, when is stdin read, where does the `search` corpus go, and when is stdout coloured?

## Decision Drivers

* A caller can use the exit status and stdout without reading stderr.
* The JSON printer still finishes when `source` or `text` is not UTF-8.
* The same input, binary, and model keep the bytes [ADR 0003](0003-byte-identical-determinism.md) requires.
* A new JSON key does not break a reader that ignores unknown keys.

## Considered Options

* JSON Lines: one object per match, each with `schema_version`
* One JSON document per run: a header object and a `matches` array
* No JSON; the text line is the only contract

## Decision Outcome

Chosen option: "JSON Lines: one object per match, each with `schema_version`", because a line can be read before the process exits, and text mode is already one line per match.

**Today** (`src/cli/cli.cpp`, `src/main.cpp`, `src/nesso/nesso.cpp`). `--help` and `--version` exit 0 and write stdout; `--version` leaves stderr empty (`test/functional/features/harness.feature`, `test/functional/features/errors.feature`). `grep` and `search` exit 0 when ranking prints matches, and 1 when there is nothing to rank: zero `grep` chunks (`EmptyInput`) or a `search` corpus with zero chunks (`the corpus is empty`). A successful rank of a non-empty input prints up to `-k` lines and exits 0. There is no score cutoff. `failureStatus` maps `NoMatches` to 1 with an empty `message()`. `index` exits 0 when the write succeeds, and stderr is `Indexed <n> chunks into '<path>'.` Zero chunks exit 1 with an actionable stderr reason, stdout stays empty, and the corpus is not created or replaced (`test/functional/features/index_search.feature`). The `src/cli/cli_parser.cpp` footer says 0 when matches are printed or a corpus is written, 1 when there is nothing to search or index, and 2 on error. `docs/usage.md` states the same rule. Usage errors, including `-k 0` and a bad `NESSO_THREADS`, and every other failure exit 2 ([#69](https://github.com/lorenzocaprari/nesso/pull/69), [#73](https://github.com/lorenzocaprari/nesso/pull/73)). `grep` and `index` require a path; `-` is explicit stdin. `search` requires `-i`/`--index` and takes no positional corpus. There is no `--color`. `index -o` is required, and an `-o` value of `-` names a file.

For `grep`, `index`, and `search`, stdout carries match lines only. Skip and truncation counts, stale-source warnings, the index summary, progress, and errors go to stderr. Progress runs for `grep` and `index` only when stderr is a tty and `--quiet` is absent (`src/nesso/nesso.cpp`). `NESSO_TRACE=1` adds one stderr JSON line (`src/nesso/include/nesso/trace.hpp`). One non-stdin source prints `line N: ` or `element N: ` with a `{:.4f}` score. `element` is a JSON array slot. The `source:` prefix is used when more than one source was ranked, or the source is `-` (`grep` counts paths that produced a chunk; `search` counts corpus sources). Order is score descending, then ascending input ordinal (`Nesso::grep`, `core::topK` in `src/core/include/core/top_k.hpp`). The printer writes the stored `source` and `text`.

**Decided here.** Rules that **Today** does not already describe are not in `src/` yet.

* Zero-chunk `nesso index` exits 1 and writes an actionable stderr reason: why no chunk was produced. The corpus is not created or replaced.
* `--json` on `grep` and `search` prints one object per line. Keys, in order: `schema_version` (1), `rank` (from 1, same order), `source` (always; path as given, or `-`; for `search`, the path `index` stored), `kind` (`line` or `element`), `line` (1-based), `score` (shortest round-trip form), `text`. Invalid UTF-8 in `source` and `text` becomes U+FFFD and does not abort the printer. Text mode stays as stored. Counts stay on stderr. `index` has no `--json`.
* Stable: subcommand and option names and meanings (including `--color` and a positional `search` corpus), `NESSO_THREADS`, `NESSO_MODEL_DIR`, `NO_COLOR`, these exit statuses (zero-chunk `index` included), and the uncoloured text line. Not stable: help text, stderr wording, progress, colour codes, the `--version --verbose` policy text, and `NESSO_TRACE`.
* Breaking: removing or renaming a subcommand, option, environment variable, or JSON key; changing a key's type or meaning; changing an exit status's meaning; changing the text line or the tie-break. Not breaking: a new option, a new JSON key, stderr wording. Also not breaking: implicit stdin and a default `-o` (a call that exited 2 now runs), and rejecting `index -o -`. `schema_version` changes only when that object breaks. `version` in `conanfile.py` is 0.2.1. A breaking change uses a `!` title. While the version is 0.x, the release commit that ships it sets a minor. A deprecated option keeps working for at least one minor release, prints one stderr warning, and is listed in `CHANGELOG.md` before removal.
* Implicit stdin. When `grep` or `index` is given no input file and stdin is not a terminal, read stdin, including `/dev/null` and an open pipe. The source label stays `-`, so the text line is unchanged. A terminal with no file still exits 2. A call that used to fail with exit 2 now runs (exit 0 or 1); this is not breaking. Options considered: require an explicit `-` (today); read stdin only for a pipe; read any non-terminal stdin (chosen). Consequence: `/dev/null` and an empty open pipe have nothing to rank and exit 1.
* Positional corpus. `nesso search QUERY CORPUS`. `--index` stays. `-i` is deprecated: it clashes with grep's ignore-case, keeps working for at least one minor release, prints one stderr warning, and is listed in `CHANGELOG.md`, then is removed in a later minor release as a breaking change (`!` title). Options considered: keep `-i,--index` as the only form (today); drop `-i` now; add the positional and deprecate `-i` (chosen). Consequence: stdout is unchanged while `-i` remains; the warning is stderr, so its wording is not stable. Passing the positional and `--index` (or `-i`) together is a usage error (exit 2).
* Colour. On by default only when stdout is a terminal. Off when stdout is not a terminal, with `--color=never`, or when `NO_COLOR` is set to any non-empty value (per no-color.org). An empty `NO_COLOR` does not turn colour off. `--color=always` forces colour on text output, including when stdout is not a terminal or `NO_COLOR` is set. JSON output is never coloured. The stable text-line contract applies to uncoloured output (stdout is not a terminal, `--color=never`, or a non-empty `NO_COLOR`). Options considered: never colour; always colour; this policy (chosen). Consequence: colour codes are not the stable text line, and they are not the bytes [ADR 0003](0003-byte-identical-determinism.md) compares.
* `index -o -` is rejected with exit 2 instead of writing a file named `-`. Stdout carries match lines only, so the corpus is not written there. This is a fix, not breaking. Options considered: write the corpus to stdout; write a file named `-` (today); reject (chosen). Consequence: a caller cannot send the corpus to stdout or create a file named `-`.
* Omitted `index -o` defaults to `<first input file>.nesso` (the suffix is appended to that path). Options considered: keep `-o` required (today an omission exits 2); this default (chosen). Consequence: an omission that used to exit 2 now writes that file, and that is not breaking. When the first input is `-`, there is no file path, so `-o` stays required and the command still exits 2.

### Consequences

* Good, because matches can be read without splitting on `: `.
* Good, because the tie-break and exit statuses are recorded. The features expect zero-chunk `index` to exit 1.
* Bad, because each JSON line repeats `schema_version`.
* Bad, because the JSON `score` has more digits than `{:.4f}`. ADR 0003 still requires the same binary to repeat its stdout.
* Bad, because `--help` and `docs/usage.md` say 4096 characters, and `limitValue` in `src/parser/log_chunker.cpp` resizes at 4096 bytes, which can split a UTF-8 sequence. Changing that cut changes the embedded bytes.

## Amendment 2026-11-10

`source` may be `archive:entry`. `archive` is the path given to `grep` or `index`. `entry` is the member name as stored, with `\` written as `/` and a leading `./` removed. An absolute member, or a member whose name contains `..`, is still only that label. Text output uses the existing `source:line N:` form, including when the bundle has one member. A corrupt or unreadable archive, a gzip member that is not a complete gzip stream, and an archive that exceeds an entry, total, count, or compression-ratio limit exit 2. The limit message names the number. An archive with nothing to rank exits 1. `--archive-max-entry-bytes`, `--archive-max-bytes`, `--archive-max-entries`, and `--archive-max-ratio` change those caps. Their defaults are not part of the stable contract.

## Amendment 2026-11-10 (bundle entry errors)

An encrypted zip entry exits 2. The parse note names the bundle path and the entry and says to decrypt it first. A whole-file OpenPGP payload (armored message or binary PKESK/SKESK/SEIPD), recognized only after archive open or read fails, exits 2 with a decrypt hint; the note names the bundle only. Other open or read failures keep `the archive is truncated or corrupt`. Limit notes name the number and the override flag (`--archive-max-entry-bytes`, `--archive-max-bytes`, `--archive-max-entries`, `--archive-max-ratio`). Directories, symlinks, hard links, other non-regular members, and binary members are skipped; stderr gets one summary line per bundle. Stdout and `--json` stay the match contract. Stderr wording remains not stable.

## Amendment 2026-11-23 (overview)

`nesso overview FILES...` is a fourth subcommand. It takes inputs like `grep` and prints one row per masked dedup key (the `--group` key) of the kept lines, with no model: it has no `--model-dir` or `--threads` and ignores `NESSO_MODEL_DIR` and `NESSO_THREADS`. Its options are `-k`/`--top-k` (default 20), `--json`, `--by rare|new` (default `rare`), `--json-field`, and the `--archive-max-*` caps. `--mode`, `--group`, `--provisional`, `--quiet`, `-o`, `--threads`, and `--model-dir` are usage errors (exit 2). `rare` sorts by line count ascending, then by first appearance descending; `new` sorts by first appearance descending, then by count ascending. First appearance is the ordinal of the kept line in input order. Both keys are integers, so the order is total and the bytes repeat ([ADR 0003](0003-byte-identical-determinism.md)). It exits 0 when it prints rows, 1 when no line is kept, and 2 on a usage, parse, or archive error or past 1,000,000 distinct types.

The text row is `SOURCE:line N (COUNT): TEXT` (`element N` for a JSON array slot), with the source always printed and no score. Stdout carries rows only; skip counts and the summary line `Listed N of M event types in L lines.` go to stderr. Stable: the subcommand, its options, its exit statuses, and the text row. Not stable: the summary wording and the 1,000,000 cap.

`--json` prints one object per row. Keys, in order: `schema_version`, `record`, `rank`, `count`, `source`, `kind`, `line`, `text`, `key`, `first_seen`, `last_seen`, `lines`, `types`. `record` is `event_type`, so a reader can tell these objects from match objects. `schema_version` is shared by both record types and stays 2: match objects are byte-identical and get no `record` key. A breaking change to either record type bumps it for both. Invalid UTF-8 becomes U+FFFD, as for matches.

## Amendment 2026-11-29 (JSON fields beyond the selected string)

`--json-field` (default `message`) is still the only string embedded, stored, printed, and written as `--json` `text` for a JSON object. `grep` and `index` also turn the object's other fields into BM25 terms, with the same tokenizer (`lexical.terms` stays `v1`). Nested objects flatten as `parent.child`. Arrays repeat that path and do not add an index. Numbers and booleans use their JSON text. Null is omitted. A top-level non-empty string `time`, `host`, `level`, or `process` names that header slot after `ReadHeaderFields` on the selected string. It is not a level token read from inside the message, and it does not move the embed cut (`embed.text` stays `message-v1`). No new filter flag. Stdout and `--json` do not gain the other keys.

The corpus format stays v3. Nothing new is stored for the extra terms beyond the lexical postings `index` already writes. A corpus built from the selected string only stays readable. `search` ranks it without the other fields until `nesso index` is run again. Ranking of plain lines does not change. Ranking of JSON input can change.

### Confirmation

`test/functional/features/` checks help, version, exit 0/1/2, the match line, stdin, and a JSON array element. It has no `--json` scenario. The zero-chunk `index` scenario expects exit 1. It does not cover implicit stdin, a positional corpus, `--color`, or a default `-o`.

## Amendment 2026-11-30 (export formats)

nesso reads OpenTelemetry Collector file JSON, Docker `json-file`, `journalctl -o json`, `journalctl -o export`, and Kubernetes CRI logs. [usage.md](../usage.md#export-formats) lists the keys and grammar of each.

* **Detection** is by content, once per source, from its first nonblank record. There is no flag. A source that is not detected is read as before.
* **Text.** The message (`body.stringValue`, `log`, `MESSAGE`, or the CRI payload) is embedded, stored, printed, and written as `--json` `text`. The other fields go to BM25 only, through the same flattening as other JSON fields. For CRI, BM25 gets the line. No field maps to a header field. In a `.json` or `.jsonl` source, a top-level object that has the `--json-field` string keeps it; the field is not looked up inside the log records an OpenTelemetry object holds. Sources read as lines ignore `--json-field`, as before.
* **Lines read as text.** Without a detected format, a `.log` file or stdin skips only blank lines. In a detected source, a recognized record prints its message instead of the raw line, and is skipped when it has no string message or the message is blank. Other lines stay raw lines.
* **Numbering.** An OpenTelemetry line can hold several records and corpus line numbers must increase, so every record of that source, skipped ones included, is `element N`, counted across the source. `byte_offset` and `byte_length` are those of the line.
* **Binary probe.** The 4 KiB NUL check is skipped only when the first record is a journald export, whose binary fields hold NUL bytes. A journald export is read as one whatever the file name, `.json` and `.jsonl` included.
* **Corpus.** The format stays v3 and the policy keys do not change. A message that cannot be re-read from its file by range is stored with the existing stored-text flag.
* **Not covered.** CRI partial lines are not joined, and `.zst` is not decompressed.

## Amendment 2026-12-01 (mcp)

`nesso mcp` is a fifth subcommand. A client starts it as a subprocess to call `overview`, `grep`, and `search` as Model Context Protocol tools (revision 2025-11-25) over stdio. [usage.md](../usage.md#mcp-server-experimental) lists the tools and the protocol behaviour.

* **Options.** Only the process-level `--model-dir` and `--threads` (with `NESSO_MODEL_DIR` and `NESSO_THREADS`). It takes no query and no input files, so any other option or argument is a usage error (exit 2). The model loads on the first tool call that needs it.
* **Stdout rule.** Unlike the other commands, stdout carries only JSON-RPC 2.0 messages: one per line, UTF-8, no newline inside a message, one response per request and none for a notification. Diagnostics go to stderr. No progress or provisional output is written, and `-` (stdin) is not a valid tool input.
* **Exit codes.** 0 when stdin ends. 2 for a usage error, or when reading stdin or writing stdout fails. Input with no kept line (exit 1 on the command line) is a failing tool call; a search that ranks nothing is a result with a reason. A failing tool call, bad JSON, an unknown method, and an unknown tool do not end the session: a failing tool is a result with `isError: true`, and the others are JSON-RPC errors.
* **Rows.** A tool result is one text block per row, each the line the command prints with `--json`, with the same keys in the same order. `schema_version` stays 2; this adds no key and changes no existing record.
* **Protocol.** Revision 2025-11-25, and 2025-06-18 for a client that asks for it. A message line over 8 MiB gets one error response and is skipped.
* **Row cap.** `top_k` is at most 1000 in every tool, and a larger value is an error result. The command-line `-k` has no such limit.
* **Experimental.** The tool names, their arguments, and the result shape are not part of the stable contract above and may change in a later minor release. The subcommand name and its options follow the rules above. Adding it is not breaking.
* **Read-only.** The tools write nothing. There is no `index` tool; `search` reads a corpus written by `nesso index`. Options considered: an `index` tool that writes one corpus file; read-only tools (chosen). Consequence: an agent cannot build a corpus unless the user runs `index` first. The same inputs, binary, model, and messages print the same bytes ([ADR 0003](0003-byte-identical-determinism.md)), and nothing leaves the machine ([ADR 0005](0005-offline-local-data.md)).

## Amendment 2026-12-02 (privacy)

`grep`, `search`, and `overview` take `--privacy` and `--reveal-values`. [ADR 0019](0019-hide-variable-values-on-request.md) records what is masked and why.

* **Options.** Both are flags, off by default. `--reveal-values` without `--privacy` is a usage error (exit 2). `index` takes neither. `nesso mcp` takes `--no-privacy` and neither of the others. Adding them is not breaking: without `--privacy`, and with `--privacy --reveal-values`, stdout is byte for byte what it was.
* **Text.** With `--privacy`, the `text` of every row, and the text of a text-mode row, is the masked template of the line: `<*>` in place of each variable. That includes `--group` and `overview` rows, which no longer cite the first raw line. `source`, line numbers, counts, `rank`, `score`, `dense`, `lexical`, `mode`, `occurrences`, `first_seen`, `last_seen`, `lines`, and `types` are unchanged. The `overview` `key` gets the same display rule and equals `text`.
* **Keys.** `schema_version` stays 2 and no key is added. Match records leave out `trace_id` and `span_id`; their keys end at `lexical`, or at `refresh` for a provisional record. `trace_line` records leave out both, so their keys, in order, are `schema_version`, `record`, `trace`, `rank`, `position`, `source`, `kind`, `line`, `text`. `event_type` keys do not change.
* **Trace text.** The header of a followed trace is `trace N (rank R):`, with the trace's number from 1 in place of its id. The stderr summary names it the same way.
* **MCP.** Each tool takes `privacy` (boolean, default true, or false under `nesso mcp --no-privacy`), which is in each tool's `inputSchema`. The server answers any other key with the error result `unknown argument: <key>`, `reveal_values` included: the tools do not take it ([ADR 0022](0022-slim-the-mcp-tool-surface.md), amendment 2026-12-04 below), and an MCP client passes `privacy: false` to see the values. With privacy, a tool returns the rows `--privacy` prints. This changes the default rows of the experimental tools.
* **Stable.** The two flags, their meaning, and the usage error are stable like other options. The set of masked classes is not part of the stable contract: a later release may mask more, and then says so in `CHANGELOG.md`.

## Amendment 2026-12-04 (mcp overview)

The experimental `overview` tool of `nesso mcp` returns one compact object instead of the `--json` rows. [ADR 0021](0021-compact-overview-for-mcp.md) records why.

* **Command line.** `nesso overview` is unchanged: its text rows and `--json` `event_type` records are byte for byte what they were, and `-k` still defaults to 20. The command does not take `--host`, `--level`, or `--service`.
* **Result.** One text block holding one JSON object. Keys, in order: `schema_version` (2), `record` (`overview`), `by`, `lines`, `types`, `rows`, `omitted`, `truncated`. Each row's keys, in order: `rank`, `count`, `first_seen`, `last_seen`, `source`, `kind`, `line`, `text`, with no `key`. This is a new `record` value; `event_type` and match records keep their keys, and `schema_version` stays 2.
* **Arguments.** `top_k` defaults to 10 (still at most 1000). `max_bytes` (default 8192, from 512 to 65536) caps the UTF-8 size of the object: the row that would pass it has its `text` cut on a code point, or is left out when it does not fit with an empty `text`, and no later row is added. `host`, `level`, and `service` work as on `grep` and apply before a line is counted. There is no time-window and no query argument.
* **Rows rule.** The **Rows** item of the 2026-12-01 amendment now covers `grep` and `search` only. The tools stay experimental.

## Amendment 2026-12-04 (mcp lean surface)

The experimental MCP tools get a shorter tool list and compact text rows. [ADR 0022](0022-slim-the-mcp-tool-surface.md) records why. The command line does not change: its text and `--json` rows, flags, and exit codes are byte for byte what they were.

* **Text rows.** A `grep` or `search` call returns one text block: a header line `== <source>` before the first row and whenever the source changes, then `<line>:<score>:<text>` rows in rank order, with ` x<N>` when `group` is true and the group has N > 1 lines. `<score>` is the `score` of the same `--json` row at two decimals, rounded half away from zero, and a hybrid block whose best score is under 5.00 ends with a `Weak matches:` line; both come from the amendment of 2026-12-04 in [ADR 0022](0022-slim-the-mcp-tool-surface.md). A control character, U+2028, or U+2029 in a row becomes a space and invalid UTF-8 becomes U+FFFD, so a row is one line. Text rows carry no rank, `kind`, `trace_id`, or `span_id`. The **Rows** item of the 2026-12-01 amendment now holds only with `format: json`.
* **Format.** `grep` and `search` take `format`: `text` (default) or `json`. `json` returns one block per row, each exactly a line of `--json`, with `schema_version` 2. `overview` does not take it.
* **Dropped arguments.** No tool takes `reveal_values` or `host`. A call that passes one gets `unknown argument: <key>`, as for any key a tool does not list. `grep` and `search` take `trace`, `service`, and `level` again (one string each); see the amendment of 2026-12-09 in [ADR 0022](0022-slim-the-mcp-tool-surface.md). `overview` still does not. The `Filters kept 0 of N lines.` result is not an MCP row.
* **Overview rows.** The rows of the `overview` object drop `kind`. A `source` key after `types` names the source when every ranked row has the same one, and then no row carries it; otherwise each row has its own `source` after `last_seen`. `schema_version` stays 2 and `record` stays `overview`.
* **Tool list.** No `title`, no `additionalProperties`, and no `minimum`, `maximum`, or `minItems`: the server still checks each value and names the problem in its error result. The `name`, `description`, and `inputSchema` of the three tools are at most 2,700 bytes of compact JSON together, and a test keeps that budget. The budget was 2,500 bytes until the amendment of 2026-12-04 in ADR 0022 added the score to the descriptions.
* **Instructions.** The `initialize` result ends with an `instructions` string of at most 400 bytes, the same on every start, and a test keeps that budget ([ADR 0027](0027-tell-agents-when-to-use-nesso-in-the-mcp-initialize-result.md)).

## Amendment 2026-12-05 (embedding cache)

`grep` and `index` take `--cache` and `--cache-max-bytes N`, with the environment variables `NESSO_CACHE` (`1` turns the cache on; empty or unset leaves it off) and `NESSO_CACHE_MAX_BYTES`. [ADR 0020](0020-local-corpus-and-embedding-cache.md) records the cache.

* **Additive.** Both flags are new and off by default. Stdout, `--json` rows, and exit codes are the same with and without the cache; only what the command writes under the user's cache directory changes.
* **Usage errors.** A `NESSO_CACHE` other than `1` or empty, or a cap that is not a positive integer, exits 2, like a bad `NESSO_THREADS`. A flag wins over its variable.
* **Cache trouble.** A cache that cannot be used is one warning line on stderr and never changes stdout or the exit code. Its wording is not part of this contract.
* **Other commands.** `search` and `overview` do not take the flags. `nesso mcp` does not take them and ignores both variables, so its tools stay read-only and their `readOnlyHint` is unchanged.

## Pros and Cons of the Options

### JSON Lines: one object per match, each with `schema_version`

* Good, because a reader can stop after the first line.
* Bad, because skip counts stay on stderr.

### One JSON document per run: a header object and a `matches` array

* Good, because `schema_version` is written once.
* Bad, because the document is incomplete until the process exits.

### No JSON; the text line is the only contract

* Good, because there is no second printer.
* Bad, because the score and the text share a line, and the text can contain `: `.

## Amendment 2026-12-06

An embedding `search`, including from `nesso mcp`, may write the stamp-validated SHA-256 of `model.onnx` under `$XDG_STATE_HOME/nesso/model-sha256` (or `~/.local/state/nesso/model-sha256`). That file is the digest and the stamp, not log text, and it is not the embedding cache. `nesso mcp` still takes no `--cache` and ignores `NESSO_CACHE`. A directory another user owns, or that group or others can write, is not used. See [ADR 0005](0005-offline-local-data.md).

# Usage

`nesso grep` searches files in one shot. `nesso index` writes a corpus, and `nesso search` queries that file. `nesso overview` lists the rare or new event types of files without a model. The embedder is a local ONNX MiniLM model. Ranking uses dense embeddings, BM25, or hybrid fusion depending on `--mode`.

Matches go to stdout. Skipped lines, the index summary, and errors go to stderr. Every command exits 0 when matches or event types are printed or a corpus is written, 1 when there is nothing to search, index, or list, and 2 on error. Argument errors, including `-k 0`, also exit 2. `--help` lists these codes. A missing model names the directories that were tried and suggests `scripts/fetch-model` or `--model-dir`. When no line can be indexed because the JSON lines lack the selected field, the error names the field and the lines skipped for it (`4 lines have no "message" field (set --json-field)`), and the `Skipped` line does not repeat that count. It also names the top-level string fields on the first JSON objects (up to 8 objects and 12 names, in name order). When `--json-field` or MCP `json_field` was passed, the error does not say to set it. A field that is present but not a string is called out. In MCP the same text says `set json_field` only when the call left the field at its default.

## Model

The `.deb`, the `.rpm`, and the container image ship the MiniLM files in `/usr/share/nesso`. A source build downloads them once:

```bash
./scripts/fetch-model
```

An omitted `--model-dir` uses `NESSO_MODEL_DIR`, then `./models` when both files are present, then `$XDG_DATA_HOME/nesso` (or `~/.local/share/nesso`), then `/usr/share/nesso`.

The first `index` or embedding `search` hashes `model.onnx`. A later process reuses that digest when the file's device, inode, size, mtime, and ctime still match. The cache file is under `$XDG_STATE_HOME/nesso/model-sha256`, or `$HOME/.local/state/nesso/model-sha256` when `XDG_STATE_HOME` is unset. It holds the digest and that stamp, not log text, and it is not the embedding cache. A replaced model is hashed again and still fails a corpus built with the previous file. If the cache cannot be written, the file is hashed on every load. `vocab.txt` is hashed on every load. A lexical `search` that has a BM25 hit does not hash either file.

## Commands

Search files by meaning. `-k` is optional (default 5):

```bash
nesso grep "database connection error" app.log
nesso grep "payment timeout" app.log events.jsonl dump.json -k 5
nesso grep "auth failure" logs/ --model-dir models/
nesso grep "auth failure" app.log --group -k 5
journalctl -u api --since today | nesso grep "disk full"
```

With no file, `grep` and `index` read stdin when it is not a terminal: a pipe, a redirect, or `/dev/null`. That is the same as passing `-`, so matches are prefixed with `-:`. An empty stdin has nothing to rank and exits 1. On a terminal with no file they exit 2 and say to pass a file or pipe text. `index` still needs `-o`.

`grep` and `search` accept `--mode auto|hybrid|dense|lexical` (default `auto`). Under `auto`, a pure identifier query (one token such as a UUID, a long hex or decimal number, `blk_-123`, `ERR-5001`, `attempt_1445144423722_0020_m_000002_1`, an IP address, or an absolute path) uses lexical ranking; other queries use hybrid fusion. When that identifier query has a BM25 hit, `grep` does not load the model or embed the corpus, and `search` does not load the model or embed the query. Forced `--mode lexical` on `grep` and `search` does the same when a line has a BM25 hit. The text line and `--json` are the lexical result (`dense` is null, `score` is the BM25 score), including with `--group`. With no BM25 hit the command loads the model and falls back to hybrid. `--mode hybrid` and `--mode dense` on either command still embed. For a natural-language query, a line's BM25 weight is scaled by how much of the query it contains, so a line that shares one word with a long description does not outrank meaning matches. A query with an identifier token keeps the full BM25 weight on every line. `dense` matches the pre-hybrid ranking. `hybrid` and `lexical` need corpus v3 BM25 postings from `nesso index` (grep builds terms in memory); without postings, or with a different term-rule version, those modes exit 2. Forced `lexical` with no BM25 hit falls back to hybrid and prints `Warning: no lexical match for the query; using hybrid`.

Index the same files once, then search the corpus. `search` requires `-i`:

```bash
nesso index -o corpus.nesso logs/ events.jsonl
nesso index app.log                 # writes app.log.nesso
nesso search "payment timeout" -i corpus.nesso -k 5
nesso search "payment timeout" -i corpus.nesso --group
```

Without `-o`, `index` writes the first FILE plus `.nesso`, next to it: `app.log` gives `app.log.nesso`, and the directory `logs/` gives `logs.nesso`. Stdin has no name, so `index -` and `index` with a piped stdin still need `-o`, and exit 2 without it.

`index` replaces an existing corpus, and writes into an existing empty file. It exits 2 without writing when the output exists and is something else: `the file exists and is not a nesso corpus; remove it or pass another -o`. A corpus is recognized by its first four bytes, `NESC`. `index` also exits 2 without writing when `-o` names one of the input files, including through a hard link or symlink. Directories are expanded before that check, so an output file inside an input directory is rejected once that file exists.

From a source tree the binary is `build/Debug/src/nesso` or `build/Release/src/nesso`.

## Overview

`overview` takes inputs like `grep` (files, directories, bundles, or `-`) and lists event types instead of matches. It loads no model and has no `--model-dir` or `--threads`, so it runs where the MiniLM files are missing.

```bash
nesso overview app.log
nesso overview logs/ sosreport-host.tar.xz -k 50
nesso overview app.log.2 app.log.1 app.log --by new --json
```

An event type is the masked dedup key of a kept line, the same key `--group` uses: the same `--json-field`, after the 4096-code-point cut. Skipped lines are not counted. The inputs are parsed once.

- `--by rare` (default) lists the types with the fewest lines first. Equal counts list the type that appeared later first.
- `--by new` lists the type whose first line appeared latest first. "Latest" is input order: arguments as given, the files of a directory in byte order, archive members in archive order. There are no timestamps, so pass files oldest first (`app.log.2 app.log.1 app.log`).
- `-k`/`--top-k` caps the rows (default 20). `--json-field` and the `--archive-max-*` caps work as on `grep`. `--mode`, `--group`, `--provisional`, `--no-progress` (or `--quiet`), `-o`, `--threads`, and `--model-dir` are not options of `overview` and exit 2.

A text row cites the type's first line and its line count: `SOURCE:line N (COUNT): TEXT`, or `element N` for a JSON array slot. The source is always printed; an archive member is `bundle.tar:entry`. The source and text are escaped like `grep` rows. There is no score. Stderr gets the skip and truncation counts and one summary line, `Listed 20 of 146 event types in 2000 lines.`

`--json` prints one object per type. Keys, in order: `schema_version` (2), `record` (`event_type`), `rank`, `count`, `source`, `kind`, `line`, `text`, `key` (the masked key), `first_seen` and `last_seen` (1-based ordinals over all kept lines, in input order), `lines` (kept lines), and `types` (distinct types). Invalid UTF-8 becomes U+FFFD. Match records of `grep` and `search` are unchanged and have no `record` key.

`overview` exits 0 when it prints rows, 1 when no line is kept, and 2 on a usage, parse, or archive error, or past 1,000,000 distinct event types. The same inputs print the same bytes on every run.

## MCP server (experimental)

`nesso mcp` lets an agent client call `overview`, `grep`, and `search` as tools over the [Model Context Protocol](https://modelcontextprotocol.io/specification/2025-11-25). The client starts `nesso mcp` as a subprocess and talks to it on stdin and stdout. There is no daemon, no port, no network listener, and no HTTP. It is offline like every other command.

**Experimental.** The tool names, their arguments, and the shape of their results may change in a later minor release. The stable command-line contract of [ADR 0009](adr/0009-command-line-contract-and-json-lines.md) does not cover them yet. A `grep` or `search` result is one compact text block, or with `"format": "json"` the `--json` rows of the command. `overview` returns one compact object ([ADR 0021](adr/0021-compact-overview-for-mcp.md)). The JSON rows and the object carry `schema_version` 2. [ADR 0022](adr/0022-slim-the-mcp-tool-surface.md) records why the tools are this small.

`nesso mcp` takes only process-level options: `--model-dir` and `--threads`, with the same defaults, `NESSO_MODEL_DIR`, and `NESSO_THREADS` as the other commands, `--no-privacy`, and `--session-memory` (see [Kept state between grep calls](#kept-state-between-grep-calls)). It takes no query and no input files; the model loads on the first `grep` or `search` call that embeds, and `overview` never loads it. A lexical `grep` or `search` with a BM25 hit does not load it. Any other option or argument exits 2.

Tool results are in [privacy mode](#privacy-mode) by default: rows carry masked templates, not variable values, and no `trace_id` or `span_id`. A call passes `"privacy": false` to get the values. `nesso mcp --no-privacy` makes `privacy` false for every call that does not pass it.

### Client configuration

The `command` is the nesso binary and `args` is `["mcp"]`. In Claude Code:

```bash
claude mcp add nesso -- nesso mcp
```

or in a project's `.mcp.json`; Cursor (`.cursor/mcp.json`) and Claude Desktop (`claude_desktop_config.json`) use the same `mcpServers` shape:

```json
{
  "mcpServers": {
    "nesso": {
      "command": "nesso",
      "args": ["mcp", "--model-dir", "/usr/share/nesso"]
    }
  }
}
```

A relative path in a tool call resolves against the working directory the client gave the process. Use absolute paths when you are not sure what it is.

### Stdio behaviour

- One JSON-RPC 2.0 message per line, UTF-8, `\n`-terminated, with no newline inside a message. A trailing `\r` and blank lines are ignored. A message that spans two lines is two parse errors.
- Stdout carries only these messages. Diagnostics go to stderr. No progress or provisional output is written in this mode.
- Protocol revision `2025-11-25`. A client that asks for `2025-06-18` gets that; any other revision gets `2025-11-25`. The server declares the `tools` capability only: no resources, prompts, sampling, or elicitation. It answers `initialize`, `ping`, `tools/list`, and `tools/call`, and accepts `notifications/initialized`. `tools/list` and `tools/call` before `initialize` are errors.
- The `initialize` result ends with an `instructions` string: one short paragraph on when to use `grep`, `search`, and `overview`, and when an agent's own file tools are better (an exact count, a regular expression, reading lines around a known line number). It is the same bytes on every start and at most 400 bytes; a unit test keeps that budget, because a client may resend it with every request ([ADR 0027](adr/0027-tell-agents-when-to-use-nesso-in-the-mcp-initialize-result.md)).
- Bad JSON is error `-32700` with a null `id`. A message that is not one object (a batch included) is `-32600`, an unknown method is `-32601`, and an unknown tool or malformed `params` is `-32602`. A tool that cannot run, such as a missing file, a bad argument, or a model that does not load, is a normal result with `"isError": true` and the reason as text. The server keeps going after every one of these.
- A line over 8 MiB gets one `-32600` response and is skipped.
- A tool call runs to completion on the single input loop: there is no cancellation and no timeout, and the server answers nothing else until it ends. The first `grep` or `search` call also loads the model, so raise your client's tool timeout.
- The same binary, model, and messages print the same bytes. Ranking does not depend on `--threads`.

### Tools

A `grep` or `search` result is one text block in the compact format below. With `"format": "json"` it is instead a list of text blocks, one per row, each exactly a line of the command's `--json` output. An `overview` result is one text block, the compact object below. A call that ranks nothing is not an error: its one block reads `No matches.` Input with no kept line is an error result (`isError: true`), with its reason as the one block.

| Tool | Arguments | Result |
| --- | --- | --- |
| `overview` | `files` (required, array), `top_k` (10), `by` (`rare` or `new`), `max_bytes` (8192, from 512 to 65536), `json_field`, `privacy` | one `overview` object |
| `grep` | `query` and `files` (required), `top_k` (5), `mode` (`auto`, `hybrid`, `dense`, `lexical`), `group`, `trace`, `service`, `level`, `json_field`, `privacy`, `format` (`text` or `json`) | one text block; with `format: json`, match records as `grep --json` |
| `search` | `query` and `index` (required), `top_k` (5), `mode`, `group`, `trace`, `service`, `level`, `privacy`, `format` | as `grep` |

The text block lists the rows in rank order. It starts with a header line `== <source>`, and a new header line comes whenever the next row has another source, so a call on one file names it once, and a call whose ranks alternate between two files names them again each time. Each row is `<line>:<score>:<text>`, with ` x<N>` appended when `group` is true and the group has N > 1 lines. Without `group`, identical message text is one row: `top_k` counts those rows, ` x<N>` is how many copies were collapsed, and ` also <lines>` lists the other line numbers (at most 8, then `,...`). `format: json` adds `repeats` and `also_lines` on those rows and leaves every other key as it was. `<line>` is the line number, or the element number in a JSON array: there is no `kind`. `<score>` is the `score` of the same row in `--json` (the hybrid fusion score, the dense dot product, or the BM25 score, by `mode`), printed with exactly two decimals, rounded half away from zero, with `-` for a negative value, no `+`, and `0.00`, never `-0.00`, for a value that rounds to zero. `<text>` is the `text` the `--json` row prints, masked with privacy; then each control character (C0, DEL, C1), U+2028, and U+2029 becomes a space and invalid UTF-8 becomes U+FFFD, so every row is one line. A source gets the same replacements. A header starts with `== ` and a row with digits and `:`, so a line whose text starts with `== ` prints as `5:== ...`. Lines are joined by `\n`, with no final newline. Rows carry no rank, mode, `occurrences`, `trace_id`, or `span_id`; pass `"format": "json"` to get them.

When the rows were ranked in hybrid mode (`mode: hybrid`, or `auto` that resolved to hybrid) and the raw score of the best row, the first one, is under 5.00, the block ends with one more line: `Weak matches: best score <s> is under 5.00; try other words or overview.`, with `<s>` that score printed as in the rows. With `group`, the best group decides. The raw score is compared, so a best score of 4.996 prints `5.00` and still gets the line. Dense and lexical results, `No matches.`, and `format: json` have no such line: BM25 scores are not comparable across corpora, and the JSON rows already carry `score`. With `json_field`, `grep` prints that field as `<text>`, as on the command line.

When `search` could not read a source again, the result says so with the line the command line writes on stderr, `Warning: source '<path>' <status>.`, where `<status>` is `changed since indexing`, `is missing`, or `could not be read`, one line per source, with the same replacements as a row. Those lines end the text block, after any `Weak matches:` line, or the `No matches.` block. With `format: json` they are one more text block after the rows, which is not JSON. The result is still not an error.

```text
== /srv/logs/app.log
12:7.42:payment timeout on node <*> x4
3:6.18:payment retry scheduled
== /srv/logs/db.log
7:5.03:connection reset by peer
```

The `overview` object is one line of JSON. Keys, in order: `schema_version` (2), `record` (`overview`), `by` (`rare` or `new`), `lines` (kept lines), `types` (their distinct event types), `source` when every row has the same source, `rows`, `omitted` (`types` minus the number of rows), and `truncated`. Each row has, in order: `rank`, `count`, `first_seen`, `last_seen`, `source` (only when the rows have different sources), `line`, and `text`. Whether the source is shared is decided over every ranked row, printed or not, and when there is no row there is no `source`. `first_seen` and `last_seen` are 1-based positions among the counted lines, in input order, not timestamps. `text` is the type's first line, masked with privacy as on `overview --privacy`; there is no `kind` and no `key`. Invalid UTF-8 becomes U+FFFD. `overview --json` on the command line still prints its `event_type` records with default `-k` 20.

`max_bytes` caps the UTF-8 size of that object, not of the JSON-RPC message around it, which escapes it again. Rows are added in rank order. When the next row would pass the cap, its `text` is cut on a code point boundary, never inside an escape, to the longest prefix that fits and is shorter than the whole text. If the row does not fit even with an empty `text`, it is left out. Either way no later row is added and `truncated` is true. A shared `source` counts toward the first row, and is left out with it. A row cut by `top_k` only adds to `omitted`. The same files and arguments return the same bytes.

`privacy` (boolean) defaults to true, or to false under `nesso mcp --no-privacy`, and the `inputSchema` default says which. With privacy, rows are those of `--privacy`; with `privacy: false` they are the rows without it.

Argument names are the flag names with `_` for `-`. `top_k` is at most 1000 rows (a larger value is the error result `top_k must be an integer from 1 to 1000`), which the CLI `-k` does not limit. `-` (stdin) is not accepted as a file, because stdin carries the protocol. Archive limits keep their defaults. An unknown argument is the error result `unknown argument: <key>`. That includes `host` and `reveal_values`: for those, run `nesso grep` or `nesso search` with `--host` or `--privacy --reveal-values`. `grep` and `search` take optional `trace`, `service`, and `level` strings. Each keeps lines whose slot equals that string (`level` ignores ASCII case), the same slots as `--service` and `--level`, before ranking, so `top_k` counts the lines that pass. `trace` is the trace id, not `nesso grep --trace`. To look up an id or an exact string, pass a larger `top_k`, or `trace` when the id is a trace id. `group` still collapses templates and is off unless the call sets it.

`tools/list` describes each tool in one or two sentences. The schemas name the arguments and their defaults and leave out `title`, `additionalProperties`, and the `minimum`, `maximum`, and `minItems` that the server checks itself and names in its error result. The `name`, `description`, and `inputSchema` of the three tools come to at most 2,700 bytes of compact JSON together (2,573 bytes, or 2,576 under `--no-privacy`), and a unit test keeps that budget, because a client resends the list with every request. Each entry also carries its `annotations` (read-only, not destructive, idempotent, closed world), about 100 bytes each, which the budget does not count.

Every tool is read-only for the files it is given. The tools do not use the [embedding cache](#embedding-cache): `nesso mcp` takes no `--cache` and ignores `NESSO_CACHE` and `NESSO_CACHE_MAX_BYTES`. An embedding `search` may write the model digest under the state directory above. That file is the digest and the stamp, not log text. There is no `index` tool. `search` needs a corpus that you wrote before, with `nesso index -o corpus.nesso FILES`. The server is not sandboxed: a tool call can read any file the user running it can read, so rely on your client's tool approval.

### Kept state between grep calls

A `grep` call keeps what it read from its files in memory, so a later `grep` over the same unchanged files skips reading, parsing, and embedding them again and only ranks the new query ([ADR 0026](adr/0026-keep-prepared-grep-input-in-memory-for-the-life-of-an-mcp-session.md), proposed). The kept state holds every line, the distinct texts, the BM25 index, and, once a call embeds them, their vectors. It lives in the `nesso mcp` process and goes when the process exits. Nothing is written to disk.

- **Same answer.** A call answered from kept state returns the same result, byte for byte, as the same call in a fresh process. One exception: if a fresh call would fail while embedding the files, a call that already holds their vectors does not.
- **What counts as the same input.** The kept state belongs to the expanded list of files, in order, each with its device, inode, size, and modification and change time to the nanosecond, plus `json_field` and the `trace`, `service`, and `level` filters. Any change, such as an appended line, a rewrite that restores the size and modification time, or a file added to or gone from a directory, makes the next call read the files again. A state is not kept when a file changed during the read, or when a file's modification or change time is within 2 seconds of the read or later than it, so a log that is still being written is read on every call.
- **Memory.** `--session-memory BYTES` bounds the estimated bytes of all kept states. The default is 1,073,741,824 (1 GiB). On BGL a kept state takes about 75 MB for 100,000 lines and about 650 MB for 1,000,000 lines, most of it the BM25 index; a log with fewer distinct words takes less. When a new state does not fit, whole states are dropped, least recently used first. A state larger than the bound is not kept, and that call is answered as without it. `--session-memory 0` keeps nothing, and every call reads its files again. The bound counts kept state only: a call that reads files still needs the memory of that read on top.
- **Which calls.** Only `grep` keeps state. `search` and `overview` read their input on every call, as before. `--session-memory` is accepted on `nesso mcp` only, and there is no environment variable for it. The server answers one request at a time, so kept state is never shared between two calls at once.
- **Privacy.** Kept state holds the raw lines of the files a `grep` call read, whatever the `privacy` argument of that call, in the memory of the `nesso mcp` process. It is not written to disk and is not the [embedding cache](#embedding-cache), which `nesso mcp` does not use. Pass `--session-memory 0` to keep nothing between calls.
- **Model.** If a `search` that ran first loaded the model with a single session, the next `grep` that embeds loads the full pool and drops every kept state.

### Try it by hand

```bash
printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}' \
  '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
  '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"overview","arguments":{"files":["app.log"]}}}' |
  nesso mcp
```

### Exit codes

`nesso mcp` exits 0 when stdin ends, and 2 on a usage error or when reading stdin or writing stdout fails. `nesso mcp --help` prints the help and exits 0 without reading stdin.

## Privacy mode

`--privacy` on `grep`, `search`, and `overview` prints each row's masked template instead of its variable values, so a run can return event types, counts, ranks, and scores without hostnames, addresses, users, or ids. It is off by default; without it, stdout is unchanged. MCP tool calls default to it (see [Tools](#tools)).

```bash
nesso overview app.log --privacy
nesso grep "login failure" app.log --privacy --json
nesso search "login failure" -i corpus.nesso --privacy --group
```

```text
app.log:line 2 (1): <*> <*> sshd[<*>]: accepted login for <*> from <*> session <*>
```

- **Text.** `text`, and the text of a row, is the line with each variable replaced by `<*>`. On `--group` and `overview` rows that is the masked template of the type, not its first raw line. The masked classes are those of the dedup key (see [Files](#files)): numbers, hex runs of 6 or more characters, UUIDs, IP addresses with an optional port, absolute paths that contain a digit, HDFS `blk_` ids, timestamps, and tokens that mix letters and digits (host and node names such as `dn228`, sizes, durations). Privacy mode also masks addresses `local@domain` whose parts are letters, digits, `.`, `_`, `%`, `+`, or `-` (`alice@example.org`, `postgres@db`); this rule is for display only and does not change the dedup key.
- **Not masked.** Letter-only names that are not part of an address (`db-primary`, `user=alice`), other free text, two-byte words, paths with no digit, and `source`, the path you gave. Privacy mode lowers what a row shows; it is not anonymization.
- **Ids.** `--json` match rows and `trace_line` rows leave out `trace_id` and `span_id`. `--trace` still follows the trace: the text header is `trace N (rank R):` with the trace's number instead of its id, `trace_line` keys end at `text`, and stderr names the trace by its number (`Followed trace 1: ...`).
- **Keys and counts.** `schema_version` stays 2 and no key is added. `rank`, `score`, `dense`, `lexical`, `mode`, `occurrences`, `count`, `first_seen`, `last_seen`, `lines`, and `types` are unchanged. The `overview` `key` gets the same address rule, so it equals `text`. Two types that differ only by a letter-only address (`login alice@a.org`, `login bob@b.org`) are still two rows with their own counts, but print the same template.
- **Stderr.** Provisional rows on a terminal and `--json --provisional` records are masked the same way. Warnings and errors name paths and counts, not line text.
- **Reveal.** `--reveal-values` with `--privacy` prints the values after all: the output is byte for byte that of the same command without `--privacy`. `--reveal-values` without `--privacy` is a usage error (exit 2).

Grouping, ranking, indexing, the corpus, and exit codes do not change. The masking runs on printed rows only, and the same inputs print the same bytes.

## Provisional results

`grep` reads its input once, then embeds it one window of 1024 distinct lines at a time, the most promising window first: windows where a line contains the query (with surrounding quotes removed) come first, then windows whose best line contains more of the query's words, then windows with more lines that occur once, then input order. A window keeps the same lines in the same order as in input order, so every score, and the final output, is the same as when the windows are embedded in input order. While `grep` embeds, it keeps the best dense matches seen so far. On a terminal it draws them on stderr, above the progress line: a header such as `Provisional (dense) top-5 after 2048/9120 lines:`, then one row per match in the text format of the final output, escaped and cut to the terminal width. The block is redrawn after a window of 1024 distinct lines is embedded and the list changed, at most once every 100 ms. Its rows are always dense scores, also under `auto` and `hybrid`, which rank only at the end, and under `lexical` when it falls back to hybrid. An identifier query under `auto`, or a forced `--mode lexical` query, that has a BM25 hit does not embed, so that run draws no provisional rows and no `Embedded` progress line. When the scan ends, or fails, the block is erased and the progress line is drawn again, so the terminal ends as it does without the view. Stdout gets only the final matches, byte for byte the same.

The view is on when stderr is a terminal, `TERM` is set and is not `dumb`, and `--no-progress` is not given. `--no-provisional` turns it off. `--provisional` cannot turn it on where one of those conditions fails.

`--json --provisional` writes each provisional list to stdout as JSON records instead, before the final records, and draws no view. A provisional record is the final record with `,"final":false,"refresh":N` before the closing brace: `N` counts the updates from 1 and `rank` starts at 1 in each update. Final records have no `final` key, and `schema_version` stays 2. Without the lines that contain `"final":false`, stdout is the plain `--json` output. The provisional records depend only on the input, the query, and the model, like the final ones. Since windows are embedded best first, the provisional sequence differs from the one an input-order scan would show: `after N/M lines` counts the input lines whose window is embedded so far. `--json` alone writes final records only. An identifier query under `auto` that has a BM25 hit writes no provisional records, so `--json --provisional` is the same bytes as `--json`.

## Version

`nesso --version` reports the package version. Builds from an untagged commit also include `+g` and the first 12 characters of its commit SHA, for example `0.5.0+g0123456789ab`. A build from its matching `vX.Y.Z` release tag reports only `X.Y.Z`.

## Threads

`--threads` and `NESSO_THREADS` set the same CPU budget `N`. An explicit `N` must be an integer from 1 to 1024; a value outside that range exits 2. Omit the option and leave the variable unset (or empty) for the default. `--threads` wins when both are set. `nesso search` uses that budget to score the corpus and opens one ONNX session at the intra-op width the budget selects. A second session does not change the query vector. One thread, and a small corpus, stay on the calling thread. The scores and the ranking match that single-thread scan. `grep` and `index` use the budget for embedding and keep the session pool described below.

For the int8 model on x86, a budget of 4 or less is one intra-op thread and `N` sessions, and the arena is not shrunk. A larger budget uses `I = min(4, N/2)` (integer division) and `S = max(1, N/I)`, and shrinks the arena after each run. `N=8` is 2 sessions of 4 intra-op threads. `N=16` is 4 sessions of 4. On aarch64 `I` is at least 2, including when `N` is 1, so a session does not use the intra-op 1 path. When the option and the variable are both unset, `N` is the number of usable physical cores: topology cores in the process affinity mask (`Cpus_allowed_list`), then reduced by a cgroup `cpu.max` quota when a parent sets one. A positive quota smaller than one period counts as one CPU. The default session count is also reduced while `S` times the per-session estimate exceeds half of `MemAvailable` (total RAM when that key is missing), further capped by remaining cgroup memory headroom when a finite v1 or v2 memory limit applies. An explicit `N` is not reduced; nesso warns on stderr and continues.

For the fp32 model, `N` is the intra-op thread count of the one session. The default is the logical CPU count. On aarch64 that count is at least 2, including when `N` is 1.

On x86-64 Linux, nesso refuses Intel AMX tile data for this process before the first ONNX session, so the int8 model uses the AVX-512 VNNI or AVX2 kernel. When that refusal is not in effect, because the filter could not be installed or tile permission was already granted, stderr gets one line, `Warning: the AMX guard is not in effect; the int8 model may use the AMX kernel`, and the command continues. Stdout and `--json` do not include it. Other builds do not print it.

`nesso --version --verbose` prints the policy for both models.

## Embedding cache

`grep` and `index` can keep the vector of each message they embed on disk and reuse it on a later run. The cache is off unless you ask for it: pass `--cache`, or set `NESSO_CACHE=1`. An empty or unset `NESSO_CACHE` leaves it off, and any other value exits 2. A `--cache` flag wins over the variable. `search` and `overview` do not take `--cache`, and `nesso mcp` never uses the cache, whatever its environment says. See [ADR 0020](adr/0020-local-corpus-and-embedding-cache.md).

A run with the cache prints the same stdout and exits with the same status as a run without it, and `index --cache` writes the same corpus bytes. A text's vector depends only on that text ([ADR 0016](adr/0016-embed-each-text-alone.md)), so a stored vector is the one a cold run would compute. Only inference is skipped: every run still reads, parses, and ranks its input. `python3 scripts/bench --dataset cache` measures what a warm `grep` saves on a given machine ([Benchmarks](benchmarks.md)).

- **Location.** `$XDG_CACHE_HOME/nesso` when that variable is an absolute path, else `~/.cache/nesso`. With neither set, the cache is off for that run. Vectors live in segment files `embeddings/v1/<namespace>/seg-<16 hex digits>.nec`, written to a temporary file and renamed into place. Directories are created with mode 0700 and files with 0600. A cache directory that belongs to another user, or that group or others can write, is not used.
- **What makes a hit.** A vector is reused only under the same namespace: a SHA-256 over the cache format, the nesso version, a SHA-256 of the nesso sources taken when the build was configured, the ONNX Runtime version, the CPU architecture and kernel class (AVX-512 VNNI, AVX2, plain x86-64, or aarch64, and whether the AMX guard is in effect), and the model, vocabulary, and embedding settings a corpus header records. A new release, a changed source tree, another model, or another CPU class starts empty. Within a namespace, the key is the SHA-256 of the message that is embedded. `grep --cache` hashes the model and vocabulary files to name the namespace, which `grep` does not do otherwise. `--threads` and display options are not part of it.
- **Size.** `--cache-max-bytes N` or `NESSO_CACHE_MAX_BYTES` caps the allocated disk space (`st_blocks` times 512) of every file under `embeddings/v1/`, all namespaces included. The flag wins over the variable. The default is 1,610,612,736 bytes (1.5 GiB), enough for the vectors of 1,000,000 distinct texts. A value that is not a positive integer exits 2. A run that ends above the cap deletes whole segment files, least recently used first; a hit marks its file as used. That cleanup, and the merging of many small segment files, run only when the lock file `embeddings/v1/lock` can be taken at once. A run never waits for it.
- **Trouble.** A cache that cannot be created, read, or written (a read-only or full disk, the wrong owner or mode, a build without a source digest, a model that cannot be fingerprinted) prints one `Warning:` line on stderr, and the command runs as it would without the cache. A damaged segment file is a miss and is deleted. The wording of these lines is not part of the stable contract.
- **Clearing it.** The cache is plain files. `rm -rf "${XDG_CACHE_HOME:-$HOME/.cache}/nesso"` removes it. There is no `clean` command.

### The cache and privacy

The cache holds no log lines. For each embedded message it holds the SHA-256 of the message and its vector, and both are derived from your logs: a short or predictable line can be confirmed by hashing a guess and finding its key, and a vector carries information about the text it came from. Treat the cache directory like the logs it came from, in particular on a shared, synced, or backed-up home directory. Modes 0700 and 0600 protect it only on a file system that honours them. Lines read from stdin (`-`) are never looked up in the cache or written to it. `nesso mcp` neither reads nor writes it. Without `--cache` or `NESSO_CACHE=1`, nesso writes nothing there.

## Files

For a short sosreport or tarball triage path, see [Quick start](quick-start.md).

- `.json` and `.jsonl` are JSON, matched without regard to case. Every other name is read as lines: no extension, `.log.N` rotations, `.LOG`, `.txt`, `syslog`. `-` reads stdin as lines, and those matches are prefixed with `-:`. Stdin is not decompressed.
- A path may be a directory. nesso reads the regular files under it, recursively, and orders those files by unsigned byte order of the full path. The same paths produce the same chunks for any `--threads` value. Directory symlinks are not followed. A symlink passed as an argument is followed once, so a link to a directory is read and a link to a file is that file. File symlinks found while walking are kept; the link path is the source name and the bytes come from the target. Hidden files and directories are included. Fifos, sockets, and device nodes are skipped. A missing path, a dangling symlink, or a directory that cannot be listed fails the command. An unreadable file fails the command with the same open error as a file argument.
- A file whose first 4 KiB contains a NUL byte is rejected as binary, unless it is a journald export ([Export formats](#export-formats)). For `.gz`, that probe is the first 4 KiB of the inflated bytes. Bytes that are not UTF-8 are still text: an invalid sequence counts as one code point and is not rejected.
- A final extension `.gz`, in any case, is gzip, unless the name is `.tar.gz`. Concatenated members are one byte stream. The name under `.gz` selects the format (`app.log.gz` is lines, `events.json.gz` is one JSON document, `events.jsonl.gz` is JSON lines). A truncated or corrupt gzip stream fails with exit 2 and `Error: failed to parse '<path>': the gzip stream is truncated or corrupt`. Indexed gzip lines are stored in the corpus, like stdin, because a gzip member is not re-read by file offset. The corpus format is unchanged.
- `.tar`, `.tgz`, `.tar.gz`, `.tar.xz`, and `.zip` are read in place. Nothing is extracted. Members are visited in archive order, which does not depend on `--threads`. Each line's source is `bundle.tgz:var/log/syslog` (the path as given, a colon, and the member name). A leading `./` is removed and `\` is written as `/`. An absolute member name or a name that contains `..` is only that label. Directories, symlinks, hard links, and other non-regular members are skipped. A member whose first 4 KiB contains a NUL byte is skipped as binary, unless it is a journald export. Those skips are summarized on stderr as `Skipped N entries in '<bundle>' (…)`. Stdout and `--json` stay the match lines only. A `.gz` member is inflated in memory and then read as lines, JSON, or JSONL from the name under `.gz`. An encrypted zip entry exits 2 and names the entry (`entry '…' is encrypted; decrypt it first`). A whole-file OpenPGP payload (armored `-----BEGIN PGP MESSAGE-----` or a binary PKESK/SKESK/SEIPD packet), checked only after open or read fails, exits 2 with a decrypt hint (`gpg --decrypt`). Other corrupt or unreadable archives exit 2 with `the archive is truncated or corrupt`. A `.gz` member that is not a complete gzip stream exits 2 with the gzip error. An empty archive, or one with nothing to rank, exits 1. Indexed member lines are stored in the corpus, like stdin. The corpus format is unchanged.
- Archive reads stop at a limit and exit 2. The message names the number and the override flag: `an archive entry is larger than N bytes; raise the limit with --archive-max-entry-bytes`, and the same pattern for `--archive-max-bytes`, `--archive-max-entries`, and `--archive-max-ratio`. The defaults are 256 MiB for one member, 2 GiB of uncompressed payload, 100000 regular-file members, and a ratio of 1000 (uncompressed payload divided by the archive's size on disk). `grep` and `index` accept those flags to change the caps. The ratio is checked against the bytes nesso would parse, after inflating a `.gz` member.
- Lines: one chunk per nonblank line. Lines longer than 4096 code points are truncated after the 4096th code point; a UTF-8 character is never split. A trailing CR is stripped.
- JSON: only objects with a nonblank string field are kept (`message` by default, or `--json-field`). That string is what is embedded, stored, printed, and written as `--json` `text`. BM25 also indexes the object's other fields. Nested objects flatten as `parent.child`. Arrays repeat that path and add no index. A string contributes the key and the value. A number or boolean contributes the key and its JSON text (`true`, `false`, or the shortest decimal). Null is omitted. A top-level non-empty string named `time`, `host`, `level`, or `process` names that header field and does not change the embedded message or the line cut. Other keys, including `service`, stay lexical. Malformed lines and documents are skipped. A selected string longer than 4096 code points is truncated the same way; the lexical bag uses that truncated string. A JSON array is numbered `element N`, not `line N`. A corpus indexed before these extra terms still searches: it has only the selected string until `nesso index` is run again. Plain lines are unchanged.
- `grep` and `index` embed each line's message without its leading header (timestamp, epoch or date, host, pid and thread numbers, `[...]` fields, and a syslog `program[pid]:` tag). A level, a dotted component, or an upper-case subsystem word such as `KERNEL` starts the message and is still embedded. The header is cut only when the line starts with a known timestamp shape (ISO 8601, RFC 3164 syslog, RFC 5424, a bracketed timestamp, an epoch followed by a date, or `YYMMDD HHMMSS` / `YYYYMMDD-HH:MM:SS`); otherwise, or when nothing but digits and punctuation would remain, the whole line is embedded. The query is embedded whole. The header still counts for the dedup key, lexical scoring, stored text, and output. See [ADR 0017](adr/0017-embed-the-log-message-without-its-header.md).
- `grep` and `index` embed the first raw line of each masked dedup key once, in first-occurrence order, in a fixed window of 1024 texts sorted by token count. An identifier query under `auto` that has a BM25 hit does not embed; see [Commands](#commands). The key replaces variable tokens (numbers, hex runs of 6 or more characters, UUIDs, IP addresses with an optional port, absolute paths that contain a digit, HDFS `blk_` ids, timestamps, and tokens that mix letters and digits such as host and node names, sizes, and durations: `dn228`, `R02-M1-N0-C:J12-U11`, `126MB`, `30000ms`) with `<*>`. Words of two bytes (`v2`) stay literal, and a dot leader ends a token. Lines that share a key share a dense embedding and the same dense score. Each line is still printed and stored as its own text. Ties break by input order. `index` writes corpus format v3: one vector per distinct key, every input line in order (skipped lines included), each source's size and modification time, and the indexing policy (including dedup and mask rule versions). Stdin cannot be reread, so its text is stored in the corpus. `search` maps that file, scores each distinct vector once, and lists matching lines by score, then input order.
- `--json` on `grep` and `search` prints one JSON object per match. Keys, in order: `schema_version` (2), `rank`, `source`, `kind`, `line`, `score`, `text`, `occurrences`, `mode`, `dense`, `lexical`. `mode` is the effective mode after routing. `dense` and `lexical` are the raw dot product and BM25 score, or `null` when not computed. `score` is the value used for ranking in that mode. The object adds `occurrences`, how many input lines share that masked dedup key / distinct embedding id, always at least 1. Text output does not include the count unless `--group` is set. Counts stay on stderr. `index` has no `--json`. `grep --json --provisional` also writes provisional records (see [Provisional results](#provisional-results)).
- `--group` on `grep` and `search` prints one row per masked dedup key instead of one row per input line. The row's source, kind, line, and text are the first raw line of that key; with `--privacy`, the text is the masked template instead ([Privacy mode](#privacy-mode)). `occurrences` is the number of input lines in the key, the same count an ungrouped row already reports. `-k` is applied after that collapse, so it counts groups. Text rows put the count on the location: `line 1 (3): 0.8123: first raw line`, or `app.log:line 1 (3): 0.8123: first raw line` when the source is printed. JSON keeps `schema_version` 2 and the same keys; `occurrences` is the group size. The corpus format does not change. Without `--group`, text and JSON are unchanged.
- A group's `score` is the ranking score of its best member, and `dense` and `lexical` are that member's values. Groups then sort with the mode's comparator. Ties break by the first line's input ordinal. `dense`: every member shares the key's dot product, so the first line is the best member; `score` and `dense` are that dot product and `lexical` is null. `lexical`: a key is a hit when any member has BM25 above 0. Members whose own text contains the query as a case-sensitive substring rank before the others; within a tier the higher BM25 wins, then the lower ordinal. `score` and `lexical` are that member's BM25 and `dense` is null. `search` reads a file line's own text for that substring test, and uses the stored text when the line is stored or the source cannot be re-read. A key with no positive BM25 is omitted. With no positive BM25 anywhere, lexical still falls back to hybrid. `hybrid`: the best member is the highest fused score (`0.8·z(dense) + 0.2·z(bm25)·coverage²` over the same lines as an ungrouped hybrid search, where `coverage` is the share of the query's terms in that line, and is 1 for a query with an identifier token), then the lower ordinal. `score` is that fused value, `dense` is the shared dot product, and `lexical` is the best member's BM25. `auto` routes the same way as an ungrouped search and then uses that effective mode's rule. `mode` is the effective mode. Any `--threads` value prints the same bytes.
- Hybrid and lexical `grep` keep per-line terms and BM25 state in memory for the duration of the command; large inputs use more RAM than dense-only search.
- Empty and ASCII-whitespace-only lines and JSON string values are skipped and counted as empty lines. ASCII whitespace is space, tab, newline, carriage return, vertical tab, and form feed; other Unicode whitespace is not treated as blank. Nonblank text is not trimmed. JSON values without the selected string field are also skipped. Overlong log lines and JSON string values are truncated. Skip and truncation counts are printed on stderr. Re-index an existing corpus to remove previously indexed blank records.
- `search` re-reads each matching line from its source file. The corpus keeps each source path as `index` was given it. A relative path is read next to the corpus file when a file of that name is there, and otherwise from the current directory, so `nesso search -i a/app.nesso` from another directory still reads `a/app.log` when `index` ran in `a` on `app.log`. A file in the current directory that still has the indexed size and time is read over one next to the corpus that does not. Output still prints the stored path. The size and time check, field filters, and `--trace` read the same file.
- When a source changed, is missing, or cannot be read, `search` warns on stderr (`Warning: source 'app.log' is missing.`) and prints the indexed text instead. The corpus stores the first raw line of each masked dedup key, not every file line, so that line, and a `--group` row, prints its own indexed text, and any other line of the key prints the key's masked template (`login from <*> port <*>`): never the values of another line. Stdin, gzip, archive members, and the messages of [export formats](#export-formats) are stored in the corpus and are not re-read.
- `search` refuses a corpus written by an older format (v2) or a different model, vocabulary, quantization, vector size, or prompt-prefix rule (`embed.prefix`; a corpus without that key reads as `none`); re-run `nesso index`. The error names the first key that differs and both values, for example `(model.id: stored X, loaded Y)`. A corpus over this build's source, line, distinct-text, or lexical caps fails with `the corpus exceeds this nesso's limits`, and `index` stops with the same message when its input reaches any of them. When only the batch, truncation, dedup, mask, or embedded-text policy differs (`embed.text`; a corpus without that key reads as `line`, the whole line), it warns once on stderr and continues.

## Export formats

nesso reads OpenTelemetry, container, and journald exports. Export-and-search commands for common stacks are in [Recipes](recipes.md). It recognizes them from the content, not the file name, so there is no flag. Each source (a file, a rotated file, a `.gz`, an archive member, or stdin) is recognized from its first nonblank record.

| Format | Recognized by | Message |
| --- | --- | --- |
| OpenTelemetry Collector file exporter (JSON) | a top-level `resourceLogs` array | each log record's `body.stringValue` |
| Docker `json-file` | string `log`, `stream`, and `time` keys | `log`, without its final newline |
| `journalctl -o json` | `__CURSOR` and `__REALTIME_TIMESTAMP` keys | `MESSAGE` |
| `journalctl -o export` | `__CURSOR=` or `__REALTIME_TIMESTAMP=` anywhere in the first record | `MESSAGE` |
| Kubernetes CRI | `2026-01-02T03:04:05.123456789Z stdout F payload` | the payload |

- The message is what is embedded, printed, stored, and written as `--json` `text`, with the header cut described above applied to it. It is truncated at 4096 code points like a line.
- BM25 also indexes the record's other fields, flattened like the other fields of a JSON object. For OpenTelemetry those include the record's `resource` and `scope`. For CRI, BM25 indexes the whole line.
- OpenTelemetry attributes (resource, scope, and log record) are indexed under their own names, so `service.name checkout` and `host.name web-1` are terms. A string, integer, double, or boolean value is indexed as written; an array or key-value list stays nested under the name. `traceId` and `spanId` are indexed as `trace_id` and `span_id`; an empty or all-zero id is left out.
- Some fields of a record are also read as its time, service, host, level, process, trace id, and span id. Only strings count unless the table says otherwise. These slots are not printed except as listed under [Follow a trace](#follow-a-trace). [Filter by field](#filter-by-field-experimental) selects lines by service, host, and level.

| Slot | OpenTelemetry | journald | Docker, CRI |
| --- | --- | --- | --- |
| time | `timeUnixNano`, else `observedTimeUnixNano` (decimal string or integer, not 0) | `__REALTIME_TIMESTAMP` | `time`, or the leading timestamp |
| service | resource attribute `service.name` | `_SYSTEMD_UNIT`, else `SYSLOG_IDENTIFIER` | |
| host | resource attribute `host.name` | `_HOSTNAME` | |
| level | `severityText`, else `severityNumber` (1-4 TRACE, 5-8 DEBUG, 9-12 INFO, 13-16 WARN, 17-20 ERROR, 21-24 FATAL) | `PRIORITY` 0-7 (EMERG, ALERT, CRIT, ERR, WARNING, NOTICE, INFO, DEBUG) | |
| process | | `SYSLOG_IDENTIFIER` | |
| trace id, span id | `traceId`, `spanId` | | |

  The container `stream` field fills no slot.
- A JSON object that is not one of those exports still fills the same slots from its own fields. Trace and span ids accept `trace_id`, `traceId`, `traceID`, `span_id`, `spanId`, and `spanID`, including under `attributes` (a string map or a key/value list). An empty or all-zero id is left out. `service`, `service.name`, and `serviceName` fill service, then `attributes` or `resource.attributes` `service.name`. `level`, else `severity` or `severityText`, fills level. `nesso search --trace` follows those ids: the id is not a corpus field, and search reads the source again when the line's terms contain `trace` and `id`.
- A source that is not recognized is read exactly as before. In a `.json` or `.jsonl` source, a top-level object that has the `--json-field` string still prints that string. `--json-field` is not looked up inside the log records of an OpenTelemetry object. A record that does not match the recognized format is also read as before.
- In a source read as lines (`.log`, no extension, stdin), a recognized Docker, journald JSON, or CRI record prints its message instead of the raw line. `--json-field` does not apply to those sources.
- A record without a string message, such as a `MESSAGE` that `journalctl -o json` writes as a byte array or an OpenTelemetry body that is not a string, is skipped as missing the field. A blank message is skipped as empty.
- One OpenTelemetry line can hold several log records, so they are numbered `element N` across the source. The other formats are numbered `line N`; a journald export record is numbered by its first line.
- A journald export record is one chunk, even when `MESSAGE` spans several lines. Binary fields are read; a field holding a NUL byte or bytes that are not UTF-8 is left out of BM25, and a record whose `MESSAGE` holds a NUL byte is skipped as malformed.
- CRI partial lines (tag `P`) are not joined: each line is one record.
- A `.json` file that holds one export record per line, such as a Collector file or `journalctl -o json` output saved under that name, is read line by line.
- A journald export is read as one under any name, `.json` and `.jsonl` included.
- `.zst` files are not decompressed. Pipe them in, for example `zstd -dc journal.log.zst | nesso grep "disk full"`.

## Filter by field (experimental)

`grep` and `search` take `--host`, `--level`, and `--service`, and rank only the lines that match. **Experimental.** The flag names and the matching rules may change before the command-line contract is frozen in a later minor release, and [ADR 0009](adr/0009-command-line-contract-and-json-lines.md) does not cover them yet. The `overview` and `index` commands do not take them (exit 2). The [MCP tools](#tools) `grep` and `search` take one `trace`, `service`, and `level` each; `overview` does not. Time filters do not exist. `trace` on an MCP tool is the trace id of the line. The command line follows a hit's trace with `--trace` and does not take a trace-id filter.

```bash
nesso grep "connection refused" app.log --level error
nesso grep "timeout" checkout.jsonl gateway.jsonl --service checkout --level error --level warn
nesso search "timeout" -i corpus.nesso --host web-1 --host web-2 -k 5
```

- A line's host, level, and service are its [slots](#export-formats): the record's own string when it has one (a top-level JSON `host` or `level`, or the OpenTelemetry, journald, Docker, or CRI field in the slot table), else the host and level that the plain-line header reading names, else none. A plain line never has a service. A level read from a plain line loses its `[x]`, `<x>`, or `x:` wrapper.
- `--host` and `--service` match byte for byte. `--level` matches ignoring ASCII case and has no aliases: `WARN` does not match `WARNING`, and `ERR` does not match `ERROR`, so pass each spelling the input uses.
- A flag can be repeated, and its values are alternatives: `--level error --level warn` keeps both. Different flags must all match. A line without a value for a filtered slot is left out. An empty value exits 2. `--level=error` works too.
- Filtering comes before ranking, so `-k 5 --level error` returns up to 5 error lines, not the error lines among the top 5. With `--group`, lines are filtered before they are grouped, and a group's count is its lines that pass. With `--trace`, the filter selects the hits that are followed from, and the rows of the trace are not filtered.
- `grep` embeds only the lines that pass, so its scores are those of grepping the passing lines in input order, not the unfiltered scores of those lines. Hybrid and lexical BM25 statistics come from those lines too, while a filtered `search` uses the statistics of the whole corpus, so the scores of the two can differ even when the order agrees.
- `search` stores no slots in the corpus, so a filtered `search` reads the sources again and takes each line's slots from its own record. A line from stdin or an archive member, or from a file that changed or is missing since indexing, cannot be checked: a filter never keeps it, and stderr counts it as unverified.
- stderr gets one line whenever a filter is set, `Filters kept 3 of 15 lines.`, with ` 2 lines unverified: the source could not be read again.` appended when `search` could not check some lines. Without a filter nothing is added.
- When no line passes, stdout is empty and the exit code is 1, as for any other no match. A file with no indexable line keeps its own error.
- The same inputs and flags print the same bytes on every run, whatever `--threads` is.

## Follow a trace

`--trace` on `grep` and `search` ranks as usual, then prints every line that shares a trace id with the top hit, instead of the matches. `--trace=N` (or `--trace N`) follows the traces of the top N hits, 1 to 1000. Write the number with `=`, or put a bare `--trace` last: an argument after it may be read as the number (`app.log --trace other.log` exits 2).

```bash
nesso grep "payment timeout" checkout.jsonl gateway.jsonl --trace
nesso search "payment timeout" -i corpus.nesso --trace=3
```

- Trace ids come from OpenTelemetry records and from the JSON fields in [Export formats](#export-formats) (`trace_id`, `traceId`, `traceID`, including under `attributes`). The trace covers every file and source of the run or the corpus, so the services may be in different files.
- Lines are ordered by timestamp, then input order. Lines without a timestamp follow the timed ones. A record that was skipped (for example a body that is not a string) is not listed.
- Each distinct trace is printed once, under `trace ID (rank R):`, where R is the rank of its best hit. Rows are `SOURCE:line N: TEXT` (`element N` for OpenTelemetry) with no score; the source is printed as for match rows.
- With `--json`, each row is one object with the keys `schema_version` (2), `record` (`trace_line`), `trace` (1-based), `rank`, `position`, `source`, `kind`, `line`, `text`, `trace_id`, and `span_id` (`null` when absent).
- stderr names each hit that has no trace id, and for each trace gives the number of lines and sources and how many lines of the input have no trace id and were not considered.
- The command exits 1 when none of the hits has a trace id. `--trace` cannot be combined with `-k`, `--group`, or `--provisional`.
- `search` finds a trace's lines through the BM25 postings, whatever `--mode` is, and reads their sources again to confirm each id and read its time. A corpus without postings exits 2. Lines whose source cannot be re-read (stdin, an archive member, a changed or missing file) are listed last from the stored text, and stderr counts them as unverified. A hit from such a source cannot be followed from. A gzip file is read again and its lines are matched by record number and text.

Match records of `grep --json` and `search --json` add `trace_id` and `span_id` after `lexical` when the line has them. `search` reads the source again to get them, so a line whose source cannot be re-read has neither.

## Limits and memory

- A corpus holds at most 1,000,000 sources, 10,000,000 lines, 1,000,000 distinct texts (one per masked dedup key), 4,000,000 lexical terms, and 512 MiB of lexical data. `index` stops when the input reaches any of them, and `search` refuses a corpus past them. Both exit 2. The error reports that a limit was exceeded.
- `search` memory grows with the line count. It maps the corpus file and builds about 64 bytes of line metadata per line, about 640 MB at the 10,000,000-line cap, plus per-line lexical postings. The 64-byte and 640 MB figures are approximate, from the line-metadata layout on x86-64.
- `index` bounds its Finish working set (unique-term runs, the merge, and posting encode) to an internal 1.5 GiB budget. It still keeps every distinct text in memory.
- `grep` builds no corpus, so these caps do not apply. In hybrid and lexical mode its memory grows with the input ([Files](#files)).
- `nesso mcp` keeps the prepared input of `grep` calls between calls, up to 1 GiB of estimated bytes by default (`--session-memory`, `0` keeps nothing), on top of the memory a call uses while it reads ([Kept state between grep calls](#kept-state-between-grep-calls)).
- The [embedding cache](#embedding-cache), when used, holds at most 1.5 GiB of allocated disk space by default (`--cache-max-bytes`).
- The nightly real-log benchmark fails when a command's peak RSS exceeds 1.5 GiB plus tolerance (that workflow sets `NESSO_BENCH_RSS_TOLERANCE` to 0.15). It runs on the first 1,000,000 HDFS lines and the first 1,000,000 Thunderbird lines. That is a CI gate on those inputs, not a guarantee for every input ([Benchmarks](benchmarks.md)).
- Split a very large input into several corpora, for example per host or per day, or run `grep` with `--mode dense` on a subset.

## What this is not

- Not a hosted service. Text stays on the machine. There is no network server, no cloud call, and no API key. `nesso mcp` talks only over the stdin and stdout of the client that started it.
- Linux only.

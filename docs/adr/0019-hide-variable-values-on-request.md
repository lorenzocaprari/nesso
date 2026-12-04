---
status: "proposed"
date: "2026-12-02"
decision-makers: Lorenzo Caprari
---

# Hide variable values in output on request

## Context and Problem Statement

`grep`, `search`, and `overview` print raw log lines. `overview` and `--group` print the masked key but cite the first raw line of each type as `text`. A user who wants to share which event types a log has, and how often they occur, or an agent client that should see the shape of a log but not its hosts, addresses, users, or ids, has no way to get the rows without those values. Lines are already split into a masked template and its variables (`SplitLineStructure`, `MaskTemplate`, `template-v2`), but that split only decides grouping and embedding.

## Decision Drivers

* Output without the flag stays byte for byte the same ([ADR 0009](0009-command-line-contract-and-json-lines.md)).
* The same binary, inputs, and flags print the same bytes ([ADR 0003](0003-byte-identical-determinism.md)), offline ([ADR 0005](0005-offline-local-data.md)).
* Grouping keys, `template-v2`, the embedded text, and corpus format v3 do not change, so no re-index and no ranking change.
* A user can tell what is masked and what is not.

## Considered Options

* A display policy over the existing template, with an explicit reveal (chosen).
* Mask at index time: store masked text in the corpus.
* A `redact` command that writes a masked copy of the log.

## Decision Outcome

Chosen option: "A display policy over the existing template, with an explicit reveal", because it reuses the split that already exists, changes no stored data, and leaves the default output alone.

* **Flags.** `--privacy` on `grep`, `search`, and `overview`, off by default. `--reveal-values` prints the values after all and is a usage error without `--privacy`, so nobody believes they are in privacy mode when they are not. With both, stdout is byte for byte the output without either.
* **What is masked.** A printed line is `PrivacyMask(text)`: `MaskTemplate` (`template-v2`, unchanged), then a display-only rule that masks addresses `local@domain` (`src/parser/privacy_mask.hpp`). The address rule is one left-to-right pass over bytes, with no locale and no regular expression, like `MaskTemplate`. It runs on the template, so `<*>` counts as part of an address, and its result holds no address that a second pass would mask. It is not part of the dedup key and has no rule version, because nothing is stored with it.
* **Not masked.** Letter-only names outside an address (`db-primary`, `user=alice`), free text, two-byte words, paths with no digit, and `source`, which stays the path the user gave. Privacy mode lowers what a row shows; it is not anonymization, and the documentation says so.
* **Rows.** `text` is the masked line, also on `--group` and `overview` rows, which no longer cite the first raw line. The `overview` `key` gets the address rule too, so it equals `text`; two types that differ only by a letter-only address print the same `key`, with their own counts. `trace_id` and `span_id` are identifiers, so match and `trace_line` rows leave them out; `--trace` still follows traces, `trace` and `position` keep the rows of one trace together, and the text header and the stderr summary name a trace by its number. Counts, ranks, and scores print as before.
* **Stderr.** Provisional rows on a terminal and `--json --provisional` records use the same rendering. Warnings and errors quote paths and counts, not line text, so they need no change.
* **MCP.** The tools take `privacy` (default true) and `reveal_values` (default false), with the same meaning; `reveal_values` with privacy off is an error result. Privacy is on by default there because the tools are experimental and their client is an agent whose context may leave the machine. `nesso mcp --no-privacy` sets the default for calls that omit `privacy`, and the `inputSchema` default says which default the server has. Amended by [ADR 0022](0022-slim-the-mcp-tool-surface.md) (2026-12-04): the MCP tools take `privacy` only. `reveal_values` and its error are gone from MCP, a call that passes it gets `unknown argument: reveal_values`, and a client passes `privacy: false` to see the values. The command line keeps `--reveal-values`.
* **Library.** `nesso::Grep`, `nesso::Search`, and `nesso::Overview` still return raw lines. The policy is in the CLI renderers (`ValueDisplay`), and the detector is in `src/parser/` so a later command can call it.

### Consequences

* Good, because a run can be shared or handed to an agent with event types and counts but without the values of the documented classes.
* Good, because nothing stored changes: no re-index, the same ranking, and the same groups.
* Good, because the default CLI output is unchanged, and `--reveal-values` makes it again.
* Bad, because letter-only user and host names outside an address still print. A user who needs them hidden has to check the output.
* Bad, because two types can print the same masked text and `key`, so a reader cannot tell them apart by text alone.
* Bad, because MCP tool results change shape by default. The tools are experimental (ADR 0009, amendment 2026-12-01).

### Confirmation

`test/unit/parser/privacy_mask_test.cpp` covers the address rule and its near-misses. `test/unit/nesso/render_json_test.cpp`, `render_text_test.cpp`, `overview_render_test.cpp`, `live_view_test.cpp`, and `mcp_tools_test.cpp` check the masked rows, the ids that are left out, and that `Shown` is today's bytes. `test/functional/features/privacy.feature` and `mcp.feature` check that IPs, UUIDs, mixed host names, addresses, timestamps, and trace ids do not reach stdout or stderr, that `--reveal-values` and, through MCP, `privacy: false` restore the bytes, and that exit codes do not change. `test/fuzz/fuzz_parser.cpp` checks that the privacy text is the template with addresses masked, never longer, and unchanged by a second pass.

## Pros and Cons of the Options

### A display policy over the existing template, with an explicit reveal

* Good, because it is a rendering choice: same groups, scores, and corpus.
* Good, because the masked classes are the ones `docs/usage.md` already lists for the dedup key, plus one display rule.
* Bad, because the classes are lexical, so some values are not recognized.

### Mask at index time: store masked text in the corpus

* Good, because a corpus could be shared without its values.
* Bad, because it changes stored text, the corpus policy, and lexical scoring, and needs a re-index.
* Bad, because the values could not be revealed from the corpus.

### A `redact` command that writes a masked copy of the log

* Good, because the masked file could go anywhere.
* Bad, because it is a new command that writes files, outside this change. The detector lives in `src/parser/` so it can be added later.

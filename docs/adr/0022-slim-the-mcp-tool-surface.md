---
status: "proposed"
date: "2026-12-04"
decision-makers: Lorenzo Caprari
---

# Slim the MCP tool list and return compact text rows

## Context and Problem Statement

A client that starts `nesso mcp` receives the three tools in `tools/list` and, in Claude Code, resends them with every model request of a session. A `grep` or `search` call returns one text block per match, each a `--json` row ([ADR 0009](0009-command-line-contract-and-json-lines.md)), and the history of those rows is resent on every later request as well. Both are counted as input tokens.

The language-model runs on the 28-task hard development split of [nesso-bench #68](https://github.com/lorenzocaprari/nesso-bench/pull/68) (one Sonnet repeat per arm; the test split was not read) compared the nesso tools with a single `search` tool over a keyword index (the `xerj` arm) and with `grep`:

| Arm | Found | Tool calls | Input tokens (incl. cache) |
| --- | ---: | ---: | ---: |
| nesso, first run (earlier build) | 28 | 89 | 1,349,140 |
| nesso, build with the compact overview | 27 | 92 | 1,457,614 |
| keyword-index `search` tool | 25 | 113 | 854,472 |

The nesso tools found more and made fewer calls, and cost 41% more input tokens than the keyword-index tool. Two measurements account for most of it:

* **The tool list.** The three nesso tools are 9,603 bytes of `tools/list` JSON; the one-tool server is 487 bytes. The first request of a session was about 6,800 input tokens against about 3,500, and that prefix is resent on every request: 53% of the nesso arm's input tokens against 44% of the other's. `host`, `level`, and `service` take 980 bytes in each tool, and `privacy` and `reveal_values` another 453. In the 92 calls of the plain nesso rerun, `level` was passed 3 times, `reveal_values` 3 times, and `host`, `service`, and `trace` never.
* **The rows.** A `grep` or `search` row averages 368 bytes over 1,062 rows. The line's text is 37% of that, and the absolute path in `source`, repeated on every row, 23%. `schema_version`, `kind`, `score`, `mode`, `dense`, `lexical`, `occurrences`, and `rank` make up most of the rest. A `N:text` row of the other tool averages 146 bytes. A median `search` call returned 3,904 bytes against 2,174.

The same runs show that agents set `top_k` explicitly in every call, so a lower default would change nothing, and that they passed `privacy: false` in most calls.

Which parts of the MCP surface should an agent be sent, and in what shape, so that its cost is no more than a plain indexed search while it keeps finding what the nesso tools find?

## Decision Drivers

* The command line stays as it is: text and `--json` rows, flags, and exit codes are byte for byte unchanged ([ADR 0009](0009-command-line-contract-and-json-lines.md), [ADR 0003](0003-byte-identical-determinism.md)).
* The MCP tools are experimental; their arguments and result shape may change in a minor release (ADR 0009, amendment 2026-12-01).
* A result must have a deterministic byte count: the same inputs give the same bytes ([ADR 0003](0003-byte-identical-determinism.md)).
* Accuracy is not given up for cost: the change is kept only if agents still find what they found.
* Arguments agents do not use cost bytes on every request; a rarely needed capability is cheaper in the CLI, where it costs nothing per request.

## Considered Options

* Status quo: three tools with every argument, one JSON row per block.
* Slim the tool list and return compact text rows from MCP `grep` and `search`; trim the `overview` rows the same way (chosen).
* Slim only the tool list and keep the JSON rows.
* Merge `grep` and `search` into one tool.
* Drop `overview` from MCP.

## Decision Outcome

Chosen option: "Slim the tool list and return compact text rows from MCP `grep` and `search`; trim the `overview` rows the same way", because the two measured causes are separate, each is a change to the MCP layer only, neither removes a tool or a result, and a later run can show whether it is enough.

* **Tool list.** The three tools are described in one or two short sentences, with short argument descriptions, no `title`, no `additionalProperties`, and no `minimum`, `maximum`, or `minItems` that the server already checks and reports in its error result. The `name`, `description`, and `inputSchema` of the three `tools/list` entries are at most **2,500 bytes** of compact JSON together; a draft of the three entries is 2,461. A test fixes the budget.
* **Arguments dropped from the MCP schemas.** `trace`, `reveal_values`, `host`, `level`, and `service`, on every tool that had them, including the `host`, `level`, and `service` that [ADR 0021](0021-compact-overview-for-mcp.md) added to the MCP `overview`. The CLI keeps `grep --trace`, `--reveal-values`, and the `--host`, `--level`, and `--service` of `grep` and `search`; the core filter code does not change. `level` is dropped with the others: agents used it in 3 of 92 calls, and keeping it costs about 126 bytes per tool (about 380 bytes in all), which breaks the budget. A call that passes a dropped argument is an error result, `unknown argument: level`, as for any unknown argument. This ADR amends the **MCP** paragraphs of [ADR 0019](0019-hide-variable-values-on-request.md) and ADR 0009 (2026-12-02 and 2026-12-04): to see variable values an MCP client passes `privacy: false`; `reveal_values` and its error are gone from MCP only.
* **Kept.** `query`, `files` or `index`, `top_k` (default 5; 10 for `overview`), `mode`, `group`, `json_field`, `privacy`, and, on `overview`, `by` and `max_bytes`.
* **New argument `format`** on MCP `grep` and `search`: `text` (default) or `json`. `json` returns what the tools return today: one block per row, each exactly a line of `--json`, with `schema_version` 2.
* **Compact text result.** With `format: text`, a call returns **one** text block. Rows keep rank order. The block begins with a header line `== <source>`; a new header line follows whenever the next row has another source, so a one-file call names its source once. Each row is `<line>:<text>`, with ` x<N>` appended when `group` is true and the group has N > 1 lines. `rank`, `kind`, `score`, `mode`, `dense`, `lexical`, `occurrences` and `schema_version` are not in text rows, and neither are `trace_id` and `span_id`, which `format: json` still carries when privacy is off. A line break or other control character inside `text` is replaced by a space and invalid UTF-8 by U+FFFD, so a row is one line. A call that ranks nothing is the same non-error block as today.
* **`overview` rows.** The compact object of ADR 0021 keeps its keys but drops `kind` from each row, and names the source once: a `source` key after `types` holds it when every row has the same source, and a row carries `source` only when the sources differ. `schema_version` stays 2 and `record` stays `overview`: the object is new in ADR 0021 and experimental. `max_bytes` still bounds the object. `host`, `level`, and `service` are gone from it, and with them the `Filters kept 0 of N lines.` result text, which no MCP tool can produce without a filter argument.
* **Docs.** [docs/usage.md](../usage.md) and ADR 0009 describe the text block, `format`, the dropped arguments, and the byte budget of the tool list.

### Consequences

* Good, because it removes about 6,800 of the 9,603 bytes sent with every request (the three entries keep their short `annotations`, about 100 bytes each), and cuts a row from about 368 to about 150 bytes, without removing a tool or a way to get the old rows.
* Good, because the CLI is untouched, and so are ranking, filters, and privacy in the core.
* Good, because the byte budget of the tool list is a test, so it does not grow back unnoticed.
* Bad, because MCP clients that parse the JSON rows must pass `format: json`, and clients that used `trace`, `host`, `level`, `service`, or `reveal_values` through MCP must use the CLI or `privacy: false`. The tools are experimental.
* Bad, because the text rows have no scores, so an agent cannot see how close the best and the tenth match were.
* Neutral, because the savings are first-order estimates from the runs above (about 20% from the tool list and about 22% from the rows, on a basis of 1,457,614 tokens). The confirmation run measures them.

### Confirmation

After the change, run the plain nesso arm (and no other) of `scripts/eval-agent-llm` three times with Sonnet on the nesso-bench hard development split, not the test split, with a nesso build that has it. Keep the change if the mean input tokens of the three repeats are at most 854,472, the total of the keyword-index arm in nesso-bench #68, and the found count is 28 of 28 in each repeat, or at least the mean of the two plain nesso runs recorded in nesso-bench #65 and #68 (27.5) with no repeat below 27. Otherwise revise: put back a dropped argument that a run shows is needed, or give the text rows a score. Do not read the test split for that decision.

## Pros and Cons of the Options

### Status quo: three tools with every argument, one JSON row per block

* Good, because nothing changes for current MCP clients.
* Bad, because it is the arm that cost 41% more input tokens than a plain indexed search in nesso-bench #68.

### Slim the tool list and return compact text rows; trim the `overview` rows the same way

* Good, because it targets the two measured causes and keeps all three tools.
* Good, because the JSON rows stay one argument away.
* Bad, because it removes five arguments from MCP and the text rows carry no score.

### Slim only the tool list and keep the JSON rows

* Good, because no result changes, so clients that parse rows are unaffected.
* Bad, because it leaves about a third of the gap in nesso-bench #68 (the rows) in place, so the target is out of reach by the estimates above.

### Merge `grep` and `search` into one tool

* Good, because one tool and one description would save about 250 more tokens per request after the slimming.
* Bad, because one tool with a `files` mode and an `index` mode is easier to call wrongly, and the saving is about 2% once the list is slim. It is worth a run of its own, not part of this change.

### Drop `overview` from MCP

* Good, because unforced agents rarely call it (5 of 28 sessions in the nesso-bench #65 Sonnet run), and it is the largest tool entry.
* Bad, because it has not been measured without it, and it is the one model-free entry point. After the slimming its entry is about 740 bytes.

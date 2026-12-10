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

* **Tool list.** The three tools are described in one or two short sentences, with short argument descriptions, no `title`, no `additionalProperties`, and no `minimum`, `maximum`, or `minItems` that the server already checks and reports in its error result. The `name`, `description`, and `inputSchema` of the three `tools/list` entries are at most **2,500 bytes** of compact JSON together; a draft of the three entries is 2,461. A test fixes the budget. The [amendment of 2026-12-04](#amendment-2026-12-04) raises the budget to 2,700 bytes.
* **Arguments dropped from the MCP schemas.** `trace`, `reveal_values`, `host`, `level`, and `service`, on every tool that had them, including the `host`, `level`, and `service` that [ADR 0021](0021-compact-overview-for-mcp.md) added to the MCP `overview`. The CLI keeps `grep --trace`, `--reveal-values`, and the `--host`, `--level`, and `--service` of `grep` and `search`; the core filter code does not change. `level` is dropped with the others: agents used it in 3 of 92 calls, and keeping it costs about 126 bytes per tool (about 380 bytes in all), which breaks the budget. A call that passes a dropped argument is an error result, `unknown argument: level`, as for any unknown argument. This ADR amends the **MCP** paragraphs of [ADR 0019](0019-hide-variable-values-on-request.md) and ADR 0009 (2026-12-02 and 2026-12-04): to see variable values an MCP client passes `privacy: false`; `reveal_values` and its error are gone from MCP only.
* **Kept.** `query`, `files` or `index`, `top_k` (default 5; 10 for `overview`), `mode`, `group`, `json_field`, `privacy`, and, on `overview`, `by` and `max_bytes`.
* **New argument `format`** on MCP `grep` and `search`: `text` (default) or `json`. `json` returns what the tools return today: one block per row, each exactly a line of `--json`, with `schema_version` 2.
* **Compact text result.** With `format: text`, a call returns **one** text block. Rows keep rank order. The block begins with a header line `== <source>`; a new header line follows whenever the next row has another source, so a one-file call names its source once. Each row is `<line>:<text>`, with ` x<N>` appended when `group` is true and the group has N > 1 lines. `rank`, `kind`, `score`, `mode`, `dense`, `lexical`, `occurrences` and `schema_version` are not in text rows (the amendment of 2026-12-04 adds `score` back), and neither are `trace_id` and `span_id`, which `format: json` still carries when privacy is off. A line break or other control character inside `text` is replaced by a space and invalid UTF-8 by U+FFFD, so a row is one line. A call that ranks nothing is the same non-error block as today.
* **`overview` rows.** The compact object of ADR 0021 keeps its keys but drops `kind` from each row, and names the source once: a `source` key after `types` holds it when every row has the same source, and a row carries `source` only when the sources differ. `schema_version` stays 2 and `record` stays `overview`: the object is new in ADR 0021 and experimental. `max_bytes` still bounds the object. `host`, `level`, and `service` are gone from it, and with them the `Filters kept 0 of N lines.` result text, which no MCP tool can produce without a filter argument.
* **Docs.** [docs/usage.md](../usage.md) and ADR 0009 describe the text block, `format`, the dropped arguments, and the byte budget of the tool list.

### Consequences

* Good, because it removes about 6,800 of the 9,603 bytes sent with every request (the three entries keep their short `annotations`, about 100 bytes each), and cuts a row from about 368 to about 150 bytes, without removing a tool or a way to get the old rows.
* Good, because the CLI is untouched, and so are ranking, filters, and privacy in the core.
* Good, because the byte budget of the tool list is a test, so it does not grow back unnoticed.
* Bad, because MCP clients that parse the JSON rows must pass `format: json`, and clients that used `trace`, `host`, `level`, `service`, or `reveal_values` through MCP must use the CLI or `privacy: false`. The tools are experimental.
* Bad, because the text rows have no scores, so an agent cannot see how close the best and the tenth match were. The confirmation run below found this costly, and the amendment of 2026-12-04 gives the rows a score.
* Neutral, because the savings are first-order estimates from the runs above (about 20% from the tool list and about 22% from the rows, on a basis of 1,457,614 tokens). The confirmation run measures them.

### Confirmation

After the change, run the plain nesso arm (and no other) of `scripts/eval-agent-llm` three times with Sonnet on the nesso-bench hard development split, not the test split, with a nesso build that has it. Keep the change if the mean input tokens of the three repeats are at most 854,472, the total of the keyword-index arm in nesso-bench #68, and the found count is 28 of 28 in each repeat, or at least the mean of the two plain nesso runs recorded in nesso-bench #65 and #68 (27.5) with no repeat below 27. Otherwise revise: put back a dropped argument that a run shows is needed, or give the text rows a score. Do not read the test split for that decision.

The first run of this confirmation failed; see the [amendment of 2026-12-04](#amendment-2026-12-04), which also states what is run next.

## Pros and Cons of the Options

### Status quo: three tools with every argument, one JSON row per block

* Good, because nothing changes for current MCP clients.
* Bad, because it is the arm that cost 41% more input tokens than a plain indexed search in nesso-bench #68.

### Slim the tool list and return compact text rows; trim the `overview` rows the same way

* Good, because it targets the two measured causes and keeps all three tools.
* Good, because the JSON rows stay one argument away.
* Bad, because it removes five arguments from MCP and the text rows carry no score (superseded for the score by the amendment of 2026-12-04).

### Slim only the tool list and keep the JSON rows

* Good, because no result changes, so clients that parse rows are unaffected.
* Bad, because it leaves about a third of the gap in nesso-bench #68 (the rows) in place, so the target is out of reach by the estimates above.

### Merge `grep` and `search` into one tool

* Good, because one tool and one description would save about 250 more tokens per request after the slimming.
* Bad, because one tool with a `files` mode and an `index` mode is easier to call wrongly, and the saving is about 2% once the list is slim. It is worth a run of its own, not part of this change.

### Drop `overview` from MCP

* Good, because unforced agents rarely call it (5 of 28 sessions in the nesso-bench #65 Sonnet run), and it is the largest tool entry.
* Bad, because it has not been measured without it, and it is the one model-free entry point. After the slimming its entry is about 740 bytes.

## Amendment 2026-12-04

The change as built (nesso 745a4e0, #423) was run through the confirmation above, and it failed. This amendment changes the text rows, adds a footer, and raises the byte budget. The decision text above stays where it still holds. The amendment's code landed in #427 (c3de88b): [docs/usage.md](../usage.md), the MCP section of [ADR 0009](0009-command-line-contract-and-json-lines.md), `CHANGELOG.md`, and the budget rule in `AGENTS.md` already describe it. The record stays `proposed` until a confirmation run of that build passes.

### Confirmation run of the build

Plain nesso arm, Sonnet, three repeats, the 28 tasks of the hard development split of nesso-bench, at most 12 turns and 300 s per task. The test split was not read.

| | Repeat 1 | Repeat 2 | Repeat 3 | Mean | Rule |
| --- | ---: | ---: | ---: | ---: | --- |
| Found | 23 | 26 | 27 | 25.3 | 28 each, or a mean of at least 27.5 and none below 27 |
| Tool calls | 113 | 96 | 103 | 104 | |
| Input tokens (incl. cache) | 1,100,582 | 928,830 | 983,264 | 1,004,225 | at most 854,472 |

The run fails on both counts. Three sessions reached the turn budget and wrote no usage record, and the first summary counted them as 0 tokens (a mean of 813,585, which would have passed). The figures above sum the usage of each such session's streamed assistant messages. On completed sessions that sum equals the usage of the result exactly. The harness used for the next run counts streamed usage.

The tool list is 2,474 bytes (2,477 with `--no-privacy`), against 9,603 before this ADR and 487 for the keyword-index tool, so the list did what it was meant to. The mean is still 17% above the target, so the cost is elsewhere in the sessions.

Of the 84 sessions, 77 had a relevant line in some tool result and 76 cited one. Of the 8 sessions that missed, 7 never had a relevant line in any result: a retrieval miss, not a wrong pick. In 5 of the 8 the agent stopped after 1 to 4 calls and cited plausible lines that were wrong. Twenty sessions called `overview`, 3 of them first. An agent that cannot see how weak its best match was has no reason to keep searching, and a text row today gives it none.

A diagnostic run of the same build with `format` forced to `json` on every `grep` and `search` call (`--nesso-format json` in nesso-bench) separates the effect of the row format from the rest. The format-only comparison is recorded in nesso-bench once it completes.

### Decisions

* **Score on each text row.** A row of MCP `grep` and `search` with `format: text` becomes `<line>:<score>:<text>`, then ` x<N>` as before. `<score>` is the `score` of the same row in `--json`: the hybrid fusion score, the dense dot product, or the BM25 score, by mode. It is printed with exactly two decimals from the shortest round-trip digits that `--json` prints, rounded half away from zero, with `-` for a negative value, no `+`, and `0.00`, never `-0.00`, for a value that rounds to zero, and it does not read the locale, so the same inputs give the same bytes ([ADR 0003](0003-byte-identical-determinism.md)). `grep` has a score in every mode, the one `--json` prints, so both tools carry it. The header line and the escaping rules do not change, and a row still starts with digits and `:`.
* **Low-confidence footer.** When a call ranked in hybrid mode (an explicit `mode: hybrid`, or `auto` resolving to hybrid) and the raw score of the best row, the first one, is below 5.00, the ranked rows are followed by one more line: `Weak matches: best score <s> is under 5.00; try other words or overview.`, with `<s>` that score printed as in the rows. If `search` could not read a source again, the stale-source warning lines come after the footer when one is present, after the ranked rows when it is not, or after `No matches.`; they end the text block. With `group`, the best group's score decides. The raw score is compared, not the printed one, so a best score of 4.995 prints as `5.00` and still gets the footer (`best score 5.00 is under 5.00`). There is no footer for dense or lexical results, for `No matches.`, or with `format: json`, whose rows already carry `score`. The constant 5.00 is defined in one place in the code, and a test covers it, including the raw-versus-printed case. The footer still appears when the raw score is 0.00, including when hybrid scoring has no deviation and every z-score is 0 (a one-line corpus is the usual case), because the rule compares the raw score and does not try to detect an uncalibrated ranking.
* **Guidance.** The `search` description gets one sentence: "Results are ranked candidates; check they explain the report before concluding." Nothing else is added to the descriptions beyond a few words saying that rows carry a score, if the budget allows.
* **Budget.** The `name`, `description`, and `inputSchema` of the three `tools/list` entries are at most **2,700 bytes** of compact JSON together, in place of 2,500. As built in #427 the list is 2,578 bytes, or 2,581 under `--no-privacy`; a test pins both sizes. 2,700 is 72% below the 9,603 bytes before this ADR, so the list keeps most of its saving. The test that fixes the budget is 2,700.

### Where the threshold comes from

The 292 `grep` and `search` calls of the 84 sessions were replayed with `--json`, on the development split only. Of these, 198 ranked in hybrid mode (119 `search`, 79 `grep`), 69 in lexical mode, and 25 in dense mode. A call counts as a hit when a relevant line is among its rows. The hybrid score of the best row is the z-score fusion of [ADR 0011](0011-hybrid-search-and-identifier-routing.md), so it is comparable across queries.

| Best-row hybrid score | Hits, median | Misses, median |
| --- | ---: | ---: |
| `search` | 6.78 | 3.81 |
| `grep` | 7.12 | 6.54 |

Youden's J is highest at 4.87 for the pooled calls (true-positive rate 0.74, true-negative rate 0.60). For `search` alone, the rates recorded at 5.25 are 0.67 and 0.81 (J about 0.48). The threshold is 5.00, between the pooled optimum and that search-only figure, and rounded. On the 198 hybrid calls it flags 66 of 108 misses (61%) and 28 of 90 hits (31%), so the footer shows on 94 of 198 calls (47%). For `search` alone, at 5.00 it flags 47 of 58 misses and 19 of 61 hits (J about 0.50). The per-threshold curve is not in this repository, so this record does not name a search-only maximum. Dense and lexical calls are too few (25) or not comparable across queries (BM25 depends on the corpus), so the footer applies to hybrid results only. The threshold is re-derived only from development-split data, never from the test split.

### Consequences

* Good, because the agent sees how strong its best match was, and the footer names what to do when it is weak.
* Good, because the list keeps about 97% of its saving (2,700 bytes against 9,603 before this ADR; 2,578 as built in #427, against 2,474 in #423).
* Bad, because a row grows by 5 to 6 bytes (about 4% of a 146-byte row), and the footer adds one line to about 47% of the hybrid calls.
* Bad, because the footer is a heuristic: it misses 39% of the misses on the replay and flags 31% of the hits. It also flags a hybrid ranking whose raw score is 0.00, which includes a one-line corpus, where the score cannot distinguish match quality.
* Neutral, because the budget test is 2,700, and [docs/usage.md](../usage.md), ADR 0009, `CHANGELOG.md`, and the budget rule in `AGENTS.md` already describe the scored rows, the footer, and that budget.

### Confirmation after the amendment

After the code change, run the plain nesso arm of `scripts/eval-agent-llm` three times with Sonnet on the hard development split, with the harness that counts streamed usage for sessions cut off at the turn budget. Keep the change if the mean input tokens (incl. cache) are at most 854,472 and the found count is 28 of 28 in each repeat, or the mean is at least 27.5 with no repeat below 27. Otherwise revise again. Do not read the test split. A confirmation run of the #427 build has not been recorded in this repository.

## Amendment 2026-12-09

Agents looking up one trace id, or reading a top-k full of copies of one message, stopped after a single `search`. `trace`, `service`, and `level` go back on MCP `grep` and `search` as one string each, wired to the same slot filter as `--service` and `--level`. `trace` is the trace id of the line. It is not `nesso grep --trace`, which still follows the trace of a hit and stays a command-line flag. `host` and `reveal_values` stay off the tool list. `overview` does not take the three filters.

Identical message text in an MCP `grep` or `search` result is one row unless `group` is set. `top_k` counts those rows. The row keeps the best line's number, a repeat count, and the other line numbers, capped at 8. Text rows append ` xN also <lines>`. `format: json` adds `repeats` and `also_lines` and does not rename or drop a key. `group` stays opt-in and still collapses masked templates.

The tool-list budget stays 2,700 bytes. Descriptions say to raise `top_k` or pass `trace` for an id or an exact string, and that `group` collapses repeats. Flat JSON lines fill the trace, service, and level slots from `trace_id` / `traceId` / `traceID` and the service and severity names in [docs/usage.md](../usage.md), so `--trace` can follow an id that was never stored in the corpus. The record stays `proposed`.

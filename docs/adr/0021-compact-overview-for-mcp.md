---
status: "proposed"
date: "2026-12-04"
decision-makers: Lorenzo Caprari
---

# Serve a compact overview through MCP and keep the CLI table

## Context and Problem Statement

`overview` groups kept lines by the same masked key `--group` uses, with no model, and lists the top types by rarity or recency (`EventOrder::Rare` or `New`). The CLI prints a text table, or one `event_type` JSON Lines object per type (`schema_version` 2). The experimental `overview` MCP tool returns those `--json` objects, one text block per row, with default `top_k` 20. Each object repeats `schema_version`, `record`, `lines`, and `types`, and carries both `text` and `key`.

A language-model agent run on the 28-task hard development split of [nesso-bench #65](https://github.com/lorenzocaprari/nesso-bench/pull/65) (one repeat; the test split was not read) found that the plain nesso tools cited a labelled line in all 28 tasks with both Sonnet and Opus, and never missed a task grep found. Telling the agent to call `overview` first did not raise accuracy (26 of 28 with Sonnet, 27 of 28 with Opus) and used more input tokens (about 18% more with Sonnet, about 82% more with Opus). Left to choose, agents called `overview` in only 5 of 28 Sonnet sessions and 4 of 28 Opus sessions. The tool is worth keeping as a model-free entry point, but its current dump is a poor first result.

`first_seen` and `last_seen` are 1-based ordinals over kept lines in input order, not timestamps. `docs/usage.md` already says there are no timestamps and that time filters do not exist. Ranking is only `rare` or `new`; there is no level order. `host`, `level`, and `service` filters exist for `grep` and `search` (`FieldFilter`) but not for `overview`.

Should the MCP tool keep returning the full `--json` rows, or should agents get a shorter, budgeted result while people keep today's CLI table?

## Decision Drivers

* CLI text and `--json` stay byte for byte the same ([ADR 0009](0009-command-line-contract-and-json-lines.md), [ADR 0003](0003-byte-identical-determinism.md)).
* MCP tools are experimental; their result shape may change (ADR 0009, amendment 2026-12-01).
* `event_type` and match records keep `schema_version` 2; a breaking change to either would bump it for both.
* Grouping stays one parse through `EventTypeTally` / `nesso::Overview`. No model is loaded ([ADR 0005](0005-offline-local-data.md)).
* A compact result must have a deterministic byte budget, not a tokenizer-dependent token count.

## Considered Options

* Status quo: the MCP tool keeps returning `event_type` JSON Lines, default `top_k` 20.
* Add a separate summarise tool on top of overview.
* Drop `overview` from MCP and keep it as a CLI command only.
* A dual-mode overview: compact, budgeted MCP output; unchanged CLI (chosen).

## Decision Outcome

Chosen option: "A dual-mode overview: compact, budgeted MCP output; unchanged CLI", because the forced-overview arm lost on cost and accuracy, a second tool would repeat that unless its output were compact, and we have not shown that dropping the tool is safe. The CLI table is already useful for people. The two modes share the grouping code and differ only in the renderer.

* **CLI.** `nesso overview` text rows and `--json` `event_type` records stay byte-identical. Default `-k` stays 20. `FormatEventTypeRow` and `RenderEventTypeJson` do not change.
* **MCP result.** The `overview` tool returns one text block: a single JSON object, not one block per type. Keys, in order: `schema_version` (2), `record` (`overview`), `by` (`rare` or `new`), `lines`, `types`, `rows`, `omitted`, `truncated`. This is a new `record` value, so existing `event_type` and match records are unchanged. `lines` and `types` are the totals over the (possibly filtered) kept lines. `omitted` is `types` minus the number of `rows`. `truncated` is true when a row was dropped to meet the budget or a `text` value was shortened.
* **Rows.** At most `top_k` types, in the requested order, then possibly fewer after the budget. Each element's keys, in order: `rank`, `count`, `first_seen`, `last_seen`, `source`, `kind`, `line`, `text`. `first_seen` and `last_seen` remain 1-based ordinals over kept lines, as today. `text` is the first line of the type, rendered with the same privacy rules as now (`privacy` defaults true). There is no `key`; under privacy it equals `text`. Invalid UTF-8 in `source` and `text` becomes U+FFFD.
* **Defaults and budget.** MCP `top_k` defaults to 10 (still at most 1000). `max_bytes` (integer, default 8192, minimum 512, maximum 65536) caps the UTF-8 size of that one JSON object. Rows are added in rank order. If the next row would pass the cap, its `text` is shortened on a UTF-8 code-point boundary so the object fits; if it still does not fit with empty `text`, the row is left out and no later row is added. The same inputs, flags, and file bytes produce the same result bytes.
* **Ranking and filters.** `by` remains `rare` or `new` only. The tool also takes the experimental `host`, `level`, and `service` arguments of `grep` and `search`, with the same matching rules, applied in `nesso::Overview` before a line is tallied, so counts and ordinals are over the lines that pass. A filter that keeps no line is a non-error result whose one text block is the same `No matches. Filters kept 0 of N lines.` wording as `grep`. The CLI does not gain these flags in this change. There is no time-window argument and no query argument: time filters do not exist, header times are uncompared strings, and a query belongs to `grep` or `search`. Amended by [ADR 0022](0022-slim-the-mcp-tool-surface.md) (2026-12-04): the MCP `overview` no longer takes `host`, `level`, or `service`, so it never returns the `Filters kept` text; its rows drop `kind`, and a source that every row shares is named once, in a `source` key after `types`.
* **Docs.** [docs/usage.md](../usage.md) describes the compact object and that `first_seen` / `last_seen` are ordinals. The implementation may amend the experimental MCP paragraph of ADR 0009.

### Consequences

* Good, because an agent can start from a short, budgeted list of types without loading a model, and the costly full dump is no longer the default MCP result.
* Good, because people keep the same CLI table, and `--json` tools keep reading `event_type` records.
* Good, because grouping stays one code path.
* Bad, because clients that parsed MCP `event_type` JSON Lines will have to read the new object. The tools are experimental.
* Bad, because the MCP default `top_k` (10) no longer matches the CLI default (20).
* Neutral, because agents may still skip the tool unless the shorter result proves useful. That is what the confirmation run is for.

### Confirmation

Rerun the nesso-overview arm (the prompt that tells the agent to call `overview` first) on the nesso-bench hard development split, not the test split, with the same models and one repeat, after this change. Keep the compact MCP result if that arm cites a labelled line in as many tasks as the plain nesso arm and uses the same or fewer input tokens. Otherwise revise the renderer or revisit whether `overview` should stay a tool. Do not read the test split for that decision.

## Pros and Cons of the Options

### Status quo: the MCP tool keeps returning `event_type` JSON Lines, default `top_k` 20

* Good, because MCP rows stay identical to `overview --json`.
* Bad, because that is the result that already cost more tokens and found less when agents were told to start with it.

### Add a separate summarise tool on top of overview

* Good, because `overview` could stay as it is for any client that already calls it.
* Bad, because a summarise tool would group the same way; the problem is the size and shape of the first result, which is better fixed in `overview` itself.
* Bad, because it adds a fourth tool and another description for agents to read on every call.

### Drop `overview` from MCP and keep it as a CLI command only

* Good, because unforced agents rarely call it, so `search` and `grep` might be enough.
* Bad, because that has not been measured, and dropping a model-free entry point is harder to undo than shrinking its output.

### A dual-mode overview: compact, budgeted MCP output; unchanged CLI

* Good, because it attacks the token cost directly and leaves the stable CLI contract alone.
* Good, because a byte cap is deterministic.
* Bad, because the MCP result shape changes, and a later confirmation run is required before the choice is accepted.

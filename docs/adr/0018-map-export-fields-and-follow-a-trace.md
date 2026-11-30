---
status: "accepted"
date: "2026-12-01"
decision-makers: Lorenzo Caprari
---

# Map export fields onto header slots and follow a trace

## Context and Problem Statement

nesso reads OpenTelemetry, container, and journald exports, but reads none of their fields as time, host, level, or process, and indexes OpenTelemetry attributes as `key`/`value.stringValue` pairs, so `service.name` is not a usable term next to its value. A user who finds one failing line cannot ask for the rest of its trace, which may be in another service's file.

How are the fields read, and how is a trace followed without a new corpus format?

## Decision Drivers

* Output for input without OpenTelemetry fields stays byte-identical.
* One place cuts a line ([ADR 0017](0017-embed-the-log-message-without-its-header.md)); record fields fill the same slots instead of adding a second cutter.
* No corpus format bump ([ADR 0010](0010-corpus-format-v3.md)).
* Deterministic output for any thread count ([ADR 0003](0003-byte-identical-determinism.md)).

## Considered Options

* Store a trace id and time per line in a new corpus section
* Find candidate lines through the BM25 postings and re-read their sources
* A `nesso trace ID` subcommand
* A `--trace[=N]` option on `grep` and `search`

## Decision Outcome

* **Slots.** `JsonHeaderFields` gains `service`, `trace_id`, and `span_id`. Export records fill the slots from their own fields; the mapping is in `docs/usage.md`.
* **BM25.** OpenTelemetry attributes are indexed under their own names, and the ids as `trace_id` and `span_id`. The term rules, and so `lexical.terms`, are unchanged.
* **CLI.** `--trace[=N]` on `grep` and `search` follows the traces of the top N hits ([ADR 0009](0009-command-line-contract-and-json-lines.md)). It needs no id to be copied. A subcommand that takes an id can be added later.
* **Corpus.** No new stored field. `search` takes as candidates the stored lines whose postings hold the id, and parses their sources again to confirm the id and read the time. A line whose source cannot be re-read is listed as unverified, not dropped.

### Consequences

* Good, because existing corpora keep working and the format stays v3.
* Good, because the confirmed id comes from the record's field, not from a term that merely appears in a message.
* Bad, because `--trace` and `--json` on OpenTelemetry corpora parse sources a second time.
* Bad, because lines from stdin and archive members have no time in `search`, and their hits cannot be followed from.
* Bad, because OpenTelemetry lexical scores change with the new term shape; such corpora need `nesso index` again to match `grep`.

### Confirmation

Unit tests for each mapping and for the trace order; godog scenarios in `trace.feature`; the parser fuzz harness checks the slots.

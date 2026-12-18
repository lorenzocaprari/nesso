---
status: "proposed"
date: "2026-12-18"
decision-makers: Lorenzo Caprari
---

# Tell agents when to use nesso in the MCP initialize result

## Context and Problem Statement

When an agent has both the nesso MCP tools and its own file tools (Read, Grep, Glob), it often does not use nesso. The first full scorecard run ([nesso-bench #88](https://github.com/lorenzocaprari/nesso-bench/pull/88), standard set, one repeat) has a built-ins-plus-nesso arm (`nesso-builtin`) next to a nesso-only arm and a built-ins-only arm (`builtin`):

* 36 of 38 `nesso-builtin` sessions used a built-in file tool. In 22 of them the first search was a built-in `Grep`, and nesso was never tried first. In 14 more, the agent used nesso and then switched, mostly for a count, a regular expression, or a read of the lines around a hit.
* Input tokens: `nesso-builtin` 1.44M, nesso-only 0.79M, `builtin` 1.67M. The fallback takes away most of the token saving the nesso-only arm shows.

Faults found were close across the three arms (37, 37 and 35 of 38 for `nesso-builtin`, nesso-only and `builtin`), so the cost is in tokens and calls, not in accuracy.

The server tells the client nothing about when to use it. The `initialize` result has `protocolVersion`, `capabilities` and `serverInfo` only (`InitializeResult`, `src/cli/mcp_protocol.cpp`). The MCP specification allows an optional `instructions` string in that result, which clients may show to the model. [ADR 0022](0022-slim-the-mcp-tool-surface.md) keeps the tool descriptions short, and its amendment of 2026-12-04 says nothing else is added to them. This record decides where a short "when to use nesso" text goes, and how its effect is measured.

## Decision Drivers

* The command line does not change ([ADR 0009](0009-command-line-contract-and-json-lines.md), [ADR 0003](0003-byte-identical-determinism.md)).
* Every byte the client sends with each request costs tokens. Claude Code, the client the agent runs use, puts server instructions into the system prompt, so this text costs as much per request as the tool list.
* The text must be the same bytes on every start, so a session is reproducible.
* A change is kept only if the agent finds as many faults as before.
* Built-in tools are the right choice for some tasks (an exact count, a regular expression, a read of a known line range). The text should not tell the agent to avoid them for those.

## Considered Options

* Status quo: no instructions; descriptions as in ADR 0022.
* Add a short `instructions` string to the `initialize` result (chosen).
* Lengthen the tool descriptions instead, within or above the 2,700-byte budget.
* Leave it to the client: each user writes their own prompt.

## Decision Outcome

Chosen option: "Add a short `instructions` string to the `initialize` result", because it addresses the 22 sessions that never tried nesso first, it is one place to change, it does not reopen the tool descriptions that ADR 0022 sized, and a client that ignores it is no worse off than today.

* **The text.** At most **400 bytes** of UTF-8, fixed at build time, the same under every option. A draft:

  > Use grep first when looking for log lines by meaning, an error description, or an id across large logs; it ranks lines and returns few bytes. Use search to repeat questions on the same files. Use overview to see what kinds of lines a log holds. Built-in tools are better for an exact count, a regular expression, or reading lines around a known line number.

  That draft is 357 bytes.
* **Budget.** A test pins the instructions at no more than 400 bytes. The tool-list budget of ADR 0022 (2,700 bytes) does not change. Together they stay under 3,100 bytes, against 9,603 for the tool list before ADR 0022.
* **No other protocol change.** `protocolVersion`, `capabilities`, `serverInfo` and the tools are as before. A client that does not read `instructions` sees the same server.
* **Docs.** [docs/usage.md](../usage.md) and the MCP section of ADR 0009 name the field and its budget. `CHANGELOG.md` gets an entry.

### Consequences

* Good, because it targets the commonest fallback, an agent that never tries nesso, with about 90 tokens per request.
* Good, because a test fixes the size, so it does not grow unnoticed.
* Bad, because it is a cost on every request for every client that reads it, including sessions that would have used nesso anyway.
* Bad, because how much a client weighs server instructions is not in nesso's control, and it may change between client versions.
* Neutral, because it does not address the 14 sessions that switched for counts and context reads; the draft tells the agent those are fine.

### Confirmation

The record moves to accepted only after an agent run of the built-in arm on the build that adds the field, on the development split only:

* The `nesso-builtin` arm on the standard set, 3 repeats, against 3 repeats of the same arm on the build before the field. The hard set is run once more only if the standard set passes.
* It passes when: the share of sessions whose first search is a nesso tool rises from 16 of 38 to at least 28 of 38; mean input tokens of the arm fall by at least 20%; and faults found are no lower than before by more than one per repeat.
* If the share rises and tokens do not fall, the record is rejected and the field is removed: the agent is then paying twice.

## Pros and Cons of the Options

### Status quo

* Good, because it costs nothing per request.
* Bad, because most of nesso's token saving is lost whenever the agent also has built-in tools, which is the usual setup.

### Lengthen the tool descriptions

* Good, because every client shows tool descriptions; not every client shows `instructions`.
* Bad, because ADR 0022 measured that the descriptions are resent with each request and set a budget to keep them small; the guidance would need about the same bytes in three places, or a budget increase.
* Bad, because "when to use nesso instead of Grep" is about the server as a whole, not one tool.

### Leave it to the client

* Good, because nesso adds nothing.
* Bad, because the default setup, where most agents run, keeps the fallback measured above.

## More Information

The fallback figures are from the `nesso-builtin` and `builtin` arms in nesso-bench `docs/dev-scorecard/0.4.0+g866aff99ff2f.md`. The 22/14 split was counted from the session transcripts of that run (`results/dev-scorecard/0.4.0+g866aff99ff2f/agent-llm`). It is one repeat; the confirmation run above has three.

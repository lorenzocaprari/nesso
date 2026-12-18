# Architecture Decision Records

An architecture decision record (ADR) documents one significant design
choice for Nesso: the problem, the options considered, and the outcome.
Write one when the choice is hard to reverse or hard to recover from the
code, such as storage layout, ranking, the embedding pipeline, the public
command-line interface, or the build. Skip one for a bug fix, a local
refactor, or a dependency bump that leaves those choices unchanged.

Records in this directory use [MADR](https://adr.github.io/madr/) 4.0.0,
the latest MADR release (published 2024-09-17). Copy
[`template.md`](template.md) to a new file named `NNNN-kebab-title.md`:

* `NNNN` is a four-digit, zero-padded number. `0000` is the first record.
* The rest is a lowercase title with hyphens between words.
* Do not renumber a record or reuse a number.

`template.md` is the MADR 4.0.0 full template and is not a record. Remove a
section from a record only when the template marks that section optional.
The status placeholder is closed so a copy is valid YAML; the comment in
`template.md` notes how that differs from upstream.

Set `status` in the YAML front matter to one of:

* `proposed`: under discussion
* `accepted`: the current decision
* `rejected`: considered and declined
* `deprecated`: no longer followed, with no replacement
* `superseded by NNNN`: replaced by the record with that number
* `deferred`: recorded, but not to be implemented until a stated trigger

Quote a status that contains spaces. Add a row to the index when you add a
record.

## Index

| Number | Title | Status | Date |
| ------ | ----- | ------ | ---- |
| 0000 | Use MADR for architecture decisions | accepted | 2026-10-18 |
| 0001 | Exact brute-force search without an ANN index | accepted | 2026-10-07 |
| 0002 | Run embeddings on CPU only | accepted | 2026-10-11 |
| 0003 | Byte-identical determinism | accepted | 2026-10-18 |
| 0004 | Stream parse, embed, and score in fixed-size batches | accepted | 2026-10-13 |
| 0005 | Keep operation offline and data on the machine | accepted | 2026-10-11 |
| 0006 | Release x86_64 Linux; gate arm64 and Clang in CI | superseded by 0007 | 2026-10-26 |
| 0007 | Release amd64 and arm64 Linux | accepted | 2026-10-26 |
| 0008 | Build release binaries on a glibc 2.34 baseline | proposed | 2026-10-28 |
| 0009 | Keep a stable command-line contract and add JSON Lines output | proposed | 2026-10-28 |
| 0010 | Corpus format v3: one vector per distinct text and a recorded embedding policy | accepted | 2026-10-26 |
| 0011 | Hybrid dense and BM25 search with query-class routing | proposed | 2026-11-09 |
| 0014 | int8 session and thread policy | proposed | 2026-10-28 |
| 0015 | Index migration and the model header | accepted | 2026-11-23 |
| 0016 | Embed each text alone so its vector does not depend on its batch | accepted | 2026-11-23 |
| 0017 | Embed the log message without its header | accepted | 2026-11-23 |
| 0018 | Map export fields onto header slots and follow a trace | accepted | 2026-12-01 |
| 0019 | Hide variable values in output on request | proposed | 2026-12-02 |
| 0020 | Keep a local cache of embeddings and per-source corpora | accepted | 2026-12-04 |
| 0021 | Serve a compact overview through MCP and keep the CLI table | proposed | 2026-12-04 |
| 0022 | Slim the MCP tool list and return compact text rows | proposed | 2026-12-04 |
| 0023 | Retrieve by template and gate ranking changes on the weak query classes | proposed | 2026-12-05 |
| 0024 | Add an opt-in watch mode with a resident index as an accelerator | deferred | 2026-12-07 |
| 0025 | Keep a small core and add features as optional modules | proposed | 2026-12-08 |
| 0026 | Keep prepared grep input in memory for the life of an MCP session | proposed | 2026-12-08 |
| 0027 | Tell agents when to use nesso in the MCP initialize result | proposed | 2026-12-18 |

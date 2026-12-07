---
status: "proposed"
date: "2026-11-09"
decision-makers: Lorenzo Caprari
---

# Hybrid dense and BM25 search with query-class routing

## Context and Problem Statement

`grep` and `search` embed the query and rank by dot product ([ADR 0001](0001-exact-brute-force-search.md)).
Since [#185](https://github.com/lorenzocaprari/nesso/pull/185), each distinct text is embedded once, so lines that share a text share a score.
`index` writes corpus format v3 ([ADR 0010](0010-corpus-format-v3.md)): one vector per distinct text, line records, a policy block, and (since [#212](https://github.com/lorenzocaprari/nesso/pull/212)) per-line lexical postings.
The lexical term rules and Okapi BM25 scorer are on `main` ([#191](https://github.com/lorenzocaprari/nesso/pull/191)); `grep` and `search` now expose `--mode` and hybrid fusion with query-class routing.
JSON `schema_version` is 2, with `mode`, `dense`, `lexical`, and a `score` whose meaning follows the effective mode. The order is score descending, then ascending input ordinal ([ADR 0009](0009-command-line-contract-and-json-lines.md)).
A query such as `blk_-1608999687919862906` or `0a000086` is embedded as WordPiece fragments, so the line that contains it is often not ranked first.
Measured on an internal evaluation set, hybrid improved ranking quality over dense-only, and on exact-identifier queries BM25 clearly outperformed both dense and hybrid.
A later internal evaluation showed that a fixed fusion weight that helps keyword-style natural-language queries can hurt paraphrase-style ones, and that those two kinds of query cannot be told apart from the query string alone.
Numbers on a public set will be added once the public evaluation harness exists.
How should lexical scoring be added, combined, routed, and stored?

## Decision Drivers

* Exact identifiers are found first. Natural-language queries keep dense quality.
* Byte-identical results for any `--threads` value ([ADR 0003](0003-byte-identical-determinism.md)).
* Users re-index once, and the change follows the CLI contract.
* Routing uses deterministic rules only: no model, no randomness, and no locale dependence.

## Considered Options

* Dense only (today)
* BM25 only
* Reciprocal rank fusion (RRF)
* z-score weighted fusion
* z-score weighted fusion with identifier-token routing
* z-score weighted fusion with query-class routing

## Decision Outcome

Chosen option: "z-score weighted fusion with query-class routing", because fusion keeps dense quality on prose, and routing sends pure identifiers to the scorer that finds them.

* **Lexical terms.** ASCII is lowercased. Runs of `[a-z0-9]` and bytes ≥ 0x80 form terms, and camelCase boundaries split them. Each run joined by `-`, `_`, `.`, or `:` is also kept as one compound term, so `blk_-123` and `10.0.0.1` match whole. The term rules have a version.
* **BM25.** Okapi BM25 per line, not per distinct text. Identifiers can differ between lines that share one embedding, so a future dedup that masks variable tokens relies on the lexical scorer.
  * `k1 = 1.5`, `b = 0.75`, and `idf = ln(1 + (N − df + 0.5) / (df + 0.5))`.
  * The sum runs in double, over the distinct query terms in byte order.
* **Fusion.** For hybrid scoring, `score = 0.8·z(dense) + 0.2·z(bm25)·coverage²` (amended 2026-11-20; see below).
  * `coverage` is the share of the query's distinct lexical terms that occur in the line. A query term missing from the corpus still counts in the divisor. It is computed from integer counts, so it does not depend on term order.
  * `z` uses the mean and population standard deviation over all candidate lines, and a zero deviation gives 0.
  * The sums are taken in double, in fixed blocks of 4096 lines in ordinal order, so they never depend on the thread count.
  * Those weights are fixed constants. Forced `--mode hybrid` always uses them.
* **Query classes.** In the default mode `auto`, the query is classified with deterministic ASCII rules, then scored by class.
  * If the whole query is wrapped in one pair of ASCII `"…"`, that pair is stripped once. The remainder is split on ASCII whitespace (`0x09`, `0x0A`, `0x0D`, `0x20`), empty tokens are dropped, and each token may strip one surrounding `"…"` pair.
  * An **identifier token** is a token that fully matches one of these patterns: a UUID (8-4-4-4-12 hex); `(0x)?[0-9a-fA-F]{8,}` containing a digit; `[0-9]{4,}`; `[A-Za-z]{2,10}[-_]-?[A-Za-z]?[0-9]{3,}` (for example `blk_-123`, `ERR-5001`); `[A-Za-z]{2,16}(_[A-Za-z0-9]+){2,}` with at least one all-digit segment of four or more digits (for example `attempt_1445144423722_0020_m_000002_1`, `container_1445144423722_0020_01_000002`); a dotted-quad IPv4 with an optional port, or an IPv6 address checked by a parser; an absolute path of two or more segments.
  * **identifier:** exactly one token, and it is an identifier token → lexical mode.
  * **mixed:** two or more tokens, and at least one is an identifier token → hybrid with the fusion weights above.
  * **natural language:** every other non-empty query → hybrid with the same fusion weights.
  * Examples: `blk_-1608999687919862906` and `"0a000086"` are identifier; `timeout` and `auth failure` are natural language; `connection failed with ERR-5001` and `error "ERR-5001" today` are mixed.
* **Lexical mode.** Lines containing the query as an exact, case-sensitive substring rank first, ordered by BM25. Other BM25 hits follow. With no lexical hit, nesso falls back to hybrid and says so on stderr.
* **Modes.** `--mode auto|hybrid|dense|lexical` on `grep` and `search`. `dense` reproduces today's ranking. Class routing applies only under `auto`.
* **Ties.** Score descending, then ascending line ordinal, in every mode.
* **JSON.**
  * Rows gain `mode` (the effective mode after routing), plus `dense` and `lexical`: the raw dense dot product and the BM25 score, `null` when not computed.
  * `score` becomes the score of the effective mode. That changes its meaning, which ADR 0009 counts as breaking, so `schema_version` becomes 2 in the same minor release.
  * Text keeps its `{:.4f}` line shape and prints that score.
* **Storage.** Per-line postings live in the corpus v3 lexical section (delta plus varint). New writers always emit that section and record `lexical.terms` and `bm25` in the policy block ([#212](https://github.com/lorenzocaprari/nesso/pull/212)). `MappedCorpus::lexicalStatus()` records `missing` when the lexical section is empty, and `version_mismatch` when `lexical.terms` or `bm25` in the policy block does not match this build. `dense` ignores that status; `auto`, `hybrid`, and `lexical` exit 2 with `Error: corpus has no lexical postings; re-run `nesso index`` or `Error: corpus lexical terms are version …; re-run `nesso index`` when the map is not ready.
* **Classifier details.**
  * IPv6 identifiers use the hand-rolled parser in `query_class.cpp`, not a library call.
  * Absolute Unix paths use deterministic segment rules (two or more path segments).
  * Lexical fallback triggers when no line has BM25 > 0; stderr prints `Warning: no lexical match for the query; using hybrid`.
  * Lexical errors use `Error:` prefixes on stderr, including the missing-postings and terms-version strings above.
  * `--json` always emits `schema_version` 2 with `mode`, `dense`, and `lexical` after `occurrences`.
  * The lexical JSON field is BM25 computed in double, cast to `float` once for storage and printing.
  * Hybrid z-scores use the mean and population standard deviation over rankable lines only (lines with a distinct vector).
  * Scores are computed in double and stored and printed as `float`.

### Consequences

* Good, because identifiers rank first without the user choosing a mode, and `--mode dense` keeps today's behaviour.
* Bad, because `grep` keeps every line's terms and scores in memory, and corpora grow by the postings.
* Bad, because the default ranking and the JSON `score` meaning change once (a minor release with `schema_version` 2).
* Bad, because natural-language keyword and paraphrase queries share one class and one fusion weight; paraphrase-specific weighting is deferred until a search-time signal is validated on a larger internal evaluation.

### Confirmation

* Unit tests cover the term rules, BM25 against hand-computed values, z-score edge cases, every identifier pattern, and every query class, both matches and near-misses.
* `scripts/check-determinism` compares `grep` and `search` stdout for the nesso flags `--mode auto` and `--mode lexical` across thread counts. The script's own `--mode` stays `full` or `pr`.
* BDD covers each mode, each query class, an identifier ranked first, and the fallback message.
* The C2c paraphrase check keeps validating the 0.8/0.2 hybrid weights.

## Pros and Cons of the Options

* Dense only: good, unchanged; bad, identifiers rank poorly.
* BM25 only: good, exact identifiers; bad, paraphrases fail.
* RRF: good, no score scaling; bad, it ignores score gaps between ranks.
* z-score fusion: good, the best single blend; bad, identifiers are still diluted by dense scores.
* z-score fusion with identifier-token routing: good, pure identifiers go to lexical; bad, a single fusion weight still covers every other query.
* z-score fusion with query-class routing: good, mixed queries stay hybrid while pure identifiers stay lexical; bad, keyword and paraphrase natural-language queries still share one weight until a search-time signal exists.

## More Information

Amended 2026-11-09: routing classifies the query as identifier, mixed, or natural language. Pure identifiers still go to lexical mode. Mixed and natural-language queries, and forced `--mode hybrid`, keep `0.8·z(dense) + 0.2·z(bm25)`. Storage facts were refreshed for corpus v3 postings on `main`.

Amended 2026-11-20: for natural-language queries, the lexical term is scaled by the line's query-term coverage squared, `0.8·z(dense) + 0.2·z(bm25)·coverage²`. A query with an identifier token (mixed, or an identifier under forced `--mode hybrid`) keeps coverage 1 on every line, which is the earlier `0.8·z(dense) + 0.2·z(bm25)`. Weights, routing, and the z-score sums are unchanged.

Why: BM25 is zero on almost every line, so its standard deviation is tiny. A line that matches one uncommon word of a long natural-language query gets a very large `z(bm25)`, and even at weight 0.2 it outranks every dense match. In the needle benchmark ([nesso-bench `docs/eval.md`](https://github.com/lorenzocaprari/nesso-bench/blob/main/docs/eval.md#needle-benchmark), Loghub 2.0 windows labelled by the system administrators), `auto` scored MRR 0.000 on Thunderbird symptom queries where `dense` scored 0.400. The top hit for "hardware raised an unexpected interrupt that cannot be masked" was a line with dense 0.25 that contains "unexpected". Coverage is the search-time signal this ADR deferred: it separates "the line matches the query" from "the line shares one word with it", without classifying the query string.

Measured on `auto` (nesso `0.3.1+g86c7a39`, one run), MRR before → after:

| Set | Before | After |
| --- | --- | --- |
| Thunderbird 1M needles, symptom (5) | 0.000 | 0.400 |
| BGL 100k needles, symptom (17) | 0.204 | 0.296 |
| Thunderbird 1M needles, keyword (5), nDCG@10 | 0.851 | 0.967 |
| BGL 100k needles, keyword (17) | 1.000 | 1.000 |
| Loghub 2k seeds, exact ID (30) | 1.000 | 1.000 |
| Loghub 2k seeds, paraphrase (30) | 0.833 | 0.850 |
| Loghub 2k seeds, cause (30) | 0.683 | 0.683 |

Alternatives tried on the same sets and rejected: capping `z(bm25)` at 3 (symptom up, but Thunderbird keyword MRR fell to 0.452 and 2k exact ID to 0.944), capping both z-scores at 3 (worse everywhere), min-max scaling instead of z-scores (Thunderbird keyword MRR 0.644), linear coverage (symptom 0.267 on Thunderbird), and a 0.5 coverage gate (close to `coverage²`, but a hard threshold). The query sets are small, so these numbers show direction rather than precision.

Amended 2026-11-23: `grep` under `auto` does not load the model or embed the corpus when the query is an identifier and at least one line has BM25 above 0. Ranking, the text line, and `--json` (`dense` null) are the lexical result. With no BM25 hit, `grep` loads the model, embeds, and falls back to hybrid as before. Forced modes, mixed queries, natural-language queries, and `search` still embed. That skipped run has no provisional dense view and no embed progress, and `--json --provisional` writes only the final records.

Why mixed queries are excluded: applying coverage to them as well cut the exact line's MRR from 0.961 to 0.762 on 60 probe queries built from the 2k exact-ID seeds (the identifier plus `error`, or plus the first words of its line). For `error 0x0b85eee0` the line holding the identifier fell from rank 1 to 85, because the identifier alone is half the query. With the rule above, every probe that contains an identifier token ranks as before. The known cost: a query whose rare word is not an identifier by these rules is natural language. In the probe, `error vivozap` (a user name) fell from rank 1 to 27, because `error` is not in that line. The bare word `vivozap` still covers its line fully.

Amended 2026-11-21: an underscore-segmented identifier is a fourth code shape: 2 to 16 ASCII letters, then two or more `_` segments of ASCII letters and digits, one of them all digits and four or more long. Hadoop and YARN write task attempts, containers, JVMs, jobs, and applications this way (`attempt_1445144423722_0020_m_000002_1`). The `[A-Za-z]{2,10}[-_]…[0-9]{3,}` pattern allows one number after the separator, so these ids were natural language and went to hybrid.

Why: on the dev queries of [nesso-bench](https://github.com/lorenzocaprari/nesso-bench)'s Hadoop 2k set (`eval-retrieval --dataset hadoop-2k --split dev`, nesso `0.3.1+g629beec`, int8), `auto` scored exact-ID MRR 0.500, identical to `hybrid`, where `lexical` scored 1.000. The test split was not read. On the dev queries of every nesso-bench dataset, the new shape reclassifies exactly the 8 Hadoop exact-ID queries and no other query. Hyphen-joined forms and snake_case words without a four-digit segment (`user_name_list`, `foo_bar_2`) stay natural language.

Amended 2026-12-05: `search` under `auto` does not load the model, hash it, or embed the query when the query is an identifier and at least one allowed line has BM25 above 0. Forced `--mode lexical` does the same when a line has a BM25 hit. Ranking, the text line, and `--json` (`dense` is null, `score` is the BM25 score) stay the lexical result, including with `--group`. With no BM25 hit, `search` loads the model, embeds the query, and falls back to hybrid as before. Hybrid, dense, mixed, and natural-language queries still embed. `grep` is unchanged: only identifier `auto` skips the model, and forced `--mode lexical` still embeds.

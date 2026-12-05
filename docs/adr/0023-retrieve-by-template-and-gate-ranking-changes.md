---
status: "proposed"
date: "2026-12-05"
decision-makers: Lorenzo Caprari
---

# Retrieve by template and gate ranking changes on the weak query classes

## Context and Problem Statement

`auto` search ranks lines with `0.8·z(dense) + 0.2·z(bm25)·coverage²` and sends a single identifier to BM25 ([ADR 0011](0011-hybrid-search-and-identifier-routing.md)). A line's vector is the embedding of the first line of its masked dedup key, so every line of a key has the same dense score ([ADR 0010](0010-corpus-format-v3.md), [ADR 0017](0017-embed-the-log-message-without-its-header.md)). The key is `MaskTemplate` (`template-v2`): a rule-based mask of numbers, hex runs, UUIDs, addresses, paths, and timestamps. It is not a learned parse tree such as Drain, and nothing in this repository builds one. `--group` already prints one row per key and applies `-k` to keys ([docs/usage.md](../usage.md)).

nesso already ranks ahead of the keyword-index competitor XERJ in retrieval quality. What is left is how low the absolute numbers are on two kinds of query, and how the result is read.

**What was measured.** All numbers are on the dev split of [nesso-bench](https://github.com/lorenzocaprari/nesso-bench) (`scripts/eval-retrieval --split dev`; the test split was not run): 388 Loghub 2k queries, 38 OpenTelemetry demo queries, and the 34 needle queries on the 100,000-line BGL window. nesso is `main` at `c3de88b`, MiniLM-L6 int8, `auto` mode, built locally with one experiment-only option that selects other embedding models (the default path is unchanged), on an 8-vCPU Xeon shared with other jobs. XERJ is v1.0.0-rc.104 through the same harness. MRR is over the top 10 lines (the top 100 for needles), as `eval-retrieval` computes it.

| Dev queries | nesso MRR | XERJ MRR (lexical) | XERJ MRR (neural) |
| --- | ---: | ---: | ---: |
| Loghub 2k, all (388) | 0.775 | 0.630 | 0.486 |
| Loghub 2k, exact ID (132) | 0.989 | 0.962 | 0.149 |
| Loghub 2k, paraphrase (128) | 0.813 | 0.663 | 0.809 |
| Loghub 2k, cause (128) | 0.516 | 0.255 | 0.510 |
| OpenTelemetry demo, all (38) | 0.387 | 0.220 | not measured |
| OpenTelemetry demo, paraphrase / cause (13 / 13) | 0.308 / 0.256 | 0.077 / 0.106 | not measured |
| Needles, all (34) | 0.596 | 0.509 | 0.265 (committed reference) |
| Needles, reworded symptom (17) | 0.192 | 0.018 | not measured |

Two classes are weak in absolute terms: **cause** queries ("why did X stop") at about 0.5 on the 2k sets and 0.26 on the OpenTelemetry demo, and **reworded symptoms** at 0.19 on the needles and 0.31 on OpenTelemetry paraphrases. They are also where agents fail. In the hard development runs of nesso-bench (28 tasks, 3 repeats, MCP tools), 12 of the 13 missed sessions were retrieval misses. In a separate check on two Loghub windows that no nesso-bench set uses (9 hand-written questions, MCP `search` and `grep`, `top_k` 5, 10, and 50), the questions as written returned no relevant line in the top 50 for any of the 9. In the 27 sessions where the agent had only the nesso tools, its first call (a median of 9 words) hit in 24, and its later calls hit in 31 of 37 when they were shorter than 8 words but in 9 of 19 when they were 8 words or longer. These are small samples.

XERJ leads elsewhere: a warm query takes 1.3 ms against 0.39 s for a nesso process that loads the model, and its index of the 100,000-line window is 6.1 MB against 18.8 MB. Those gaps are not retrieval quality and this ADR does not address them.

Three facts about where the quality goes:

* **Duplicates fill the result.** On the queries that take the hybrid path, 72% (2k) to 89% (OpenTelemetry demo) of the top 10 rows are lines of a template that an earlier row already showed (dense score equal to an earlier row's, which is how a key shows up in the data). In the 9-question MCP check, 8 of 10 rows at `top_k` 10 and 44.6 of 50 at `top_k` 50 repeated an earlier row's text.
* **The gold line is usually in the corpus's top templates, not its top lines.** For the 171 weak-class queries (2k cause, OpenTelemetry cause and paraphrase, needle symptom) the relevant line is in the top 100 *lines* for 67% of queries and a line of the relevant template is in the top 100 *templates* for 99%.
* **Fusion weights are not the bottleneck.** See option (a).

How should retrieval improve on cause and reworded-symptom queries so that nesso stays ahead of XERJ on every class, offline and on CPU, with byte-identical output?

## Decision Drivers

* Keep every measured lead over XERJ, on every class.
* Raise the weak classes in the unit a person or an agent reads, and prove it with a bar fixed in advance, on the dev split only.
* Byte-identical output for any `--threads` value ([ADR 0003](0003-byte-identical-determinism.md)); CPU only ([ADR 0002](0002-cpu-only-inference.md)); offline ([ADR 0005](0005-offline-local-data.md)). Any model is a local file, and nothing at query time is random.
* The command-line contract holds: default text and `--json` output do not change in a minor release ([ADR 0009](0009-command-line-contract-and-json-lines.md)). The MCP tools are experimental.
* Identifier queries keep ranking first ([ADR 0011](0011-hybrid-search-and-identifier-routing.md)); latency, memory, and index size do not grow without a stated reason.
* Do not fit the 38 and 34 query sets: a change must hold on queries it was not chosen on.

## Considered Options

* (a) Tune the hybrid fusion weights, coverage power, normalisation, or routing thresholds.
* (b) Treat the template (the dedup key) as the unit of scoring and output.
* (c) Rewrite or expand the query locally, with no language model: pseudo-relevance feedback, or a fixed synonym and error-term lexicon.
* (d) Rerank the best candidates with a cross-encoder on CPU.
* (e) Change the embedding model: MiniLM-L12 int8 as an option.
* (f) Do nothing.

## Decision Outcome

Chosen option: "(b) Treat the template as the unit, in measurement and in what is shown", with options (a), (c), (d), and (e) held back behind the acceptance bars in [Confirmation](#confirmation). Option (f) is rejected and none of the held-back options is adopted now, because the measurements below show no significant, general gain from any of them.

* **Measure by template.** `scripts/eval-retrieval` in nesso-bench reports MRR, recall@10, and found@100 over distinct dedup keys next to the line metrics, which stay as they are so the existing gate and history keep working. A key is relevant when any of its lines is. XERJ, and every other engine, are collapsed by the same key from a ranking of depth 100 or more, so the comparison uses one unit.
* **Show by template where a reader is an agent.** MCP `grep` and `search` default `group` to true. The text block already carries ` x<N>` ([ADR 0022](0022-slim-the-mcp-tool-surface.md)); `top_k` then counts templates. `group: false` is the old behaviour. The CLI default does not change: `--group` stays opt-in, `docs/usage.md` names it as the way to read symptom and cause queries, and nothing else about `grep` or `search` output changes. This changes the experimental MCP result and needs an amendment to ADR 0022 and ADR 0009 when it ships.
* **Rank as today.** No change to the 0.8/0.2 weights, coverage², the z-scores, or the identifier routing. A group's score stays the score of its best member ([docs/usage.md](../usage.md)).
* **Held back.** The query lexicon (c), the reranker (d), per-class weights (a), and MiniLM-L12 (e) are each re-tested against the bars on a larger dev set before any is proposed for `main`. Query expansion by pseudo-relevance feedback is rejected: it lowered MRR on the 2k sets with a 95% interval below zero.

### Consequences

* Good, because the unit matches how the result is read: on the weak classes mean recall@10 over the weak-class queries is 0.78 over templates against 0.51 over lines (pooled, 171 queries), and the relevant template is in the top 100 templates for 99% of them against 67% for the relevant line in the top 100 lines.
* Good, because it needs no new model, no re-index, no format change, and no new dependency; `--group` and `-k` over groups are already implemented and deterministic.
* Good, because the comparison with XERJ gets fairer: collapsing XERJ's own top 10 lines by the same key already lifts its 2k MRR from 0.630 to at least 0.636.
* Bad, because template MRR is not line MRR: a key counts as found when any line of it is relevant, so for labels on specific lines (the needles) it credits showing the right event, not the right line. Both are reported and the bars use both.
* Bad, because grouped MCP rows hide how many lines a template spans unless the agent reads ` x<N>`, and a representative line is the first line of the key, which may not be the line the agent wants. The agent can pass `group: false` or search again with the identifier.
* Bad, because it does not move ranking quality inside the top templates. On the 2k cause queries the first relevant template is at rank 1 about half the time; only a better ranking signal changes that, and none of the cheap candidates provided one.
* Neutral, because the gains in (c) and (d) that did appear are inside the noise of the dev sets. A larger dev set is part of the plan.

### Confirmation

The plan below runs on dev queries only. The test split, the held-out systems, and the multi-line set are not used for choosing anything.

**Step 0, harness (nesso-bench).** Add template-level metrics and a flag that writes each query's raw dense and BM25 score for every line, so a fusion or expansion change can be re-scored offline. Collapse XERJ at depth 100 or more. Add at least 150 new dev queries per weak class, written from the dev systems only, and freeze them with the existing split check before any candidate is run against them.

**Step 1, template unit.** After the MCP default ships, run the plain nesso arm of `scripts/eval-agent-llm` three times on the hard dev split. Keep it if the mean found is at least 23.67 of 28 (the mean of the current build's three repeats) with no repeat below 23, and the mean input tokens are at most 911,885, 5% below that build's 959,879. Otherwise revert `group` to false.

**Step 2, any ranking change (a, c, d, e).** Judge each candidate against the current numbers below. All of these must hold:

1. Weak-class gain. The mean template MRR over the four weak classes (2k cause, OpenTelemetry cause, OpenTelemetry paraphrase, needle symptom, equal weight) rises by at least **10% relative** over 0.475, to 0.523 or more, and the mean line MRR over the same four rises by at least 10% over 0.318, to 0.350 or more.
2. Significance. The pooled paired difference in template MRR over the weak-class queries has a 95% bootstrap interval (10,000 resamples, seed 7, as `eval-retrieval-compare` and the model comparison use) with a lower bound above 0 on the enlarged dev set. A selection made with held-out datasets must reproduce the gain on the datasets it was not chosen on (leave-one-dataset-out), not only on the pooled set.
3. No harm. MRR on exact-ID (2k 0.989, OpenTelemetry 0.614) and needle keyword (1.000) queries stays within 0.5% relative; each suite's overall MRR (0.775, 0.387, 0.596) does not fall by more than 1% relative; recall@10 does not fall by more than 1% relative in any suite.
4. Ahead of XERJ. nesso MRR stays at or above XERJ's best arm on every class, at both units.
5. Cost. Search p50 on the 100,000-line needle index is at most 1.25× its current 0.39 s (0.49 s); index size at most 1.1× the current 18.8 MB; peak search RSS at most 1.25× the current 176 MB; embedding throughput at 8 threads at least 0.75× the current 602 lines/s (so MiniLM-L12 at 457 lines/s passes, 0.76×, and its single-thread 141 lines/s against 282 is reported).
6. Determinism and scope. `scripts/check-determinism` extended to the candidate gives byte-identical stdout for `--threads` 1, 4, and 8 and across repeated runs; the candidate reads only local files, runs on CPU, and carries a version in the corpus policy block or the query path so a stale corpus is detected ([ADR 0015](0015-index-migration-and-the-model-header.md)).

A candidate that clears 1 and 2 but not 5 may be proposed as an opt-in flag with its cost stated. A lexicon (c) is frozen, with its source and every entry, before it is run on the new queries.

## Pros and Cons of the Options

All numbers are measured unless marked *estimated*. Deltas are MRR on dev, paired bootstrap 95% interval in brackets, as described under More Information.

### (a) Tune hybrid fusion weights, coverage power, normalisation, or routing

Re-scoring every line's raw dense and BM25 score offline (81 variants: lexical weight 0.0 to 0.7, coverage power 0 to 4, capped z-scores, min-max scaling, reciprocal rank fusion with k of 5, 20, and 60) reproduced the current build's MRR to four digits (0.7749, 0.3868, 0.5960) before any change.

* Good, because it costs nothing at run time and no re-index.
* Bad, because no setting is a general gain. The best global settings move the 2k overall MRR by +0.003 [−0.007, +0.013] (lexical weight 0.15, power 1) to +0.016 [+0.002, +0.030] (weight 0.5, power 2), and the second one lowers the OpenTelemetry set by 0.026 [−0.079, 0.000]. Choosing the best setting on eight of the nine 2k datasets and scoring it on the ninth, in turn, gave a pooled MRR of 0.7744 against 0.7749 for the current weights.
* Bad, because the best possible weight does not exist as a single number. If each query could use the weight, among 24 grid points, that suited its own gold line (an unreachable upper bound), the 2k cause MRR would be 0.668 against 0.516. A global weight stays within about 0.02 of the current value.
* Bad, because for about one in five 2k cause queries (20%) the relevant line is outside the top 100 lines of the dense, the BM25, and the fused ranking alike; fusion cannot fix a query whose signal is absent.
* Neutral on routing: of the 132 2k exact-ID queries, 111 route to lexical and 0.989 overall MRR is within 0.011 of forced lexical (1.000), which is at most +0.004 on the 2k set overall.
* Cost: a constant change and an amendment to ADR 0011. Small.

### (b) Template-aware retrieval

* Good, because it is a large, measured effect on what is shown: at the template unit the weak-class MRR is 0.554 against 0.448 pooled (171 queries), recall@10 is 0.782 against 0.514, and the relevant template is within the top 100 templates for 98.8% of queries against 67.3% for the relevant line within the top 100 lines. The per-class template MRR is 0.599 against 0.516 (2k cause), 0.476 against 0.256 (OpenTelemetry cause), 0.556 against 0.308 (OpenTelemetry paraphrase), and 0.270 against 0.192 (needle symptom).
* Good, because it stays ahead of XERJ: at the template unit nesso scores 0.813 (2k), 0.551 (OpenTelemetry), and 0.635 (needles) against at least 0.636, 0.231, and 0.522 for XERJ's lexical arm, which are lower bounds from its top 10 lines.
* Good, because computing the z-scores over distinct templates instead of over lines (each template counted once) changed nothing worth keeping (2k cause 0.595 against 0.599), so scoring does not need to change.
* Bad, because the unit change is a way of reading the ranking, not a better ranking, and it is only as meaningful as the claim that "one template found" is what the reader wants.
* Bad, because dedup keys are masks, not parsed events: two events can share a key, and a rule change moves them (`template-v2`). A learned tree such as Drain would need a corpus format change ([ADR 0010](0010-corpus-format-v3.md)) and a version of its own; it is not proposed.
* Cost: nesso-bench changes, a changed MCP default, and documentation; no format or model change. `--group` is the existing code path.

### (c) Local query rewriting or expansion

Two expansions, run through `nesso search` on the same corpora: pseudo-relevance feedback (add up to 3 terms from the top 3 distinct templates, weighted by term frequency and inverse document frequency over the log, skipping terms with digits or joiners and stop words) on 313 natural-language dev queries; and a fixed lexicon of 40 query words, each adding up to 3 related error terms (`failed` adds `error`, `refused` adds `denied rejected`), which changed 116 of the same 313 queries. Both were scored as a longer query end to end, and with the expansion on the BM25 side only.

* Good, because both are deterministic, offline, and cost one extra search at most for PRF and nothing for the lexicon.
* Bad, because PRF lowers MRR: 2k overall −0.032 [−0.051, −0.015], 2k paraphrase −0.064 [−0.106, −0.028], and gains only on needle symptoms (+0.055 [−0.004, +0.164]). Expanding the BM25 side only is neutral (2k overall −0.005 [−0.018, +0.007]).
* Bad, because the lexicon, as a longer query, is mixed: 2k cause −0.026 [−0.075, +0.021], OpenTelemetry +0.053 [0.000, +0.132], needle symptom +0.047 [−0.018, +0.163]. On the BM25 side only it is +0.004 [−0.007, +0.014] on 2k, +0.026 [0.000, +0.079] on OpenTelemetry, and +0.054 [0.000, +0.160] on needle symptoms. No interval excludes zero except the PRF losses, and the lexicon was written from general operations vocabulary by someone who had seen the dev queries, so it can fit their style.
* Bad, because it adds a table with a maintenance cost and a bias toward the vocabulary of the logs it was written for.
* Cost: low. A query-path version in the policy block would be required. Not adopted; the BM25-side lexicon is the one candidate worth the larger dev set.

### (d) Cross-encoder reranker

An off-the-shelf int8 MiniLM-L6 cross-encoder trained on web passages (22.7M parameters, a 23 MB file) rescored the top 30 and the top 60 templates of each non-routed dev query.

* Good, because a blend (0.3·z(cross-encoder) + 0.7·z(fused score)) raised template MRR a little: 2k cause +0.031 [−0.003, +0.067], needle symptom +0.029 [−0.002, +0.089], OpenTelemetry cause +0.022 [−0.115, +0.189].
* Bad, because the cross-encoder alone is no better than the current ranking (2k cause −0.013 [−0.077, +0.052], needle symptom −0.042 [−0.111, +0.007]), and no blend excludes zero.
* Bad, because of cost: 10.4 ms per candidate on one thread (0.29 s per query at 30 templates, close to the whole current 0.39 s) and 3.0 ms per candidate on four threads on a loaded box (0.14 s at 60). A second model file, a second ONNX session, and a new identity to record. Peak memory was not measured.
* Bad, because the top 30 templates hold the relevant one for only 92% of 2k cause queries (95% at 60), which caps what a rerank can do.
* Cost: high; not adopted. A domain-trained model would change the result, and none is proposed here.

### (e) MiniLM-L12 int8 as an option

From the model comparison on the same dev sets (paired bootstrap of the MRR difference against MiniLM-L6 int8): 2k +0.000 [−0.026, +0.027], OpenTelemetry +0.004 [0.000, +0.013], needles +0.057 [+0.001, +0.138] on 34 queries, with a symptom MRR of 0.306 against 0.192.

* Good, because it is a drop-in model (same vocabulary, mean pooling, no prefix; it ran through `--model-dir` on the default code path), deterministic in all runs, and the only candidate with an interval whose lower bound is above zero.
* Bad, because the gain is borderline and is one small set: 34 queries, a lower bound of 0.001, none on the 2k or OpenTelemetry sets.
* Bad, because it costs: 34 MB against 23 MB; 8-thread embedding 457 against 602 lines/s (−24%) and one-thread 141 against 282 (−50%); search p50 0.55 against 0.39 s; peak RSS 223 against 176 MB for a search. A corpus built with it is not comparable with one built with L6 ([ADR 0015](0015-index-migration-and-the-model-header.md)).
* Cost: medium. Not adopted as a default; it stays an option for the larger dev set. No other model in the comparison (fp32 L6 and L12, and four other small models) beat int8 L6 on the 2k set with an interval that excludes zero.

### (f) Do nothing

* Good, because nesso is already ahead of XERJ on every retrieval class and unit measured.
* Bad, because the weak classes stay at 0.19 to 0.52 and agents still miss on them, and the dev sets cannot tell a change from noise until they grow.

## More Information

**How the numbers were produced.** A thin wrapper ran `scripts/eval-retrieval --split dev` unchanged (so MRR, recall, and nDCG are the harness's own) and, for `--mode hybrid` with `-k` above the corpus size, saved each query's raw `dense`, `lexical`, and fused `score` for every line. Fusion variants were computed from those arrays in double precision. The coverage factor was recovered from the printed fused score, because the OpenTelemetry OTLP corpus indexes terms beyond the printed field. The wrapper reproduced the harness's `auto` MRR for 2k (0.7749), OpenTelemetry (0.3868), and needles (0.5960) before any variant ran. Queries that `auto` sends to lexical (121 of 460) kept their lexical ranking in every variant. Expansions and the lexicon were run as longer queries through the same binary and corpora. A template is a group of lines with an equal dense score, which is how the dedup key appears in the data. The cross-encoder is `ms-marco-MiniLM-L-6-v2` int8 run offline. The scripts are not in the repository; Step 0 puts the score dump into nesso-bench so the results can be reproduced.

**Estimated, not measured.** The per-query upper bound in (a) is an optimistic bound. XERJ's template-level MRR is a lower bound, because only its top 10 lines were kept. The cost of a rerank beyond the per-pair times above, and the memory of a cross-encoder session, are not measured. The power to detect a gain is limited: the pooled weak-class set has 171 queries (128 of them 2k cause) with a standard deviation of 0.42 in template MRR, so the 95% interval of one mean over it is about ±0.06, which is why Step 0 asks for more queries. The OpenTelemetry and needle classes have 13 to 17 queries each.

**What this ADR does not decide.** Warm-query latency, index size, and a resident process; the search-path bug that prints a stale source's text; and any change to the corpus format.

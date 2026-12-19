// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <nesso/field_filter.hpp>
#include <nesso/nesso.hpp>

#include <nesso/trace.hpp>
#include <nesso/trace_follow.hpp>
#include <nesso_detail.hpp>

#include <core/bm25.hpp>
#include <core/corpus_index.hpp>
#include <core/dedup.hpp>
#include <core/distance.hpp>
#include <core/embed_order.hpp>
#include <core/embedding_cache.hpp>
#include <core/heap_bytes.hpp>
#include <core/lexical_terms.hpp>
#include <core/query_class.hpp>
#include <core/score_fusion.hpp>
#include <core/top_k.hpp>
#include <embed/embed_types.hpp>
#include <embed/embedder.hpp>
#include <parser/archive_source.hpp>
#include <parser/log_chunker.hpp>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <expected>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso
{

using detail::BetterHit;
using detail::EffectiveMode;
using detail::EffectiveModeName;
using detail::EmbedDistinct;
using detail::ExpandRequestFiles;
using detail::LineCounts;
using detail::MakeError;
using detail::NoKeptLines;
using detail::ProgressReporter;
using detail::QueryTermViews;
using detail::ResolveEffectiveMode;
using detail::Scan;
using detail::ScanFiles;
using detail::StreamBatch;
using detail::TextFailure;

namespace
{
struct GrepWaiting
{
    uint64_t ordinal = 0;
    std::uint32_t distinct_id = 0;
    std::uint32_t source = 0;
    uint64_t line = 0;
    bool array_element = false;
    // False when the line is its id's first occurrence and `text` is left empty:
    // `DistinctIndex::Text` holds the same bytes.
    bool own_text = true;
    std::string text;
};
} // namespace

namespace
{
struct GrepCandidate
{
    uint64_t index = 0;
    float score = 0.0F;
    std::uint32_t distinct_id = 0;
    TextMatch match;
};
} // namespace

namespace
{
struct GrepHit
{
    uint64_t ordinal = 0;
    float score = 0.0F;
    float dense = 0.0F;
    float lexical = 0.0F;
    bool has_dense = false;
    bool has_lexical = false;
    bool substring = false;
    std::uint32_t distinct_id = 0;
    std::uint32_t source = 0;
    uint64_t line = 0;
    bool array_element = false;
    std::string text;
    uint32_t repeats = 1;
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<uint64_t> also_lines{};
};
} // namespace

namespace
{
struct GrepSourceCursor
{
    bool archive = false;
    // Lines from `-`, which the embedding cache never sees (ADR 0020).
    bool piped = false;
    std::uint32_t source_id = 0;
    std::string source;
};
} // namespace

namespace
{
struct GrepEmbedState
{
    const GrepRequest *request = nullptr;
    Scan *scanned = nullptr;
    const std::vector<float> *query_embedding = nullptr;
    const nesso::embed::Embedder *model = nullptr;
    bool need_lexical = false;
    nesso::core::DistinctIndex distinct;
    std::uint32_t distinct_count = 0;
    std::vector<float> scores;
    // Hybrid and lexical keep every line. Dense keeps a line only while its id
    // has occurred at most `top_k` times (once with --group, every copy when
    // collapsing identical text): a later line ties an earlier one on score
    // and loses on ordinal.
    std::vector<GrepWaiting> all_lines;
    std::vector<GrepWaiting> dense_lines;
    // Per window of `batch` distinct ids: its promise, its input lines, and,
    // with an observer, the kept lines (indexes into `Kept()`) whose id it holds.
    std::vector<nesso::core::WindowPromise> promise;
    std::vector<size_t> window_lines;
    std::vector<std::vector<size_t>> window_kept;
    std::string stripped_query;
    nesso::core::PromiseTerms query_terms;
    // Each kept line's BM25 terms, tokenized once in the read pass for both
    // the window promise and the index.
    nesso::core::LexicalTermScratch line_terms;
    // With `need_lexical`, one line per `all_lines` entry, in the same order.
    nesso::core::Bm25Index bm25;
    std::vector<char> group_seen;
    std::vector<std::string> sources;
    std::vector<GrepCandidate> best;
    // The request's observer, if any, and the (ordinal, score bits) list last
    // reported to it, so an unchanged top-k is not reported again.
    GrepObserver *observer = nullptr;
    std::vector<std::pair<uint64_t, std::uint32_t>> reported;
    ProgressReporter *progress = nullptr;
    // Input lines whose id is embedded.
    size_t lines_done = 0;
    uint64_t ordinal = 0;
    bool several_sources = false;
    std::string first_source;
    size_t batch = 0;
    // The lines that have a trace or span id, in ordinal order. Source and text
    // are filled only when the request follows traces. `source_of` runs parallel.
    std::vector<TraceLine> traced;
    std::vector<std::uint32_t> source_of;
    // Lines the field filter left out. They get an ordinal and a trace entry,
    // and nothing else.
    size_t excluded = 0;
    // With the cache asked for: per distinct id, nonzero when a line of stdin
    // has that id. Such ids are neither looked up nor stored.
    bool track_stdin = false;
    std::vector<char> from_stdin;
    nesso::core::EmbeddingCache *cache = nullptr;
};
} // namespace

namespace
{
struct GrepBm25
{
    std::vector<double> scores;
    std::vector<double> coverage;
    EffectiveMode effective = EffectiveMode::Dense;
    bool lexical_fallback = false;
};
} // namespace

// Lines that are embedded and ranked: every kept line the filter let through.
static auto EmbedTotal(const GrepEmbedState &state) -> size_t { return state.scanned->chunks - state.excluded; }

static auto GrepFilterCounts(const GrepEmbedState &state) -> FilterCounts
{
    if (!IsActive(state.request->filter))
    {
        return {};
    }
    return {.active = true, .total = state.scanned->chunks, .kept = EmbedTotal(state), .unverified = 0};
}

// The no-match outcome when a filter is set and no line passed it. It comes
// after the empty-input check, which keeps its own error.
static auto NoLineAfterFilter(const GrepEmbedState &state) -> std::optional<Error>
{
    const FilterCounts filtered = GrepFilterCounts(state);
    if (!filtered.active || filtered.kept != 0)
    {
        return std::nullopt;
    }
    Error error =
        MakeError(ErrorKind::NoMatches, ErrorCause::None, {}, state.scanned->counts, state.scanned->bundle_skips);
    error.filter = filtered;
    return error;
}

static auto Kept(const GrepEmbedState &state) -> const std::vector<GrepWaiting> &
{
    return state.need_lexical ? state.all_lines : state.dense_lines;
}

static auto LineText(const GrepEmbedState &state, const GrepWaiting &item) -> std::string_view
{
    return item.own_text ? std::string_view{item.text} : state.distinct.Text(item.distinct_id);
}

static void Annotate(const GrepEmbedState &state, TextMatch &match, uint64_t ordinal)
{
    const auto found = std::ranges::lower_bound(state.traced, ordinal, {}, &TraceLine::ordinal);
    if (found != state.traced.end() && found->ordinal == ordinal)
    {
        match.trace_id = found->trace_id;
        match.span_id = found->span_id;
    }
}

static auto BetterGrepCandidate(const GrepCandidate &left, const GrepCandidate &right) -> bool
{
    return nesso::core::RankBefore(left.score, left.index, right.score, right.index);
}

static auto LexicalHitBefore(const GrepHit &left, const GrepHit &right) -> bool
{
    if (left.substring != right.substring)
    {
        return left.substring && !right.substring;
    }
    return BetterHit(left.score, left.ordinal, right.score, right.ordinal);
}

static auto ScoreHitBefore(const GrepHit &left, const GrepHit &right) -> bool
{
    return BetterHit(left.score, left.ordinal, right.score, right.ordinal);
}

// Keeps the running dense top-k in `best`. Hybrid and lexical rank at the end
// and keep it only for an observer.
static void ConsiderDenseGrep(GrepEmbedState &state, const GrepWaiting &item)
{
    if (state.need_lexical && state.observer == nullptr)
    {
        return;
    }
    if (state.request->group)
    {
        if (state.group_seen.size() <= item.distinct_id)
        {
            state.group_seen.resize(static_cast<std::size_t>(item.distinct_id) + 1);
        }
        if (state.group_seen[item.distinct_id] != 0)
        {
            return;
        }
        state.group_seen[item.distinct_id] = 1;
    }
    TextMatch match{.source = state.sources[item.source],
                    .line = item.line,
                    .score = state.scores[item.distinct_id],
                    .text = std::string{LineText(state, item)},
                    .array_element = item.array_element,
                    .occurrences = 1,
                    .mode = "dense",
                    .dense = std::nullopt,
                    .lexical = std::nullopt};
    state.best.push_back(GrepCandidate{
        .index = item.ordinal, .score = match.score, .distinct_id = item.distinct_id, .match = std::move(match)});
    if (state.best.size() > state.request->top_k)
    {
        std::partial_sort(state.best.begin(), state.best.begin() + static_cast<std::ptrdiff_t>(state.request->top_k),
                          state.best.end(), BetterGrepCandidate);
        state.best.resize(state.request->top_k);
    }
}

static auto EmptyGrepResults(const GrepEmbedState &state, bool group) -> TextResults;

static void ReportProvisional(GrepEmbedState &state)
{
    if (state.observer == nullptr)
    {
        return;
    }
    std::vector<GrepCandidate> ranked = state.best;
    std::ranges::sort(ranked, BetterGrepCandidate);
    std::vector<std::pair<uint64_t, std::uint32_t>> key;
    key.reserve(ranked.size());
    for (const GrepCandidate &candidate : ranked)
    {
        key.emplace_back(candidate.index, std::bit_cast<std::uint32_t>(candidate.score));
    }
    if (key == state.reported)
    {
        return;
    }
    state.reported = std::move(key);
    TextResults results = EmptyGrepResults(state, state.request->group);
    results.matches.reserve(ranked.size());
    for (GrepCandidate &candidate : ranked)
    {
        candidate.match.occurrences = state.distinct.Occurrences(candidate.distinct_id);
        candidate.match.mode = "dense";
        candidate.match.dense = candidate.score;
        Annotate(state, candidate.match, candidate.index);
        results.matches.push_back(std::move(candidate.match));
    }
    state.observer->OnProvisional(results, state.lines_done, EmbedTotal(state));
    state.progress->Redraw();
}

// `terms` are the line's BM25 terms when `TermsNeeded` held, else empty.
static void UpdatePromise(const GrepEmbedState &state, nesso::core::WindowPromise &promise, std::string_view text,
                          std::span<const std::string_view> terms)
{
    if (!promise.any_substr && !state.stripped_query.empty() && text.contains(state.stripped_query))
    {
        promise.any_substr = true;
    }
    if (promise.max_hits < state.query_terms.Size())
    {
        promise.max_hits = std::max(promise.max_hits, state.query_terms.Hits(terms));
    }
}

// Whether a line's terms are needed: for the BM25 index, or for a window
// promise that can still grow.
static auto TermsNeeded(const GrepEmbedState &state, const nesso::core::WindowPromise &promise) -> bool
{
    return state.need_lexical || promise.max_hits < state.query_terms.Size();
}

// Notes the line's trace and span ids, which a followed trace and the ids of a
// row come from. Moves them out of `chunk`.
static void NoteTraceLine(GrepEmbedState &state, const GrepSourceCursor &cursor, nesso::parser::ParsedChunk &chunk)
{
    if (chunk.json_headers.trace_id.empty() && chunk.json_headers.span_id.empty())
    {
        return;
    }
    TraceLine traced{.ordinal = state.ordinal,
                     .trace_id = std::move(chunk.json_headers.trace_id),
                     .span_id = std::move(chunk.json_headers.span_id),
                     .time = ParseTraceTime(chunk.json_headers.time),
                     .source = {},
                     .line = chunk.line_number,
                     .array_element = chunk.array_element,
                     .text = {}};
    if (state.request->trace != 0)
    {
        traced.text = chunk.text;
        state.source_of.push_back(cursor.source_id);
    }
    state.traced.push_back(std::move(traced));
}

// Collapse keeps every copy. A group keeps the first. Otherwise dense keeps
// `top_k` copies of each text, which is enough for the uncollapsed top-k.
static auto KeepDenseLine(const GrepRequest &request, std::uint32_t occurrence) -> bool
{
    if (request.group)
    {
        return occurrence == 1;
    }
    if (request.collapse)
    {
        return true;
    }
    return occurrence <= request.top_k;
}

static void IngestGrepChunk(GrepEmbedState &state, GrepSourceCursor &cursor, nesso::parser::ParsedChunk chunk)
{
    if (cursor.archive && (cursor.source.empty() || chunk.entry_start || chunk.source != cursor.source))
    {
        state.sources.push_back(chunk.source);
        cursor.source_id = static_cast<std::uint32_t>(state.sources.size() - 1);
        cursor.source = state.sources.back();
    }
    if (state.first_source.empty())
    {
        state.first_source = cursor.source;
    }
    else if (cursor.source != state.first_source)
    {
        state.several_sources = true;
    }
    // A line the filter leaves out is not embedded, deduplicated, or counted, so
    // top-k and groups hold only lines that pass. It keeps its ordinal and its
    // trace entry: the rows of a followed trace are not filtered.
    const bool passes =
        !IsActive(state.request->filter) || Matches(state.request->filter, FieldsOf(chunk.text, chunk.json_headers));
    NoteTraceLine(state, cursor, chunk);
    if (!passes)
    {
        ++state.excluded;
        ++state.ordinal;
        return;
    }
    const std::uint32_t entry_id = state.distinct.Add(chunk.text);
    if (state.track_stdin && cursor.piped)
    {
        if (state.from_stdin.size() <= entry_id)
        {
            state.from_stdin.resize(entry_id + 1, 0);
        }
        state.from_stdin[entry_id] = 1;
    }
    if (state.distinct.Pending().size() == state.batch)
    {
        state.distinct.ClearPending();
    }
    state.distinct_count = std::max(state.distinct_count, entry_id + 1);
    const size_t window = entry_id / state.batch;
    if (state.promise.size() <= window)
    {
        state.promise.resize(window + 1);
        state.window_lines.resize(window + 1);
        if (state.observer != nullptr)
        {
            state.window_kept.resize(window + 1);
        }
    }
    ++state.window_lines[window];
    std::span<const std::string_view> terms;
    if (TermsNeeded(state, state.promise[window]))
    {
        terms = nesso::core::LexicalTermsInto(nesso::parser::LexicalInput(chunk), state.line_terms);
    }
    if (state.need_lexical)
    {
        state.bm25.AddLineTerms(terms);
    }
    UpdatePromise(state, state.promise[window], chunk.text, terms);

    const std::uint32_t occurrence = state.distinct.Occurrences(entry_id);
    const bool dense_candidate = KeepDenseLine(*state.request, occurrence);
    GrepWaiting item{.ordinal = state.ordinal++,
                     .distinct_id = entry_id,
                     .source = cursor.source_id,
                     .line = chunk.line_number,
                     .array_element = chunk.array_element,
                     .own_text = true,
                     .text = {}};
    if (!state.need_lexical && !dense_candidate)
    {
        return;
    }
    if (state.need_lexical || occurrence > 1)
    {
        item.text = std::move(chunk.text);
    }
    else
    {
        item.own_text = false;
    }
    std::vector<GrepWaiting> &kept = state.need_lexical ? state.all_lines : state.dense_lines;
    if (state.observer != nullptr && dense_candidate)
    {
        state.window_kept[window].push_back(kept.size());
    }
    kept.push_back(std::move(item));
}

// Receives the read pass. Each path gets its source cursor, as the second parse
// used to.
namespace
{
class GrepIngest final : public detail::ScanSink
{
  public:
    explicit GrepIngest(GrepEmbedState &state) noexcept : state_(&state) {}

    void BeginFile(size_t /*index*/, const std::filesystem::path &path) override
    {
        cursor_ = GrepSourceCursor{
            .archive = nesso::parser::IsArchivePath(path), .piped = path == "-", .source_id = 0, .source = {}};
        if (!cursor_.archive)
        {
            state_->sources.push_back(path.string());
            cursor_.source_id = static_cast<std::uint32_t>(state_->sources.size() - 1);
            cursor_.source = state_->sources.back();
        }
    }

    void Chunk(nesso::parser::ParsedChunk chunk) override
    {
        if (!chunk.skipped)
        {
            IngestGrepChunk(*state_, cursor_, std::move(chunk));
        }
    }

  private:
    GrepEmbedState *state_;
    GrepSourceCursor cursor_;
};
} // namespace

static void CountSingletons(GrepEmbedState &state)
{
    for (std::uint32_t entry_id = 0; entry_id < state.distinct_count; ++entry_id)
    {
        if (state.distinct.Occurrences(entry_id) == 1)
        {
            ++state.promise[entry_id / state.batch].singletons;
        }
    }
}

// Embeds whole windows, most promising first. A window keeps its members and
// their order (ADR 0004), so each score is the one input order gives.
static auto EmbedGrepWindows(GrepEmbedState &state) -> std::expected<void, Error>
{
    const ScopedStage stage{"embed"};
    const LineCounts &counts = state.scanned->counts;
    CountSingletons(state);
    state.scores.assign(state.distinct_count, 0.0F);
    if (state.cache != nullptr)
    {
        state.from_stdin.resize(state.distinct_count, 0);
    }
    std::vector<std::string> texts;
    for (const size_t window : nesso::core::EmbedOrder(state.promise))
    {
        const size_t begin = window * state.batch;
        const size_t end = std::min(begin + state.batch, static_cast<size_t>(state.distinct_count));
        texts.clear();
        for (size_t entry_id = begin; entry_id < end; ++entry_id)
        {
            texts.emplace_back(state.distinct.Text(static_cast<std::uint32_t>(entry_id)));
        }
        detail::CacheUse cache{.store = state.cache, .from_stdin = {}};
        if (state.cache != nullptr)
        {
            cache.from_stdin = std::span<const char>{state.from_stdin}.subspan(begin, end - begin);
        }
        const auto embeddings = EmbedDistinct(texts, *state.model, *state.progress,
                                              {.lines_before = state.lines_done,
                                               .lines_in_flush = state.window_lines[window],
                                               .total = EmbedTotal(state)},
                                              counts, cache);
        if (!embeddings)
        {
            return std::unexpected(embeddings.error());
        }
        for (size_t offset = 0; offset < embeddings->size(); ++offset)
        {
            const auto score =
                nesso::core::math::DistanceMetrics::DotProduct<float>(*state.query_embedding, (*embeddings)[offset]);
            if (!score)
            {
                return TextFailure(ErrorKind::Search, score.error(), counts);
            }
            state.scores[begin + offset] = *score;
        }
        state.lines_done += state.window_lines[window];
        if (state.observer != nullptr)
        {
            const std::vector<GrepWaiting> &kept = Kept(state);
            for (const size_t line : state.window_kept[window])
            {
                ConsiderDenseGrep(state, kept[line]);
            }
            ReportProvisional(state);
        }
    }
    if (state.observer == nullptr && !state.need_lexical)
    {
        for (const GrepWaiting &item : state.dense_lines)
        {
            ConsiderDenseGrep(state, item);
        }
    }
    return {};
}

static auto CollapseDenseCandidates(std::vector<GrepCandidate> ranked, size_t top_k) -> std::vector<TextMatch>
{
    std::vector<TextMatch> kept;
    std::vector<std::pair<std::string, std::size_t>> seen;
    for (GrepCandidate &candidate : ranked)
    {
        const auto found = std::ranges::find(seen, candidate.match.text, &std::pair<std::string, std::size_t>::first);
        if (found == seen.end())
        {
            if (kept.size() >= top_k)
            {
                continue;
            }
            seen.emplace_back(candidate.match.text, kept.size());
            candidate.match.repeats = 1;
            kept.push_back(std::move(candidate.match));
            continue;
        }
        TextMatch &row = kept[found->second];
        if (row.repeats < std::numeric_limits<std::uint32_t>::max())
        {
            ++row.repeats;
        }
        if (row.also_lines.size() < MAX_COLLAPSED_LINES)
        {
            row.also_lines.push_back(candidate.match.line);
        }
    }
    return kept;
}

static auto DenseGrepResults(GrepEmbedState &state, TextResults results) -> TextResults
{
    if (state.request->collapse && !state.request->group)
    {
        std::vector<GrepCandidate> ranked;
        ranked.reserve(state.dense_lines.size());
        for (const GrepWaiting &item : state.dense_lines)
        {
            TextMatch match{.source = state.sources[item.source],
                            .line = item.line,
                            .score = state.scores[item.distinct_id],
                            .text = std::string{LineText(state, item)},
                            .array_element = item.array_element,
                            .occurrences = state.distinct.Occurrences(item.distinct_id),
                            .mode = "dense",
                            .dense = state.scores[item.distinct_id],
                            .lexical = std::nullopt};
            Annotate(state, match, item.ordinal);
            ranked.push_back(GrepCandidate{.index = item.ordinal,
                                           .score = match.score,
                                           .distinct_id = item.distinct_id,
                                           .match = std::move(match)});
        }
        std::ranges::sort(ranked, BetterGrepCandidate);
        results.matches = CollapseDenseCandidates(std::move(ranked), state.request->top_k);
        return results;
    }
    std::ranges::sort(state.best, BetterGrepCandidate);
    results.matches.reserve(state.best.size());
    for (GrepCandidate &candidate : state.best)
    {
        candidate.match.occurrences = state.distinct.Occurrences(candidate.distinct_id);
        candidate.match.mode = "dense";
        candidate.match.dense = candidate.score;
        Annotate(state, candidate.match, candidate.index);
        results.matches.push_back(std::move(candidate.match));
    }
    return results;
}

// Scores every line with `bm25`, which the read pass built, and decides whether a
// lexical query falls back to hybrid. Leaves the index as it is.
static auto ScoreGrepBm25(const nesso::core::Bm25Index &bm25, const nesso::core::QueryTokens &query_tokens,
                          EffectiveMode effective, nesso::core::QueryClass query_class) -> GrepBm25
{
    // "lexical" trace stage: BM25 scoring of every line.
    const ScopedStage stage{"lexical"};
    const std::vector<std::string> query_terms = nesso::core::LexicalTerms(query_tokens.stripped);
    nesso::core::Bm25Result bm25_result = bm25.ScoresAndCoverage(QueryTermViews(query_terms));
    if (!nesso::core::HybridUsesCoverage(query_class))
    {
        std::ranges::fill(bm25_result.coverage, 1.0);
    }
    std::vector<double> bm25_scores = std::move(bm25_result.scores);

    bool lexical_fallback = false;
    if (effective == EffectiveMode::Lexical)
    {
        const bool any_hit = std::ranges::any_of(bm25_scores, [](double score) -> bool { return score > 0.0; });
        if (!any_hit)
        {
            effective = EffectiveMode::Hybrid;
            lexical_fallback = true;
        }
    }
    return GrepBm25{.scores = std::move(bm25_scores),
                    .coverage = std::move(bm25_result.coverage),
                    .effective = effective,
                    .lexical_fallback = lexical_fallback};
}

// `ScoreGrepBm25`, then frees the index, so it does not add to the memory that
// ranking needs.
static auto BuildGrepBm25Scores(nesso::core::Bm25Index &index, const nesso::core::QueryTokens &query_tokens,
                                EffectiveMode effective, nesso::core::QueryClass query_class) -> GrepBm25
{
    const nesso::core::Bm25Index bm25 = std::exchange(index, nesso::core::Bm25Index{});
    return ScoreGrepBm25(bm25, query_tokens, effective, query_class);
}

static auto LexicalGrepHits(const std::vector<GrepWaiting> &all_lines, const std::vector<double> &bm25_scores,
                            const nesso::core::QueryTokens &query_tokens) -> std::vector<GrepHit>
{
    std::vector<GrepHit> hits;
    hits.reserve(all_lines.size());
    for (size_t index = 0; index < all_lines.size(); ++index)
    {
        if (!(bm25_scores[index] > 0.0))
        {
            continue;
        }
        const GrepWaiting &item = all_lines[index];
        hits.push_back({.ordinal = item.ordinal,
                        .score = static_cast<float>(bm25_scores[index]),
                        .lexical = static_cast<float>(bm25_scores[index]),
                        .has_lexical = true,
                        .substring = !query_tokens.stripped.empty() && item.text.contains(query_tokens.stripped),
                        .distinct_id = item.distinct_id,
                        .source = item.source,
                        .line = item.line,
                        .array_element = item.array_element,
                        .text = item.text});
    }
    std::ranges::sort(hits, LexicalHitBefore);
    return hits;
}

static auto HybridGrepHits(const std::vector<GrepWaiting> &all_lines, const std::vector<float> &scores,
                           const GrepBm25 &lexical) -> std::vector<GrepHit>
{
    const std::vector<double> &bm25_scores = lexical.scores;
    std::vector<double> dense_values;
    dense_values.reserve(all_lines.size());
    for (const GrepWaiting &item : all_lines)
    {
        dense_values.push_back(static_cast<double>(scores[item.distinct_id]));
    }
    const std::vector<float> fused = nesso::core::FuseHybridScores(dense_values, bm25_scores, lexical.coverage);
    std::vector<GrepHit> hits;
    hits.reserve(all_lines.size());
    for (size_t index = 0; index < all_lines.size(); ++index)
    {
        const GrepWaiting &item = all_lines[index];
        hits.push_back({.ordinal = item.ordinal,
                        .score = fused[index],
                        .dense = scores[item.distinct_id],
                        .lexical = static_cast<float>(bm25_scores[index]),
                        .has_dense = true,
                        .has_lexical = true,
                        .distinct_id = item.distinct_id,
                        .source = item.source,
                        .line = item.line,
                        .array_element = item.array_element,
                        .text = item.text});
    }
    std::ranges::sort(hits, ScoreHitBefore);
    return hits;
}

static auto GroupGrepHits(const std::vector<GrepHit> &hits, const std::vector<GrepWaiting> &all_lines,
                          std::uint32_t distinct_count, EffectiveMode effective, size_t top_k) -> std::vector<GrepHit>
{
    std::vector<char> origin_seen(distinct_count, 0);
    std::vector<GrepWaiting> origin(distinct_count);
    for (const GrepWaiting &item : all_lines)
    {
        if (origin_seen[item.distinct_id] != 0)
        {
            continue;
        }
        origin_seen[item.distinct_id] = 1;
        origin[item.distinct_id] = item;
    }
    std::vector<char> taken(distinct_count, 0);
    std::vector<GrepHit> groups;
    groups.reserve(hits.size());
    for (const GrepHit &hit : hits)
    {
        if (taken[hit.distinct_id] != 0)
        {
            continue;
        }
        taken[hit.distinct_id] = 1;
        GrepHit row = hit;
        const GrepWaiting &first = origin[hit.distinct_id];
        row.ordinal = first.ordinal;
        row.source = first.source;
        row.line = first.line;
        row.array_element = first.array_element;
        row.text = first.text;
        groups.push_back(std::move(row));
    }
    if (effective == EffectiveMode::Lexical)
    {
        std::ranges::sort(groups, LexicalHitBefore);
    }
    else
    {
        std::ranges::sort(groups, ScoreHitBefore);
    }
    if (groups.size() > top_k)
    {
        groups.resize(top_k);
    }
    return groups;
}

static auto EmptyGrepResults(const GrepEmbedState &state, bool group) -> TextResults
{
    return TextResults{.matches = {},
                       .skipped_lines = state.scanned->counts.skipped,
                       .empty_lines = state.scanned->counts.empty_lines,
                       .malformed_lines = state.scanned->counts.malformed_lines,
                       .missing_field_lines = state.scanned->counts.missing_field_lines,
                       .truncated_lines = state.scanned->counts.truncated,
                       .binary_entries = 0,
                       .json_field = state.scanned->counts.json_field,
                       .multiple_sources = state.several_sources,
                       .stale_sources = {},
                       .bundle_skips = state.scanned->bundle_skips,
                       .policy_mismatch = false,
                       .lexical_fallback = false,
                       .grouped = group,
                       .filter = GrepFilterCounts(state)};
}

static auto MaterializeGrepHits(const GrepEmbedState &state, std::span<const GrepHit> hits, EffectiveMode mode,
                                bool lexical_fallback) -> TextResults
{
    TextResults results = EmptyGrepResults(state, state.request->group);
    results.lexical_fallback = lexical_fallback;
    results.matches.reserve(hits.size());
    const std::string mode_label{EffectiveModeName(mode)};
    for (const GrepHit &hit : hits)
    {
        TextMatch match{.source = state.sources[hit.source],
                        .line = hit.line,
                        .score = hit.score,
                        .text = hit.text,
                        .array_element = hit.array_element,
                        .occurrences = state.distinct.Occurrences(hit.distinct_id),
                        .repeats = hit.repeats,
                        .also_lines = hit.also_lines,
                        .mode = mode_label,
                        .dense = std::nullopt,
                        .lexical = std::nullopt};
        if (hit.has_dense)
        {
            match.dense = hit.dense;
        }
        if (hit.has_lexical)
        {
            match.lexical = hit.lexical;
        }
        Annotate(state, match, hit.ordinal);
        results.matches.push_back(std::move(match));
    }
    return results;
}

// Follows the traces of the hits in `results`, which are in rank order.
static auto FollowGrepTraces(GrepEmbedState &state, TextResults results) -> TextResults
{
    if (state.request->trace == 0)
    {
        return results;
    }
    std::vector<TraceAnchor> anchors;
    anchors.reserve(results.matches.size());
    for (const TextMatch &match : results.matches)
    {
        anchors.push_back({.trace_id = match.trace_id});
    }
    size_t with_trace = 0;
    for (size_t index = 0; index < state.traced.size(); ++index)
    {
        TraceLine &line = state.traced[index];
        line.source = state.sources[state.source_of[index]];
        if (!line.trace_id.empty())
        {
            ++with_trace;
        }
    }
    results.trace = FollowTraces(anchors, state.traced, static_cast<size_t>(state.ordinal) - with_trace);
    return results;
}

// One row per identical message, in the order of the best copy. Later copies
// of a kept text still count after `top_k` distinct texts are filled.
static auto CollapseGrepHits(std::vector<GrepHit> hits, size_t top_k) -> std::vector<GrepHit>
{
    std::vector<GrepHit> kept;
    std::vector<std::pair<std::string, std::size_t>> seen;
    kept.reserve(std::min(top_k, hits.size()));
    seen.reserve(std::min(top_k, hits.size()));
    for (GrepHit &hit : hits)
    {
        const auto found = std::ranges::find(seen, hit.text, &std::pair<std::string, std::size_t>::first);
        if (found == seen.end())
        {
            if (kept.size() >= top_k)
            {
                continue;
            }
            seen.emplace_back(hit.text, kept.size());
            hit.repeats = 1;
            kept.push_back(std::move(hit));
            continue;
        }
        GrepHit &row = kept[found->second];
        if (row.repeats < std::numeric_limits<std::uint32_t>::max())
        {
            ++row.repeats;
        }
        if (row.also_lines.size() < MAX_COLLAPSED_LINES)
        {
            row.also_lines.push_back(hit.line);
        }
    }
    return kept;
}

static auto RankFromBm25(const GrepEmbedState &state, const nesso::core::QueryTokens &query_tokens,
                         const GrepBm25 &lexical) -> TextResults
{
    // "rank" trace stage: fuse, build and sort hits, take top_k, materialise rows.
    const ScopedStage stage{"rank"};
    std::vector<GrepHit> hits = lexical.effective == EffectiveMode::Lexical
                                    ? LexicalGrepHits(state.all_lines, lexical.scores, query_tokens)
                                    : HybridGrepHits(state.all_lines, state.scores, lexical);
    if (state.request->group)
    {
        hits = GroupGrepHits(hits, state.all_lines, state.distinct_count, lexical.effective, state.request->top_k);
    }
    else if (state.request->collapse)
    {
        hits = CollapseGrepHits(std::move(hits), state.request->top_k);
    }
    else if (hits.size() > state.request->top_k)
    {
        hits.resize(state.request->top_k);
    }
    return MaterializeGrepHits(state, hits, lexical.effective, lexical.lexical_fallback);
}

static auto RankLexicalGrep(GrepEmbedState &state, const nesso::core::QueryTokens &query_tokens,
                            EffectiveMode effective) -> TextResults
{
    const GrepBm25 lexical =
        BuildGrepBm25Scores(state.bm25, query_tokens, effective, nesso::core::ClassifyQuery(state.request->query));
    return RankFromBm25(state, query_tokens, lexical);
}

// The ranked rows once every window is embedded: dense only, or with BM25.
// `fallback_bm25` holds the scores of a lexical query that fell back to
// hybrid, whose index is already freed.
static auto FinalGrepResults(GrepEmbedState &state, const nesso::core::QueryTokens &query_tokens,
                             EffectiveMode effective, const std::optional<GrepBm25> &fallback_bm25) -> TextResults
{
    if (!state.need_lexical)
    {
        return DenseGrepResults(state, EmptyGrepResults(state, state.request->group));
    }
    if (fallback_bm25)
    {
        return RankFromBm25(state, query_tokens, *fallback_bm25);
    }
    return RankLexicalGrep(state, query_tokens, effective);
}

// Calls `GrepObserver::OnScanDone` once, from `Fire` or on scope exit, then
// draws the progress line again.
namespace
{
class ScanDoneNotice
{
  public:
    ScanDoneNotice(GrepObserver *observer, const std::optional<ProgressReporter> &progress) noexcept
        : observer_(observer), progress_(&progress)
    {
    }
    ScanDoneNotice(const ScanDoneNotice &) = delete;
    auto operator=(const ScanDoneNotice &) -> ScanDoneNotice & = delete;
    ScanDoneNotice(ScanDoneNotice &&) = delete;
    auto operator=(ScanDoneNotice &&) -> ScanDoneNotice & = delete;
    ~ScanDoneNotice() { Fire(); }

    void Fire() noexcept
    {
        GrepObserver *const observer = std::exchange(observer_, nullptr);
        if (observer == nullptr)
        {
            return;
        }
        observer->OnScanDone();
        if (progress_->has_value())
        {
            (*progress_)->Redraw();
        }
    }

  private:
    GrepObserver *observer_;
    const std::optional<ProgressReporter> *progress_;
};
} // namespace

// `input` over the expanded files. Following traces ranks one hit per trace.
static auto ExpandedGrepRequest(const GrepRequest &input, std::vector<std::filesystem::path> files) -> GrepRequest
{
    GrepRequest request = input;
    request.files = std::move(files);
    if (request.trace != 0)
    {
        request.top_k = request.trace;
    }
    return request;
}

static auto EmptyGrepInputError(const GrepRequest &request, const Scan &scanned) -> Error
{
    const ErrorCause cause = NoKeptLines(scanned.counts) ? ErrorCause::EmptyFile : ErrorCause::NothingIndexable;
    const std::filesystem::path path = request.files.size() == 1 ? request.files.front() : std::filesystem::path{};
    Error error = MakeError(ErrorKind::EmptyInput, cause, path, scanned.counts, scanned.bundle_skips);
    error.json_field_explicit = request.json_field_explicit;
    return error;
}

static auto EmbedGrepQuery(const nesso::embed::Embedder &model, std::string_view query)
    -> std::expected<std::vector<float>, embed::EmbedError>
{
    const ScopedStage stage{"query-embed"};
    return model.embed(query);
}

// `EmbedGrepWindows` with the embedding cache when the run asked for it. The
// cache opens after the model, so its fingerprint is ready, and is finished
// only after every window embedded. Nothing is read or written otherwise.
static auto EmbedGrepWindowsCached(GrepEmbedState &state, const Config &config) -> std::expected<void, Error>
{
    std::optional<nesso::core::EmbeddingCache> cache =
        detail::OpenCacheFor(config, *state.model, state.scanned->counts, stderr);
    state.cache = cache ? &*cache : nullptr;
    const auto embedded = EmbedGrepWindows(state);
    // The cache ends with this call; nothing after it may reach it.
    state.cache = nullptr;
    if (!embedded)
    {
        return std::unexpected(embedded.error());
    }
    if (cache)
    {
        cache->Finish();
    }
    return {};
}

auto Nesso::Grep(const GrepRequest &input) const -> std::expected<TextResults, Error>
{
    const TraceSession session;
    // Declared before the notice, so the notice can still redraw it on an
    // early return.
    std::optional<ProgressReporter> progress;
    ScanDoneNotice scan_done{input.observer, progress};
    auto expanded = ExpandRequestFiles(input.files);
    if (!expanded)
    {
        return std::unexpected(expanded.error());
    }
    const GrepRequest request = ExpandedGrepRequest(input, std::move(*expanded));
    const nesso::core::QueryTokens query_tokens = nesso::core::TokenizeQuery(request.query);
    const nesso::core::QueryClass query_class = nesso::core::ClassifyQuery(request.query);
    const EffectiveMode effective = ResolveEffectiveMode(request.mode, query_class);
    // Lexical ranking (an identifier query under auto, or --mode lexical) is BM25
    // unless nothing matches. Dense scores are unused on that path, so the model
    // stays unloaded until a hybrid fallback needs it.
    const bool lexical_first = effective == EffectiveMode::Lexical;
    GrepEmbedState state;
    state.request = &request;
    state.need_lexical = effective != EffectiveMode::Dense;
    state.observer = request.observer;
    state.batch = StreamBatch();
    state.stripped_query = query_tokens.stripped;
    state.query_terms = nesso::core::PromiseTerms{nesso::core::LexicalTerms(query_tokens.stripped)};
    state.sources.reserve(request.files.size());
    state.track_stdin = config_.cache;
    const auto load_model = [&] -> std::expected<void, Error>
    {
        const auto model = Embedder();
        if (!model)
        {
            return std::unexpected(model.error());
        }
        state.model = *model;
        return {};
    };
    if (!lexical_first)
    {
        if (const auto loaded = load_model(); !loaded)
        {
            return std::unexpected(loaded.error());
        }
    }

    GrepIngest ingest{state};
    auto scanned = ScanFiles(request.files, request.json_field, request.archive_limits, ingest);
    if (!scanned)
    {
        return std::unexpected(scanned.error());
    }
    if (scanned->chunks == 0)
    {
        return std::unexpected(EmptyGrepInputError(request, *scanned));
    }
    state.scanned = &*scanned;
    if (auto none = NoLineAfterFilter(state))
    {
        return std::unexpected(std::move(*none));
    }
    // The BM25 scores of a lexical query that fell back to hybrid; the
    // index is freed once scored, so the final ranking reuses them.
    std::optional<GrepBm25> fallback_bm25;
    if (lexical_first)
    {
        GrepBm25 lexical = BuildGrepBm25Scores(state.bm25, query_tokens, effective, query_class);
        if (lexical.effective == EffectiveMode::Lexical)
        {
            scan_done.Fire();
            return FollowGrepTraces(state, RankFromBm25(state, query_tokens, lexical));
        }
        fallback_bm25 = std::move(lexical);
        if (const auto loaded = load_model(); !loaded)
        {
            return std::unexpected(loaded.error());
        }
    }

    const auto query_embedding = EmbedGrepQuery(*state.model, request.query);
    if (!query_embedding)
    {
        return TextFailure(ErrorKind::QueryEmbed, query_embedding.error(), scanned->counts);
    }

    progress.emplace(request.progress);
    state.query_embedding = &*query_embedding;
    state.progress = &*progress;
    if (const auto embedded = EmbedGrepWindowsCached(state, config_); !embedded)
    {
        return std::unexpected(embedded.error());
    }
    scan_done.Fire();
    progress->Finish();

    return FollowGrepTraces(state, FinalGrepResults(state, query_tokens, effective, fallback_bm25));
}

// The prepared state: the read pass of a hybrid `grep` with no query, which
// keeps every line and builds the BM25 index, plus the vectors once embedded.
struct PreparedGrep::Impl
{
    // The source set: the expanded files, `json_field`, `archive_limits` and
    // `filter`. `trace` is set, so the read pass keeps each traced line's text
    // and source for any later call that follows traces.
    GrepRequest source;
    std::optional<Scan> scanned;
    GrepEmbedState state;
    // One vector per distinct id, built by the first call that ranks densely,
    // with the embedder `vectors_model` points at, in embedder generation
    // `vectors_generation`. The generation tells a replaced embedder from a new
    // one that happens to get the same address.
    std::vector<std::vector<float>> vectors;
    const nesso::embed::Embedder *vectors_model = nullptr;
    std::uint64_t vectors_generation = 0;
};

PreparedGrep::PreparedGrep(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
PreparedGrep::PreparedGrep(PreparedGrep &&) noexcept = default;
auto PreparedGrep::operator=(PreparedGrep &&) noexcept -> PreparedGrep & = default;
PreparedGrep::~PreparedGrep() = default;

auto PreparedGrep::Files() const noexcept -> std::span<const std::filesystem::path> { return impl_->source.files; }

static auto PathHeapBytes(const std::filesystem::path &path) noexcept -> std::size_t
{
    return nesso::core::StringHeapBytes(path.native());
}

static auto ScanHeapBytes(const Scan &scan) noexcept -> std::size_t
{
    using nesso::core::StringHeapBytes;
    using nesso::core::VectorHeapBytes;
    std::size_t bytes =
        VectorHeapBytes(scan.sources) + VectorHeapBytes(scan.bundle_skips) + VectorHeapBytes(scan.stdin_chunks);
    for (const nesso::core::SourceInfo &source : scan.sources)
    {
        bytes += StringHeapBytes(source.path) + StringHeapBytes(source.json_field) + PathHeapBytes(source.location);
    }
    for (const BundleSkipSummary &skip : scan.bundle_skips)
    {
        bytes += StringHeapBytes(skip.path);
    }
    return bytes;
}

static auto StateHeapBytes(const GrepEmbedState &state) noexcept -> std::size_t
{
    using nesso::core::StringHeapBytes;
    using nesso::core::VectorHeapBytes;
    std::size_t bytes = state.distinct.ApproxBytes() + state.bm25.ApproxBytes();
    bytes += VectorHeapBytes(state.scores) + VectorHeapBytes(state.all_lines) + VectorHeapBytes(state.dense_lines) +
             VectorHeapBytes(state.promise) + VectorHeapBytes(state.window_lines) + VectorHeapBytes(state.window_kept) +
             VectorHeapBytes(state.group_seen) + VectorHeapBytes(state.sources) + VectorHeapBytes(state.best) +
             VectorHeapBytes(state.reported) + VectorHeapBytes(state.traced) + VectorHeapBytes(state.source_of) +
             VectorHeapBytes(state.from_stdin);
    bytes += StringHeapBytes(state.stripped_query) + StringHeapBytes(state.first_source);
    for (const GrepWaiting &line : state.all_lines)
    {
        bytes += StringHeapBytes(line.text);
    }
    for (const std::vector<size_t> &kept : state.window_kept)
    {
        bytes += VectorHeapBytes(kept);
    }
    for (const std::string &source : state.sources)
    {
        bytes += StringHeapBytes(source);
    }
    for (const TraceLine &line : state.traced)
    {
        bytes += StringHeapBytes(line.trace_id) + StringHeapBytes(line.span_id) + StringHeapBytes(line.source) +
                 StringHeapBytes(line.text);
    }
    return bytes;
}

auto PreparedGrep::ApproxBytes() const noexcept -> std::size_t
{
    std::size_t bytes = sizeof(Impl) + nesso::core::VectorHeapBytes(impl_->source.files) +
                        nesso::core::VectorHeapBytes(impl_->vectors) + StateHeapBytes(impl_->state);
    for (const std::filesystem::path &file : impl_->source.files)
    {
        bytes += PathHeapBytes(file);
    }
    if (impl_->scanned)
    {
        bytes += ScanHeapBytes(*impl_->scanned);
    }
    for (const std::vector<float> &vector : impl_->vectors)
    {
        bytes += nesso::core::VectorHeapBytes(vector);
    }
    return bytes;
}

// Embeds every distinct text in the windows the streaming path uses. A vector
// depends only on its text (ADR 0016), so each is the one a fresh call computes.
static auto EmbedPreparedVectors(PreparedGrep::Impl &prepared, const nesso::embed::Embedder &model,
                                 std::uint64_t generation) -> std::expected<void, Error>
{
    const ScopedStage stage{"embed"};
    GrepEmbedState &state = prepared.state;
    ProgressReporter progress{false};
    std::vector<std::vector<float>> vectors;
    vectors.reserve(state.distinct_count);
    std::vector<std::string> texts;
    size_t lines_done = 0;
    for (size_t window = 0; window * state.batch < state.distinct_count; ++window)
    {
        const size_t begin = window * state.batch;
        const size_t end = std::min(begin + state.batch, static_cast<size_t>(state.distinct_count));
        texts.clear();
        for (size_t entry_id = begin; entry_id < end; ++entry_id)
        {
            texts.emplace_back(state.distinct.Text(static_cast<std::uint32_t>(entry_id)));
        }
        auto embeddings = EmbedDistinct(
            texts, model, progress,
            {.lines_before = lines_done, .lines_in_flush = state.window_lines[window], .total = EmbedTotal(state)},
            state.scanned->counts);
        if (!embeddings)
        {
            return std::unexpected(embeddings.error());
        }
        std::ranges::move(*embeddings, std::back_inserter(vectors));
        lines_done += state.window_lines[window];
    }
    prepared.vectors = std::move(vectors);
    prepared.vectors_model = &model;
    prepared.vectors_generation = generation;
    return {};
}

// The dense rows of a prepared state: the candidates the streaming path keeps
// (`KeepDenseLine`), taken from every line in input order, then ranked by the
// same code.
static auto PreparedDenseResults(GrepEmbedState &state) -> TextResults
{
    std::vector<std::uint32_t> seen(state.distinct_count, 0);
    std::vector<GrepWaiting> candidates;
    for (const GrepWaiting &item : state.all_lines)
    {
        if (KeepDenseLine(*state.request, ++seen[item.distinct_id]))
        {
            candidates.push_back(item);
        }
    }
    state.dense_lines = std::move(candidates);
    state.need_lexical = false;
    for (const GrepWaiting &item : state.dense_lines)
    {
        ConsiderDenseGrep(state, item);
    }
    TextResults results = DenseGrepResults(state, EmptyGrepResults(state, state.request->group));
    state.need_lexical = true;
    state.dense_lines = {};
    return results;
}

namespace
{
// Points a prepared state at one call's request and clears what a call
// leaves behind; points it back at its source set on exit.
class PreparedCall
{
  public:
    PreparedCall(PreparedGrep::Impl &prepared, const GrepRequest &request) noexcept : prepared_(&prepared)
    {
        Reset();
        prepared.state.request = &request;
    }
    PreparedCall(const PreparedCall &) = delete;
    auto operator=(const PreparedCall &) -> PreparedCall & = delete;
    PreparedCall(PreparedCall &&) = delete;
    auto operator=(PreparedCall &&) -> PreparedCall & = delete;
    ~PreparedCall()
    {
        Reset();
        prepared_->state.request = &prepared_->source;
    }

  private:
    void Reset() noexcept
    {
        GrepEmbedState &state = prepared_->state;
        state.scores.clear();
        state.best.clear();
        state.group_seen.clear();
        state.reported.clear();
        state.dense_lines.clear();
        state.need_lexical = true;
        state.query_embedding = nullptr;
        state.model = nullptr;
    }

    PreparedGrep::Impl *prepared_;
};
} // namespace

auto Nesso::ExpandGrepFiles(std::span<const std::filesystem::path> files)
    -> std::expected<std::vector<std::filesystem::path>, Error>
{
    return ExpandRequestFiles(files);
}

auto Nesso::PrepareGrep(const GrepRequest &input) -> std::expected<PreparedGrep, Error>
{
    auto expanded = ExpandRequestFiles(input.files);
    if (!expanded)
    {
        return std::unexpected(expanded.error());
    }
    auto prepared = std::make_unique<PreparedGrep::Impl>();
    GrepRequest &source = prepared->source;
    source.files = std::move(*expanded);
    source.json_field = input.json_field;
    source.json_field_explicit = input.json_field_explicit;
    source.archive_limits = input.archive_limits;
    source.filter = input.filter;
    source.trace = 1;
    GrepEmbedState &state = prepared->state;
    state.request = &source;
    state.need_lexical = true;
    state.batch = StreamBatch();
    state.sources.reserve(source.files.size());

    GrepIngest ingest{state};
    auto scanned = ScanFiles(source.files, source.json_field, source.archive_limits, ingest);
    if (!scanned)
    {
        return std::unexpected(scanned.error());
    }
    if (scanned->chunks == 0)
    {
        return std::unexpected(EmptyGrepInputError(source, *scanned));
    }
    prepared->scanned = std::move(*scanned);
    state.scanned = &*prepared->scanned;
    if (auto none = NoLineAfterFilter(state))
    {
        return std::unexpected(std::move(*none));
    }
    return PreparedGrep{std::move(prepared)};
}

auto Nesso::RankPreparedGrep(PreparedGrep &prepared, const GrepRequest &input) const
    -> std::expected<TextResults, Error>
{
    PreparedGrep::Impl &impl = *prepared.impl_;
    GrepRequest request = impl.source;
    request.query = input.query;
    request.mode = input.mode;
    request.group = input.group;
    request.collapse = input.collapse;
    request.trace = input.trace;
    request.top_k = input.trace != 0 ? input.trace : input.top_k;
    request.json = input.json;
    const PreparedCall call{impl, request};
    GrepEmbedState &state = impl.state;

    const nesso::core::QueryTokens query_tokens = nesso::core::TokenizeQuery(request.query);
    const nesso::core::QueryClass query_class = nesso::core::ClassifyQuery(request.query);
    const EffectiveMode effective = ResolveEffectiveMode(request.mode, query_class);
    std::optional<GrepBm25> fallback_bm25;
    if (effective == EffectiveMode::Lexical)
    {
        GrepBm25 lexical = ScoreGrepBm25(state.bm25, query_tokens, effective, query_class);
        if (lexical.effective == EffectiveMode::Lexical)
        {
            return FollowGrepTraces(state, RankFromBm25(state, query_tokens, lexical));
        }
        fallback_bm25 = std::move(lexical);
    }
    const auto model = Embedder();
    if (!model)
    {
        return std::unexpected(model.error());
    }
    const auto query_embedding = EmbedGrepQuery(**model, request.query);
    if (!query_embedding)
    {
        return TextFailure(ErrorKind::QueryEmbed, query_embedding.error(), state.scanned->counts);
    }
    if (impl.vectors_model != *model || impl.vectors_generation != embedder_generation_)
    {
        if (const auto embedded = EmbedPreparedVectors(impl, **model, embedder_generation_); !embedded)
        {
            return std::unexpected(embedded.error());
        }
    }
    state.scores.assign(state.distinct_count, 0.0F);
    for (std::uint32_t entry_id = 0; entry_id < state.distinct_count; ++entry_id)
    {
        const auto score =
            nesso::core::math::DistanceMetrics::DotProduct<float>(*query_embedding, impl.vectors[entry_id]);
        if (!score)
        {
            return TextFailure(ErrorKind::Search, score.error(), state.scanned->counts);
        }
        state.scores[entry_id] = *score;
    }
    if (effective == EffectiveMode::Dense)
    {
        return FollowGrepTraces(state, PreparedDenseResults(state));
    }
    if (fallback_bm25)
    {
        return FollowGrepTraces(state, RankFromBm25(state, query_tokens, *fallback_bm25));
    }
    return FollowGrepTraces(
        state, RankFromBm25(state, query_tokens, ScoreGrepBm25(state.bm25, query_tokens, effective, query_class)));
}

} // namespace nesso

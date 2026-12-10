// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include "core/core_types.hpp"
#include <cstddef>
#include <cstdint>
#include <nesso/nesso.hpp>

#include <nesso/error_map.hpp>
#include <nesso/trace.hpp>
#include <nesso_detail.hpp>

#include <core/bm25.hpp>
#include <core/corpus_index.hpp>
#include <core/distance.hpp>
#include <core/lexical_terms.hpp>
#include <core/query_class.hpp>
#include <core/score_fusion.hpp>
#include <core/top_k.hpp>
#include <embed/embed_types.hpp>
#include <embed/embedder.hpp>
#include <embed/session_policy.hpp>
#include <parser/log_chunker.hpp>
#include <parser/template_mask.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <expected>
#include <filesystem>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nesso
{

using detail::BetterHit;
using detail::EffectiveMode;
using detail::EffectiveModeName;
using detail::MakeCorpusPolicy;
using detail::MakeError;
using detail::MAX_LINE_LENGTH;
using detail::QueryTermViews;
using detail::ResolveEffectiveMode;
using detail::SameSource;

static void AddSourceWarning(std::vector<StaleSource> &warnings, StaleSource warning)
{
    const auto existing = std::ranges::find_if(warnings, [&warning](const StaleSource &item) -> bool
                                               { return item.path == warning.path; });
    if (existing == warnings.end())
    {
        warnings.push_back(std::move(warning));
    }
    else if (warning.unreadable)
    {
        existing->unreadable = true;
    }
}

static auto StaleSources(std::span<const nesso::core::SourceInfo> sources) -> std::vector<StaleSource>
{
    std::vector<StaleSource> stale;
    for (const nesso::core::SourceInfo &source : sources)
    {
        if (source.stored_only)
        {
            continue;
        }
        if (!source.tracked)
        {
            AddSourceWarning(stale, {.path = source.path, .unreadable = true});
            continue;
        }

        std::error_code error;
        const std::uint64_t size = std::filesystem::file_size(source.location, error);
        if (error)
        {
            AddSourceWarning(stale, {.path = source.path, .missing = true});
            continue;
        }
        const auto modified = std::filesystem::last_write_time(source.location, error);
        if (error)
        {
            AddSourceWarning(stale, {.path = source.path, .missing = true});
            continue;
        }
        const auto modified_time =
            std::chrono::duration_cast<std::chrono::nanoseconds>(modified.time_since_epoch()).count();
        if (size != source.size || modified_time != source.modified_time)
        {
            AddSourceWarning(stale, {.path = source.path});
        }
    }
    return stale;
}

static auto RequireLexicalReady(nesso::core::LexicalStatus status, std::string_view corpus_terms_version,
                                SearchMode requested) -> std::expected<void, Error>
{
    if (requested == SearchMode::Dense)
    {
        return {};
    }
    if (status == nesso::core::LexicalStatus::Ok)
    {
        return {};
    }
    Error error;
    error.kind = ErrorKind::CorpusRead;
    if (status == nesso::core::LexicalStatus::Missing)
    {
        error.cause = ErrorCause::NoLexicalPostings;
    }
    else
    {
        error.cause = ErrorCause::LexicalTermsMismatch;
        error.note = std::string{corpus_terms_version.empty() ? "?" : corpus_terms_version};
    }
    return std::unexpected(std::move(error));
}

static auto Bm25ScoresFromCorpus(const nesso::core::MappedCorpus &corpus, std::span<const std::string_view> query)
    -> nesso::core::Bm25Result
{
    const std::span<const nesso::core::LexicalLinePostings> rows = corpus.LexicalPostings();
    std::vector<nesso::core::Bm25LinePostings> lines;
    lines.reserve(rows.size());
    for (const nesso::core::LexicalLinePostings &row : rows)
    {
        lines.push_back(nesso::core::Bm25LinePostings{.length = row.length, .entries = row.entries});
    }
    return nesso::core::ScoresAndCoverageFromPostings(corpus.LexicalDictionary(), lines, query);
}

static auto ScoringThreads(const Config &config) -> size_t
{
    if (config.threads != 0)
    {
        return config.threads;
    }
    return nesso::embed::ReadMachine().physical_cores;
}

namespace
{
struct CorpusScore
{
    std::span<const float> query;
    std::span<const float> matrix;
    size_t dimensions = 0;
    std::span<float> scores;
    std::mutex mutex;
    std::optional<nesso::core::EngineError> dot_error;
    size_t failure_at = std::numeric_limits<size_t>::max();
    bool non_finite = false;
};
} // namespace

static void ScoreCorpusRows(void *raw, size_t begin, size_t end)
{
    auto *job = static_cast<CorpusScore *>(raw);
    for (size_t id = begin; id < end; ++id)
    {
        const auto row = job->matrix.subspan(id * job->dimensions, job->dimensions);
        const auto score = nesso::core::math::DistanceMetrics::DotProduct<float>(job->query, row);
        if (!score)
        {
            const std::scoped_lock lock(job->mutex);
            if (id < job->failure_at)
            {
                job->dot_error = score.error();
                job->non_finite = false;
                job->failure_at = id;
            }
            return;
        }
        if (!std::isfinite(*score))
        {
            const std::scoped_lock lock(job->mutex);
            if (id < job->failure_at)
            {
                job->dot_error.reset();
                job->non_finite = true;
                job->failure_at = id;
            }
            return;
        }
        job->scores[id] = *score;
    }
}

namespace
{
struct LineRank
{
    std::span<const nesso::core::CorpusLine> lines;
    const std::vector<float> *scores = nullptr;
    std::span<const char> allowed;
};
} // namespace

// An empty `allowed` lets every line through. Otherwise it has one flag per line.
static auto IsAllowed(std::span<const char> allowed, size_t ordinal) -> bool
{
    return allowed.empty() || allowed[ordinal] != 0;
}

// RankTop's callback is `void *`. These four only read through it.
static auto LineScore(void *raw, size_t index) -> float // NOLINT(misc-const-correctness)
{
    const auto *view = static_cast<const LineRank *>(raw);
    return (*view->scores)[view->lines[index].distinct_id];
}

static auto LineKeep(void *raw, size_t index) -> bool // NOLINT(misc-const-correctness)
{
    const auto *view = static_cast<const LineRank *>(raw);
    return view->lines[index].distinct_id != nesso::core::NO_DISTINCT && IsAllowed(view->allowed, index);
}

namespace
{
struct FusedLineRank
{
    const std::vector<float> *scores = nullptr;
    const std::vector<char> *keep = nullptr;
};
} // namespace

static auto FusedLineScore(void *raw, size_t index) -> float // NOLINT(misc-const-correctness)
{
    const auto *view = static_cast<const FusedLineRank *>(raw);
    return (*view->scores)[index];
}

static auto FusedLineKeep(void *raw, size_t index) -> bool // NOLINT(misc-const-correctness)
{
    const auto *view = static_cast<const FusedLineRank *>(raw);
    return (*view->keep)[index] != 0;
}

namespace
{
struct RankedLine
{
    uint64_t ordinal = 0;
    float score = 0.0F;
    float dense = 0.0F;
    float lexical = 0.0F;
    bool has_dense = false;
    bool has_lexical = false;
    uint32_t repeats = 1;
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<uint64_t> also_lines{};
};
} // namespace

static auto RankDenseGroups(const nesso::core::MappedCorpus &corpus, const std::vector<float> &distinct_scores,
                            size_t top_k, std::span<const char> allowed) -> std::vector<RankedLine>
{
    const std::size_t distinct = corpus.Texts().size();
    struct Group
    {
        uint64_t ordinal = 0;
        float score = 0.0F;
    };
    std::vector<Group> groups;
    std::vector<char> seen(distinct, 0);
    groups.reserve(distinct);
    for (std::size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        if (line.distinct_id == nesso::core::NO_DISTINCT || !IsAllowed(allowed, ordinal) || seen[line.distinct_id] != 0)
        {
            continue;
        }
        seen[line.distinct_id] = 1;
        groups.push_back(Group{.ordinal = ordinal, .score = distinct_scores[line.distinct_id]});
    }
    std::ranges::sort(groups, [](const Group &left, const Group &right) -> bool
                      { return BetterHit(left.score, left.ordinal, right.score, right.ordinal); });
    if (groups.size() > top_k)
    {
        groups.resize(top_k);
    }
    std::vector<RankedLine> ranked;
    ranked.reserve(groups.size());
    for (const Group &group : groups)
    {
        ranked.push_back({.ordinal = group.ordinal, .score = group.score, .dense = group.score, .has_dense = true});
    }
    return ranked;
}

static auto RankDenseLines(const nesso::core::MappedCorpus &corpus, const std::vector<float> &distinct_scores,
                           size_t top_k, size_t threads, bool group, std::span<const char> allowed)
    -> std::vector<RankedLine>
{
    if (group)
    {
        return RankDenseGroups(corpus, distinct_scores, top_k, allowed);
    }
    LineRank view{.lines = corpus.Lines(), .scores = &distinct_scores, .allowed = allowed};
    const std::vector<nesso::core::Hit> hits = nesso::core::RankTop({.count = corpus.Lines().size(),
                                                                     .k = top_k,
                                                                     .threads = threads,
                                                                     .score = LineScore,
                                                                     .keep = LineKeep,
                                                                     .context = &view});
    std::vector<RankedLine> ranked;
    ranked.reserve(hits.size());
    for (const nesso::core::Hit &hit : hits)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[static_cast<size_t>(hit.index)];
        ranked.push_back(
            {.ordinal = hit.index, .score = hit.score, .dense = hit.score, .has_dense = true, .has_lexical = false});
        (void)line;
    }
    return ranked;
}

namespace
{
struct HybridScoreInputs
{
    std::vector<uint64_t> ordinals;
    std::vector<float> fused;
};
} // namespace

static auto CollectHybridScores(const nesso::core::MappedCorpus &corpus, const std::vector<float> &distinct_scores,
                                const nesso::core::Bm25Result &bm25, std::span<const char> allowed) -> HybridScoreInputs
{
    std::vector<double> dense_values;
    std::vector<double> lexical_values;
    std::vector<double> coverage_values;
    HybridScoreInputs inputs;
    dense_values.reserve(corpus.Lines().size());
    lexical_values.reserve(corpus.Lines().size());
    coverage_values.reserve(corpus.Lines().size());
    inputs.ordinals.reserve(corpus.Lines().size());
    for (size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        if (line.distinct_id == nesso::core::NO_DISTINCT || !IsAllowed(allowed, ordinal))
        {
            continue;
        }
        inputs.ordinals.push_back(ordinal);
        dense_values.push_back(static_cast<double>(distinct_scores[line.distinct_id]));
        lexical_values.push_back(bm25.scores[ordinal]);
        coverage_values.push_back(bm25.coverage[ordinal]);
    }
    inputs.fused = nesso::core::FuseHybridScores(dense_values, lexical_values, coverage_values);
    return inputs;
}

static auto RankHybridGrouped(const nesso::core::MappedCorpus &corpus, const std::vector<float> &distinct_scores,
                              const std::vector<double> &bm25_scores, const HybridScoreInputs &inputs, size_t top_k)
    -> std::vector<RankedLine>
{
    const std::size_t distinct = corpus.Texts().size();
    std::vector<uint64_t> first(distinct, 0);
    std::vector<char> have(distinct, 0);
    std::vector<float> best_score(distinct);
    std::vector<float> best_lexical(distinct);
    std::vector<uint64_t> best_ordinal(distinct);
    std::vector<std::uint32_t> ids;
    ids.reserve(distinct);
    for (std::size_t index = 0; index < inputs.ordinals.size(); ++index)
    {
        const uint64_t ordinal = inputs.ordinals[index];
        const auto distinct_id = corpus.Lines()[static_cast<std::size_t>(ordinal)].distinct_id;
        const float score = inputs.fused[index];
        const auto lexical = static_cast<float>(bm25_scores[static_cast<std::size_t>(ordinal)]);
        if (have[distinct_id] == 0)
        {
            have[distinct_id] = 1;
            first[distinct_id] = ordinal;
            ids.push_back(distinct_id);
            best_score[distinct_id] = score;
            best_lexical[distinct_id] = lexical;
            best_ordinal[distinct_id] = ordinal;
        }
        else if (BetterHit(score, ordinal, best_score[distinct_id], best_ordinal[distinct_id]))
        {
            best_score[distinct_id] = score;
            best_lexical[distinct_id] = lexical;
            best_ordinal[distinct_id] = ordinal;
        }
    }
    struct Group
    {
        uint64_t ordinal = 0;
        float score = 0.0F;
        float dense = 0.0F;
        float lexical = 0.0F;
    };
    std::vector<Group> groups;
    groups.reserve(ids.size());
    for (const std::uint32_t distinct_id : ids)
    {
        groups.push_back(Group{.ordinal = first[distinct_id],
                               .score = best_score[distinct_id],
                               .dense = distinct_scores[distinct_id],
                               .lexical = best_lexical[distinct_id]});
    }
    std::ranges::sort(groups, [](const Group &left, const Group &right) -> bool
                      { return BetterHit(left.score, left.ordinal, right.score, right.ordinal); });
    if (groups.size() > top_k)
    {
        groups.resize(top_k);
    }
    std::vector<RankedLine> ranked;
    ranked.reserve(groups.size());
    for (const Group &row : groups)
    {
        ranked.push_back({.ordinal = row.ordinal,
                          .score = row.score,
                          .dense = row.dense,
                          .lexical = row.lexical,
                          .has_dense = true,
                          .has_lexical = true});
    }
    return ranked;
}

static auto RankHybridUngrouped(const nesso::core::MappedCorpus &corpus, const std::vector<float> &distinct_scores,
                                const std::vector<double> &bm25_scores, const HybridScoreInputs &inputs, size_t top_k,
                                size_t threads) -> std::vector<RankedLine>
{
    std::vector<float> line_scores(corpus.Lines().size(), 0.0F);
    std::vector<char> keep(corpus.Lines().size(), 0);
    for (size_t index = 0; index < inputs.ordinals.size(); ++index)
    {
        line_scores[static_cast<size_t>(inputs.ordinals[index])] = inputs.fused[index];
        keep[static_cast<size_t>(inputs.ordinals[index])] = 1;
    }
    FusedLineRank view{.scores = &line_scores, .keep = &keep};
    const std::vector<nesso::core::Hit> hits = nesso::core::RankTop({.count = corpus.Lines().size(),
                                                                     .k = top_k,
                                                                     .threads = threads,
                                                                     .score = FusedLineScore,
                                                                     .keep = FusedLineKeep,
                                                                     .context = &view});
    std::vector<RankedLine> ranked;
    ranked.reserve(hits.size());
    for (const nesso::core::Hit &hit : hits)
    {
        const auto ordinal = static_cast<size_t>(hit.index);
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        ranked.push_back({.ordinal = hit.index,
                          .score = hit.score,
                          .dense = distinct_scores[line.distinct_id],
                          .lexical = static_cast<float>(bm25_scores[ordinal]),
                          .has_dense = true,
                          .has_lexical = true});
    }
    return ranked;
}

namespace
{
struct SearchRankOptions
{
    EffectiveMode effective = EffectiveMode::Dense;
    size_t top_k = 0;
    size_t threads = 0;
    bool group = false;
    std::span<const char> allowed;
};
} // namespace

static auto RankHybridLines(const nesso::core::MappedCorpus &corpus, const std::vector<float> &distinct_scores,
                            const nesso::core::Bm25Result &bm25, const SearchRankOptions &options)
    -> std::vector<RankedLine>
{
    const HybridScoreInputs inputs = CollectHybridScores(corpus, distinct_scores, bm25, options.allowed);
    if (options.group)
    {
        return RankHybridGrouped(corpus, distinct_scores, bm25.scores, inputs, options.top_k);
    }
    return RankHybridUngrouped(corpus, distinct_scores, bm25.scores, inputs, options.top_k, options.threads);
}

namespace
{
struct LexicalCandidate
{
    uint64_t ordinal = 0;
    float score = 0.0F;
    bool substring = false;
    std::string text;
};
} // namespace

static auto LexicalCandidateBefore(const LexicalCandidate &left, const LexicalCandidate &right) -> bool
{
    if (left.substring != right.substring)
    {
        return left.substring && !right.substring;
    }
    return BetterHit(left.score, left.ordinal, right.score, right.ordinal);
}

static void RematerializeLexicalSubstrings(const nesso::core::MappedCorpus &corpus, std::string_view needle,
                                           std::vector<LexicalCandidate> &hits)
{
    for (LexicalCandidate &hit : hits)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[static_cast<std::size_t>(hit.ordinal)];
        std::string own;
        if (line.stored_text)
        {
            own = std::string{*line.stored_text};
        }
        else
        {
            const nesso::core::SourceInfo &source = corpus.Sources()[line.source_index];
            auto reread = nesso::parser::Chunker::ReadRecord(source.location,
                                                             {.text = {},
                                                              .line_number = line.line_number,
                                                              .byte_offset = line.byte_offset,
                                                              .array_element = line.array_element,
                                                              .byte_length = line.byte_length},
                                                             source.json_field, MAX_LINE_LENGTH);
            if (reread)
            {
                own = std::move(*reread);
            }
            else
            {
                own = std::string{corpus.Texts()[line.distinct_id]};
            }
        }
        hit.substring = !needle.empty() && own.contains(needle);
    }
    std::ranges::sort(hits, LexicalCandidateBefore);
}

static auto CollapseLexicalGroups(const nesso::core::MappedCorpus &corpus, const std::vector<LexicalCandidate> &hits,
                                  std::span<const char> allowed) -> std::vector<LexicalCandidate>
{
    const std::size_t distinct = corpus.Texts().size();
    std::vector<uint64_t> first(distinct, std::numeric_limits<uint64_t>::max());
    for (std::size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        if (line.distinct_id == nesso::core::NO_DISTINCT || !IsAllowed(allowed, ordinal) ||
            first[line.distinct_id] != std::numeric_limits<uint64_t>::max())
        {
            continue;
        }
        first[line.distinct_id] = ordinal;
    }
    std::vector<char> taken(distinct, 0);
    std::vector<LexicalCandidate> groups;
    groups.reserve(hits.size());
    for (const LexicalCandidate &hit : hits)
    {
        const auto distinct_id = corpus.Lines()[static_cast<std::size_t>(hit.ordinal)].distinct_id;
        if (taken[distinct_id] != 0)
        {
            continue;
        }
        taken[distinct_id] = 1;
        LexicalCandidate row = hit;
        row.ordinal = first[distinct_id];
        groups.push_back(std::move(row));
    }
    std::ranges::sort(groups, LexicalCandidateBefore);
    return groups;
}

static auto RankLexicalLines(const nesso::core::MappedCorpus &corpus, const std::vector<double> &bm25_scores,
                             std::string_view needle, size_t top_k, bool group, std::span<const char> allowed)
    -> std::vector<RankedLine>
{
    std::vector<LexicalCandidate> hits;
    for (size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        if (line.distinct_id == nesso::core::NO_DISTINCT || !IsAllowed(allowed, ordinal) ||
            !(bm25_scores[ordinal] > 0.0))
        {
            continue;
        }
        const std::string_view text = line.stored_text.value_or(corpus.Texts()[line.distinct_id]);
        hits.push_back({.ordinal = ordinal,
                        .score = static_cast<float>(bm25_scores[ordinal]),
                        .substring = !needle.empty() && text.contains(needle),
                        .text = std::string{text}});
    }
    std::ranges::sort(hits, LexicalCandidateBefore);
    if (group)
    {
        RematerializeLexicalSubstrings(corpus, needle, hits);
        hits = CollapseLexicalGroups(corpus, hits, allowed);
    }
    if (hits.size() > top_k)
    {
        hits.resize(top_k);
    }
    std::vector<RankedLine> ranked;
    ranked.reserve(hits.size());
    for (const LexicalCandidate &hit : hits)
    {
        ranked.push_back({.ordinal = hit.ordinal,
                          .score = hit.score,
                          .lexical = hit.score,
                          .has_dense = false,
                          .has_lexical = true});
    }
    return ranked;
}

static auto MapSearchCorpus(const std::filesystem::path &path) -> std::expected<nesso::core::MappedCorpus, Error>
{
    auto corpus = [&path] -> std::expected<core::MappedCorpusFile, core::CorpusMapFailure>
    {
        const ScopedStage stage{"corpus-read"};
        return nesso::core::MapCorpusFile(path);
    }();
    if (!corpus)
    {
        const nesso::core::CorpusMapFailure &failure = corpus.error();
        Error error = MakeError(ErrorKind::CorpusRead, CauseOf(failure.code), path, {});
        if (failure.code == nesso::core::EngineError::UnsupportedVersion)
        {
            error.corpus_version = failure.version;
        }
        return std::unexpected(std::move(error));
    }
    if (corpus->corpus.Texts().empty())
    {
        return std::unexpected(MakeError(ErrorKind::EmptyInput, ErrorCause::EmptyCorpus, path, {}));
    }
    return std::move(corpus->corpus);
}

static auto ModelMismatchError(const std::filesystem::path &path, ModelMismatchDetail detail) -> Error
{
    Error error = MakeError(ErrorKind::CorpusRead, ErrorCause::ModelMismatch, path, {});
    error.model_mismatch = std::move(detail);
    return error;
}

// Checks the identity keys in order and names the first one that differs.
// A corpus without `embed.prefix` reads as `none`.
static auto RefuseModelMismatch(const nesso::core::CorpusPolicy &stored, const nesso::core::CorpusPolicy &current,
                                const std::filesystem::path &path) -> std::expected<void, Error>
{
    constexpr std::array<std::string_view, 5> identity_keys{"model.id", "model.sha256", "vocab.sha256",
                                                            "model.quantization", "dimensions"};
    for (const std::string_view key : identity_keys)
    {
        const std::string &stored_value = stored.find(key)->second;
        const std::string &loaded_value = current.find(key)->second;
        if (stored_value != loaded_value)
        {
            return std::unexpected(
                ModelMismatchError(path, {.key = std::string{key}, .stored = stored_value, .loaded = loaded_value}));
        }
    }
    const std::string_view stored_prefix = nesso::core::EmbedPrefixOf(stored);
    const std::string_view loaded_prefix = nesso::core::EmbedPrefixOf(current);
    if (stored_prefix != loaded_prefix)
    {
        return std::unexpected(ModelMismatchError(path, {.key = std::string{nesso::core::EMBED_PREFIX_KEY},
                                                         .stored = std::string{stored_prefix},
                                                         .loaded = std::string{loaded_prefix}}));
    }
    return {};
}

namespace
{
struct SearchLineMeta
{
    std::vector<std::uint32_t> occurrences;
    bool multiple_sources = false;
};
} // namespace

// Occurrences count the lines that pass a filter. Several sources count every
// kept line, so the rows name their source the same way with and without one.
static auto TallySearchLineMeta(const nesso::core::MappedCorpus &corpus, std::span<const char> allowed)
    -> SearchLineMeta
{
    SearchLineMeta meta{.occurrences = std::vector<std::uint32_t>(corpus.Texts().size(), 0)};
    std::optional<std::string_view> first_source;
    for (size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        if (line.distinct_id == nesso::core::NO_DISTINCT)
        {
            continue;
        }
        if (IsAllowed(allowed, ordinal))
        {
            ++meta.occurrences[line.distinct_id];
        }
        const std::string &source = corpus.Sources()[line.source_index].path;
        if (!first_source)
        {
            first_source = source;
        }
        else if (*first_source != source)
        {
            meta.multiple_sources = true;
        }
    }
    return meta;
}

static auto SourcePathIsStale(std::span<const StaleSource> warnings, const std::string &path) -> bool
{
    return std::ranges::any_of(warnings, [&path](const StaleSource &warning) -> bool { return warning.path == path; });
}

static auto ResolveSearchMatchText(const nesso::core::MappedCorpus &corpus, const nesso::core::CorpusLine &line,
                                   const nesso::core::SourceInfo &source, std::vector<StaleSource> &warnings)
    -> std::string
{
    std::string text{line.stored_text.value_or(corpus.Texts()[line.distinct_id])};
    if (line.stored_text || SourcePathIsStale(warnings, source.path))
    {
        return text;
    }
    auto reread = nesso::parser::Chunker::ReadRecord(source.location,
                                                     {.text = {},
                                                      .line_number = line.line_number,
                                                      .byte_offset = line.byte_offset,
                                                      .array_element = line.array_element,
                                                      .byte_length = line.byte_length},
                                                     source.json_field, MAX_LINE_LENGTH);
    if (!reread)
    {
        AddSourceWarning(warnings, {.path = source.path, .unreadable = true});
        return text;
    }
    const auto after = nesso::core::SourceInfoFor(source.location, source.json_field);
    if (!after || !SameSource(source, *after))
    {
        AddSourceWarning(warnings, {.path = source.path, .missing = !after});
        return text;
    }
    return std::move(*reread);
}

static auto IndexedText(const nesso::core::MappedCorpus &corpus, std::size_t ordinal, bool first_of_key) -> std::string;
static auto FirstOrdinals(const nesso::core::MappedCorpus &corpus) -> std::vector<std::uint64_t>;

// The text a row will print, without recording a warning. A stale line that is
// not the first of its key prints the masked template, matching materialize.
static auto LineMessage(const nesso::core::MappedCorpus &corpus, size_t ordinal, std::span<const StaleSource> warnings,
                        const std::vector<std::uint64_t> &first) -> std::string
{
    const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
    const nesso::core::SourceInfo &source = corpus.Sources()[line.source_index];
    if (!line.stored_text.has_value() && SourcePathIsStale(warnings, source.path))
    {
        const bool first_of_key = line.distinct_id < first.size() && first[line.distinct_id] == ordinal;
        return IndexedText(corpus, ordinal, first_of_key);
    }
    if (line.stored_text.has_value())
    {
        return std::string{*line.stored_text};
    }
    auto reread = nesso::parser::Chunker::ReadRecord(source.location,
                                                     {.text = {},
                                                      .line_number = line.line_number,
                                                      .byte_offset = line.byte_offset,
                                                      .array_element = line.array_element,
                                                      .byte_length = line.byte_length},
                                                     source.json_field, MAX_LINE_LENGTH);
    if (!reread)
    {
        return std::string{corpus.Texts()[line.distinct_id]};
    }
    const auto after = nesso::core::SourceInfoFor(source.location, source.json_field);
    if (!after || !SameSource(source, *after))
    {
        return std::string{corpus.Texts()[line.distinct_id]};
    }
    return std::move(*reread);
}

// One row per identical message. `ranked` is in rank order. Copies of a kept
// text that sit after `top_k` distinct texts still count.
static auto CollapseIdentical(const nesso::core::MappedCorpus &corpus, const std::vector<RankedLine> &ranked,
                              size_t top_k, std::span<const StaleSource> warnings) -> std::vector<RankedLine>
{
    std::vector<RankedLine> kept;
    std::vector<std::pair<std::string, std::size_t>> seen;
    const std::vector<std::uint64_t> first = FirstOrdinals(corpus);
    kept.reserve(std::min(top_k, ranked.size()));
    for (const RankedLine &hit : ranked)
    {
        std::string text = LineMessage(corpus, static_cast<size_t>(hit.ordinal), warnings, first);
        const auto found = std::ranges::find(seen, text, &std::pair<std::string, std::size_t>::first);
        if (found == seen.end())
        {
            if (kept.size() >= top_k)
            {
                continue;
            }
            seen.emplace_back(std::move(text), kept.size());
            RankedLine row = hit;
            row.repeats = 1;
            kept.push_back(std::move(row));
            continue;
        }
        RankedLine &row = kept[found->second];
        if (row.repeats < std::numeric_limits<std::uint32_t>::max())
        {
            ++row.repeats;
        }
        if (row.also_lines.size() < MAX_COLLAPSED_LINES)
        {
            row.also_lines.push_back(corpus.Lines()[static_cast<size_t>(hit.ordinal)].line_number);
        }
    }
    return kept;
}

static auto MakeSearchMatch(const nesso::core::MappedCorpus &corpus, const RankedLine &hit,
                            const std::vector<std::uint32_t> &occurrences, std::string_view mode_label,
                            std::string text) -> TextMatch
{
    const nesso::core::CorpusLine &line = corpus.Lines()[static_cast<size_t>(hit.ordinal)];
    const nesso::core::SourceInfo &source = corpus.Sources()[line.source_index];
    TextMatch match{.source = source.path,
                    .line = line.line_number,
                    .score = hit.score,
                    .text = std::move(text),
                    .array_element = line.array_element,
                    .occurrences = occurrences[line.distinct_id],
                    .repeats = hit.repeats,
                    .also_lines = hit.also_lines,
                    .mode = std::string{mode_label},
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
    return match;
}

namespace
{
struct SearchMaterializeFlags
{
    bool multiple_sources = false;
    bool policy_mismatch = false;
    bool lexical_fallback = false;
    bool group = false;
};
} // namespace

// The first line ordinal of each distinct key.
static auto FirstOrdinals(const nesso::core::MappedCorpus &corpus) -> std::vector<std::uint64_t>
{
    std::vector<std::uint64_t> first(corpus.Texts().size(), std::numeric_limits<std::uint64_t>::max());
    for (std::size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        const std::uint32_t distinct_id = corpus.Lines()[ordinal].distinct_id;
        if (distinct_id != nesso::core::NO_DISTINCT && first[distinct_id] == std::numeric_limits<std::uint64_t>::max())
        {
            first[distinct_id] = ordinal;
        }
    }
    return first;
}

// What the corpus holds for a file line whose source cannot be read again. The
// corpus stores only the first raw line of each key, so that line, or a group
// row, gets it; any other line gets the key's masked template, never the values
// of another line.
static auto IndexedText(const nesso::core::MappedCorpus &corpus, std::size_t ordinal, bool first_of_key) -> std::string
{
    const std::string_view stored = corpus.Texts()[corpus.Lines()[ordinal].distinct_id];
    return first_of_key ? std::string{stored} : nesso::parser::MaskTemplate(stored);
}

static auto MaterializeSearchMatches(const nesso::core::MappedCorpus &corpus, const std::vector<RankedLine> &ranked,
                                     const std::vector<std::uint32_t> &occurrences, const SearchMaterializeFlags &flags,
                                     std::string_view mode_label, std::vector<StaleSource> source_warnings)
    -> TextResults
{
    TextResults results{};
    results.grouped = flags.group;
    results.multiple_sources = flags.multiple_sources;
    results.policy_mismatch = flags.policy_mismatch;
    results.lexical_fallback = flags.lexical_fallback;
    results.matches.reserve(ranked.size());
    for (const RankedLine &hit : ranked)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[static_cast<size_t>(hit.ordinal)];
        const nesso::core::SourceInfo &source = corpus.Sources()[line.source_index];
        std::string text = ResolveSearchMatchText(corpus, line, source, source_warnings);
        results.matches.push_back(MakeSearchMatch(corpus, hit, occurrences, mode_label, std::move(text)));
    }
    std::vector<std::uint64_t> first;
    for (size_t index = 0; index < ranked.size(); ++index)
    {
        const auto ordinal = static_cast<size_t>(ranked[index].ordinal);
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        if (!line.stored_text && SourcePathIsStale(source_warnings, corpus.Sources()[line.source_index].path))
        {
            if (first.empty())
            {
                first = FirstOrdinals(corpus);
            }
            results.matches[index].text =
                IndexedText(corpus, ordinal, flags.group || first[line.distinct_id] == ordinal);
        }
    }
    results.stale_sources = std::move(source_warnings);
    return results;
}

namespace
{
struct SearchDenseScores
{
    std::vector<float> scores;
    std::optional<nesso::core::EngineError> dot_error;
    bool non_finite = false;
};
} // namespace

static auto ScoreSearchDense(const nesso::core::MappedCorpus &corpus, std::span<const float> query_embedding,
                             size_t threads) -> SearchDenseScores
{
    const ScopedStage distance{"distance"};
    SearchDenseScores result;
    result.scores.assign(corpus.Texts().size(), 0.0F);
    CorpusScore scored;
    scored.query = query_embedding;
    scored.matrix = corpus.Matrix();
    scored.dimensions = corpus.Dimensions();
    scored.scores = result.scores;
    nesso::core::detail::ParallelRows(threads, result.scores.size(), ScoreCorpusRows, &scored);
    result.dot_error = scored.dot_error;
    result.non_finite = scored.non_finite;
    return result;
}

static auto SelectSearchRanked(const nesso::core::MappedCorpus &corpus, const std::vector<float> &scores,
                               const nesso::core::Bm25Result &bm25, const nesso::core::QueryTokens &query_tokens,
                               const SearchRankOptions &options) -> std::vector<RankedLine>
{
    if (options.effective == EffectiveMode::Dense)
    {
        return RankDenseLines(corpus, scores, options.top_k, options.threads, options.group, options.allowed);
    }
    if (options.effective == EffectiveMode::Lexical)
    {
        return RankLexicalLines(corpus, bm25.scores, query_tokens.stripped, options.top_k, options.group,
                                options.allowed);
    }
    return RankHybridLines(corpus, scores, bm25, options);
}

static auto EmbedSearchQuery(const nesso::embed::Embedder &model, std::string_view query)
    -> std::expected<std::vector<float>, nesso::embed::EmbedError>
{
    const ScopedStage query_embed{"query-embed"};
    return model.embed(query);
}

// Only the lines that pass a filter count as a lexical hit.
static auto MaybeLexicalFallback(EffectiveMode effective, std::span<const double> bm25_scores,
                                 std::span<const char> allowed, bool &lexical_fallback) -> EffectiveMode
{
    if (effective != EffectiveMode::Lexical)
    {
        return effective;
    }
    bool any_hit = false;
    for (size_t ordinal = 0; ordinal < bm25_scores.size() && !any_hit; ++ordinal)
    {
        any_hit = bm25_scores[ordinal] > 0.0 && IsAllowed(allowed, ordinal);
    }
    if (any_hit)
    {
        return effective;
    }
    lexical_fallback = true;
    return EffectiveMode::Hybrid;
}

static auto PolicyDiffers(const nesso::core::CorpusPolicy &stored, const nesso::core::CorpusPolicy &current) -> bool
{
    constexpr std::array<std::string_view, 5> policy_keys{"batch", "truncate", "dedup", "mask", "tokens.max"};
    // `embed.text` is optional: a corpus written before it reads as `line`.
    return std::ranges::any_of(policy_keys, [&](std::string_view key) -> bool
                               { return stored.find(key)->second != current.find(key)->second; }) ||
           nesso::core::EmbedTextOf(stored) != nesso::core::EmbedTextOf(current);
}

// BM25 scores and coverage for the query. Dense ranking uses neither.
static auto QueryBm25(const nesso::core::MappedCorpus &corpus, const nesso::core::QueryTokens &query_tokens,
                      nesso::core::QueryClass query_class, EffectiveMode effective) -> nesso::core::Bm25Result
{
    if (effective == EffectiveMode::Dense)
    {
        return {};
    }
    const std::vector<std::string> query_terms = nesso::core::LexicalTerms(query_tokens.stripped);
    nesso::core::Bm25Result bm25 = Bm25ScoresFromCorpus(corpus, QueryTermViews(query_terms));
    if (!nesso::core::HybridUsesCoverage(query_class))
    {
        std::ranges::fill(bm25.coverage, 1.0);
    }
    return bm25;
}

// Follows the hits' traces, or names their ids on the `--json` rows.
static void AttachTraceIds(const nesso::core::MappedCorpus &corpus, std::span<const RankedLine> ranked,
                           const SearchRequest &request, TextResults &results)
{
    std::vector<size_t> ordinals;
    ordinals.reserve(ranked.size());
    for (const RankedLine &hit : ranked)
    {
        ordinals.push_back(static_cast<size_t>(hit.ordinal));
    }
    if (request.trace != 0)
    {
        results.trace = detail::FollowCorpusTraces(corpus, ordinals);
    }
    else if (request.json)
    {
        detail::AnnotateTraceIds(corpus, ordinals, results.matches);
    }
}

auto Nesso::LoadSearchEmbedder() const -> std::expected<const nesso::embed::Embedder *, Error>
{
    const ScopedStage model_load{"model-load"};
    // One session: search embeds one query. The vector follows the intra-op
    // width, which stays the pool's width, so index bytes still match.
    return LoadEmbedder(true);
}

static auto BindSearchModel(const nesso::embed::Embedder &model, const nesso::core::MappedCorpus &corpus,
                            const std::filesystem::path &index) -> std::expected<void, Error>
{
    const auto current = MakeCorpusPolicy(model, {});
    if (!current)
    {
        return std::unexpected(current.error());
    }
    return RefuseModelMismatch(corpus.Policy(), *current, index);
}

static auto EmbedSearchScores(const nesso::embed::Embedder &model, const nesso::core::MappedCorpus &corpus,
                              std::string_view query, size_t threads) -> std::expected<std::vector<float>, Error>
{
    const auto query_embedding = EmbedSearchQuery(model, query);
    if (!query_embedding)
    {
        return std::unexpected(MakeError(ErrorKind::QueryEmbed, CauseOf(query_embedding.error()), {}, {}));
    }
    if (query_embedding->size() != corpus.Dimensions())
    {
        return std::unexpected(MakeError(ErrorKind::Search, ErrorCause::MismatchedDimensions, {}, {}));
    }
    SearchDenseScores dense = ScoreSearchDense(corpus, *query_embedding, threads);
    if (dense.dot_error)
    {
        return std::unexpected(MakeError(ErrorKind::Search, CauseOf(*dense.dot_error), {}, {}));
    }
    if (dense.non_finite)
    {
        return std::unexpected(MakeError(ErrorKind::Search, ErrorCause::InvalidInput, {}, {}));
    }
    return std::move(dense.scores);
}

static auto LexicalGate(const nesso::core::MappedCorpus &corpus, SearchMode mode, bool policy_mismatch,
                        const std::vector<StaleSource> &warnings) -> std::expected<void, Error>
{
    if (const auto ready = RequireLexicalReady(corpus.GetLexicalStatus(), corpus.CorpusLexicalTermsVersion(), mode);
        !ready)
    {
        Error error = ready.error();
        error.policy_mismatch = policy_mismatch;
        error.stale_sources = warnings;
        return std::unexpected(std::move(error));
    }
    return {};
}

// What `RankSearchHits` reads. One argument keeps the function under the parameter cap.
namespace
{
struct SearchHitInput
{
    const nesso::core::MappedCorpus *corpus = nullptr;
    const std::vector<float> *dense_scores = nullptr;
    const nesso::core::Bm25Result *bm25 = nullptr;
    const nesso::core::QueryTokens *query_tokens = nullptr;
    const SearchRequest *request = nullptr;
    EffectiveMode effective = EffectiveMode::Dense;
    size_t threads = 0;
    std::span<const char> allowed;
    std::span<const StaleSource> warnings;
};
} // namespace

// Identical lines share a score, so a short window holds them. A window that is
// still one text is ranked in full, which is what fills `top_k` distinct rows.
static auto RankSearchHits(const SearchHitInput &input) -> std::vector<RankedLine>
{
    const SearchRequest &request = *input.request;
    const size_t asked = request.trace != 0 ? request.trace : request.top_k;
    const bool collapse = request.collapse && !request.group && request.trace == 0;
    const size_t line_count = input.corpus->Lines().size();
    constexpr size_t collapse_factor = 32;
    constexpr size_t collapse_floor = 256;
    const size_t window = collapse ? std::min(line_count, std::max(asked * collapse_factor, collapse_floor)) : asked;
    const SearchRankOptions options{.effective = input.effective,
                                    .top_k = window,
                                    .threads = input.threads,
                                    .group = request.group,
                                    .allowed = input.allowed};
    std::vector<RankedLine> ranked =
        SelectSearchRanked(*input.corpus, *input.dense_scores, *input.bm25, *input.query_tokens, options);
    if (!collapse)
    {
        return ranked;
    }
    std::vector<RankedLine> collapsed = CollapseIdentical(*input.corpus, ranked, asked, input.warnings);
    if (collapsed.size() < asked && ranked.size() == window && window < line_count)
    {
        SearchRankOptions full = options;
        full.top_k = line_count;
        ranked = SelectSearchRanked(*input.corpus, *input.dense_scores, *input.bm25, *input.query_tokens, full);
        collapsed = CollapseIdentical(*input.corpus, ranked, asked, input.warnings);
    }
    return collapsed;
}

auto Nesso::Search(const SearchRequest &request) const -> std::expected<TextResults, Error>
{
    const TraceSession session;
    auto corpus = MapSearchCorpus(request.index);
    if (!corpus)
    {
        return std::unexpected(std::move(corpus.error()));
    }
    auto source_warnings = StaleSources(corpus->Sources());
    const bool policy_mismatch = PolicyDiffers(corpus->Policy(), detail::IndexingPolicy());
    const auto with_context = [&](Error error) -> std::unexpected<Error>
    {
        error.policy_mismatch = policy_mismatch;
        error.stale_sources = source_warnings;
        return std::unexpected(std::move(error));
    };
    const SearchMode lexical_mode = request.trace != 0 ? SearchMode::Lexical : request.mode;
    const nesso::core::QueryTokens query_tokens = nesso::core::TokenizeQuery(request.query);
    const nesso::core::QueryClass query_class = nesso::core::ClassifyQuery(request.query);
    EffectiveMode effective = ResolveEffectiveMode(request.mode, query_class);
    bool lexical_fallback = false;
    const size_t threads = ScoringThreads(config_);
    const bool model_first = effective != EffectiveMode::Lexical;
    const nesso::embed::Embedder *model = nullptr;
    if (model_first)
    {
        const auto opened = LoadSearchEmbedder();
        if (!opened)
        {
            return std::unexpected(opened.error());
        }
        if (const auto bound = BindSearchModel(**opened, *corpus, request.index); !bound)
        {
            return std::unexpected(bound.error());
        }
        model = *opened;
    }
    if (const auto ready = LexicalGate(*corpus, lexical_mode, policy_mismatch, source_warnings); !ready)
    {
        return std::unexpected(ready.error());
    }

    const detail::LineFilterOutcome line_filter = detail::FilterCorpusLines(*corpus, request.filter);
    const std::span<const char> allowed{line_filter.allowed};
    nesso::core::Bm25Result bm25 = QueryBm25(*corpus, query_tokens, query_class, effective);
    if (!model_first)
    {
        effective = MaybeLexicalFallback(effective, bm25.scores, allowed, lexical_fallback);
    }
    std::vector<float> dense_scores;
    if (effective != EffectiveMode::Lexical)
    {
        if (model == nullptr)
        {
            const auto opened = LoadSearchEmbedder();
            if (!opened)
            {
                return std::unexpected(opened.error());
            }
            if (const auto bound = BindSearchModel(**opened, *corpus, request.index); !bound)
            {
                return std::unexpected(bound.error());
            }
            model = *opened;
        }
        auto scores = EmbedSearchScores(*model, *corpus, request.query, threads);
        if (!scores)
        {
            return with_context(std::move(scores.error()));
        }
        dense_scores = std::move(*scores);
    }

    const SearchLineMeta line_meta = TallySearchLineMeta(*corpus, allowed);
    const ScopedStage stage{"rank"};
    const std::vector<RankedLine> ranked = RankSearchHits({.corpus = &*corpus,
                                                           .dense_scores = &dense_scores,
                                                           .bm25 = &bm25,
                                                           .query_tokens = &query_tokens,
                                                           .request = &request,
                                                           .effective = effective,
                                                           .threads = threads,
                                                           .allowed = allowed,
                                                           .warnings = source_warnings});
    if (ranked.empty())
    {
        auto failure = with_context(MakeError(ErrorKind::NoMatches, ErrorCause::None, {}, {}));
        failure.error().filter = line_filter.counts;
        return failure;
    }

    TextResults results = MaterializeSearchMatches(*corpus, ranked, line_meta.occurrences,
                                                   {.multiple_sources = line_meta.multiple_sources,
                                                    .policy_mismatch = policy_mismatch,
                                                    .lexical_fallback = lexical_fallback,
                                                    .group = request.group},
                                                   EffectiveModeName(effective), std::move(source_warnings));
    results.filter = line_filter.counts;
    AttachTraceIds(*corpus, ranked, request, results);
    return results;
}

} // namespace nesso

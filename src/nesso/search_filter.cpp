// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <nesso_detail.hpp>

#include <nesso/field_filter.hpp>

#include <core/corpus_index.hpp>
#include <parser/log_chunker.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace nesso::detail
{

namespace
{
// One corpus line a source read again confirmed, and whether it passed.
struct Checked
{
    size_t ordinal = 0;
    bool passed = false;
};

// Corpus line ordinals of each source, by record.
using WantedBySource = std::map<std::uint32_t, std::map<RecordKey, size_t>>;
} // namespace

static auto KeptLinesBySource(const nesso::core::MappedCorpus &corpus, size_t &total) -> WantedBySource
{
    WantedBySource by_source;
    for (size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        if (line.distinct_id == nesso::core::NO_DISTINCT)
        {
            continue;
        }
        ++total;
        by_source[line.source_index].emplace(RecordKey{line.line_number, line.array_element}, ordinal);
    }
    return by_source;
}

// What a fresh read of `source` says about its lines, or nothing when it cannot
// be read again.
static auto CheckSource(const nesso::core::MappedCorpus &corpus, const nesso::core::SourceInfo &source,
                        const std::map<RecordKey, size_t> &wanted, const FieldFilter &filter) -> std::vector<Checked>
{
    std::vector<Checked> checked;
    const bool read =
        ForEachSourceRecord(corpus, source, wanted,
                            [&](size_t ordinal, const nesso::parser::ParsedChunk &chunk) -> void
                            {
                                const LineFields fields = FieldsOf(chunk.text, chunk.json_headers);
                                checked.push_back({.ordinal = ordinal, .passed = Matches(filter, fields)});
                            });
    if (!read)
    {
        checked.clear();
    }
    return checked;
}

auto FilterCorpusLines(const nesso::core::MappedCorpus &corpus, const FieldFilter &filter) -> LineFilterOutcome
{
    LineFilterOutcome outcome;
    if (!filter.Active())
    {
        return outcome;
    }
    outcome.counts.active = true;
    outcome.allowed.assign(corpus.Lines().size(), 0);
    const WantedBySource by_source = KeptLinesBySource(corpus, outcome.counts.total);
    size_t confirmed = 0;
    for (const auto &[source_index, wanted] : by_source)
    {
        for (const Checked &line : CheckSource(corpus, corpus.Sources()[source_index], wanted, filter))
        {
            ++confirmed;
            outcome.allowed[line.ordinal] = line.passed ? 1 : 0;
            outcome.counts.kept += line.passed ? 1U : 0U;
        }
    }
    outcome.counts.unverified = outcome.counts.total - confirmed;
    return outcome;
}

} // namespace nesso::detail

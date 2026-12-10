// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <nesso_detail.hpp>

#include <nesso/nesso.hpp>
#include <nesso/trace_follow.hpp>

#include <core/corpus_index.hpp>
#include <core/lexical_terms.hpp>
#include <parser/gzip_path.hpp>
#include <parser/log_chunker.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::detail
{

// True when the line's BM25 postings hold every term.
static auto LineHasTerms(const nesso::core::MappedCorpus &corpus, size_t ordinal, std::span<const std::string> terms)
    -> bool
{
    const auto postings = corpus.LexicalPostings();
    if (ordinal >= postings.size())
    {
        return false;
    }
    const auto dictionary = corpus.LexicalDictionary();
    return std::ranges::all_of(
        terms,
        [&](const std::string &term) -> bool
        {
            const auto found = std::ranges::lower_bound(dictionary, std::string_view{term}, nesso::core::TermByteLess);
            if (found == dictionary.end() || *found != term)
            {
                return false;
            }
            const auto term_id = static_cast<std::uint32_t>(found - dictionary.begin());
            return std::ranges::any_of(postings[ordinal].entries,
                                       [term_id](const auto &entry) -> bool { return entry.first == term_id; });
        });
}

// A line can name a trace id when its BM25 terms hold the pieces of `trace_id`
// (or `traceId` / `traceID`) and the source can be read again: a stored export
// message, or any other record with a byte range. Flat JSON lines are not
// stored, but a sibling `trace_id` is still in their terms.
static auto MayHaveTraceId(const nesso::core::MappedCorpus &corpus, size_t ordinal) -> bool
{
    static const std::vector<std::string> MARKER{"trace", "id"};
    const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
    return line.distinct_id != nesso::core::NO_DISTINCT && (line.stored_text.has_value() || line.byte_length != 0) &&
           LineHasTerms(corpus, ordinal, MARKER);
}

namespace
{
struct LineIds
{
    std::string trace_id;
    std::string span_id;
    std::optional<uint64_t> time;
    // The re-read message. Empty only when the record itself has no text.
    std::string text;
};

// Corpus line ordinal to what a fresh parse of its source says.
using VerifiedIds = std::map<size_t, LineIds>;
} // namespace

static auto SourceIsCurrent(const nesso::core::SourceInfo &source) -> bool
{
    const auto now = nesso::core::SourceInfoFor(source.location, source.json_field);
    return now && SameSource(source, *now);
}

// A stored line is the record when its text is. Another line is the record when
// its byte range is, which is all a plain file or a JSON line records.
static auto IsIndexedRecord(const nesso::core::CorpusLine &line, const nesso::parser::ParsedChunk &chunk) -> bool
{
    if (line.stored_text)
    {
        return *line.stored_text == chunk.text;
    }
    return line.byte_offset == chunk.byte_offset && line.byte_length == chunk.byte_length;
}

// A gzip source records no size or time, so the record check is what holds it.
// Stdin and archive members cannot be read again.
auto ForEachSourceRecord(const nesso::core::MappedCorpus &corpus, const nesso::core::SourceInfo &source,
                         const std::map<RecordKey, size_t> &wanted, const RecordVisit &visit) -> bool
{
    if (source.path == "-" || (!source.tracked && !nesso::parser::IsGzipPath(source.location)) ||
        (source.tracked && !SourceIsCurrent(source)))
    {
        return false;
    }
    const auto read = nesso::parser::Chunker::ForEachRecord(
        source.location, MAX_LINE_LENGTH, nullptr, source.json_field,
        [&](const nesso::parser::ParsedChunk &chunk) -> void
        {
            const auto match = wanted.find({chunk.line_number, chunk.array_element});
            if (chunk.skipped || match == wanted.end() || !IsIndexedRecord(corpus.Lines()[match->second], chunk))
            {
                return;
            }
            visit(match->second, chunk);
        });
    return read.has_value() && (!source.tracked || SourceIsCurrent(source));
}

// Keeps the lines that are still the indexed record, with the trace id among
// their terms.
static void VerifySource(const nesso::core::MappedCorpus &corpus, const nesso::core::SourceInfo &source,
                         const std::map<RecordKey, size_t> &wanted, VerifiedIds &verified)
{
    VerifiedIds found;
    const bool read = ForEachSourceRecord(corpus, source, wanted,
                                          [&](size_t ordinal, const nesso::parser::ParsedChunk &chunk) -> void
                                          {
                                              const std::string &trace_id = chunk.json_headers.trace_id;
                                              if (!trace_id.empty() &&
                                                  !LineHasTerms(corpus, ordinal, nesso::core::LexicalTerms(trace_id)))
                                              {
                                                  return;
                                              }
                                              found[ordinal] = {.trace_id = trace_id,
                                                                .span_id = chunk.json_headers.span_id,
                                                                .time = ParseTraceTime(chunk.json_headers.time),
                                                                .text = chunk.text};
                                          });
    if (read)
    {
        verified.merge(found);
    }
}

static auto VerifyLines(const nesso::core::MappedCorpus &corpus, std::span<const size_t> ordinals) -> VerifiedIds
{
    std::map<std::uint32_t, std::map<RecordKey, size_t>> by_source;
    for (const size_t ordinal : ordinals)
    {
        const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
        by_source[line.source_index].emplace(RecordKey{line.line_number, line.array_element}, ordinal);
    }
    VerifiedIds verified;
    for (const auto &[source_index, wanted] : by_source)
    {
        VerifySource(corpus, corpus.Sources()[source_index], wanted, verified);
    }
    return verified;
}

void AnnotateTraceIds(const nesso::core::MappedCorpus &corpus, std::span<const size_t> ordinals,
                      std::span<TextMatch> matches)
{
    std::vector<size_t> marked;
    std::ranges::copy_if(ordinals, std::back_inserter(marked),
                         [&corpus](size_t ordinal) -> bool { return MayHaveTraceId(corpus, ordinal); });
    const VerifiedIds verified = VerifyLines(corpus, marked);
    for (size_t index = 0; index < matches.size(); ++index)
    {
        const auto found = verified.find(ordinals[index]);
        if (found != verified.end())
        {
            matches[index].trace_id = found->second.trace_id;
            matches[index].span_id = found->second.span_id;
        }
    }
}

static auto CorpusTraceLine(const nesso::core::MappedCorpus &corpus, size_t ordinal) -> TraceLine
{
    const nesso::core::CorpusLine &line = corpus.Lines()[ordinal];
    return {.ordinal = ordinal,
            .trace_id = {},
            .span_id = {},
            .time = std::nullopt,
            .source = corpus.Sources()[line.source_index].path,
            .line = line.line_number,
            .array_element = line.array_element,
            .text = std::string{line.stored_text.value_or(std::string_view{})}};
}

// A plain JSON line is not stored, so the message comes from the re-read.
static auto VerifiedTraceLine(const nesso::core::MappedCorpus &corpus, size_t ordinal, const LineIds &ids) -> TraceLine
{
    TraceLine line = CorpusTraceLine(corpus, ordinal);
    line.trace_id = ids.trace_id;
    line.span_id = ids.span_id;
    line.time = ids.time;
    if (!ids.text.empty())
    {
        line.text = ids.text;
    }
    return line;
}

auto FollowCorpusTraces(const nesso::core::MappedCorpus &corpus, std::span<const size_t> hits) -> TraceResults
{
    std::vector<size_t> marked;
    size_t kept = 0;
    for (size_t ordinal = 0; ordinal < corpus.Lines().size(); ++ordinal)
    {
        if (corpus.Lines()[ordinal].distinct_id != nesso::core::NO_DISTINCT)
        {
            ++kept;
        }
        if (MayHaveTraceId(corpus, ordinal))
        {
            marked.push_back(ordinal);
        }
    }
    const VerifiedIds verified = VerifyLines(corpus, marked);

    std::vector<TraceAnchor> anchors;
    anchors.reserve(hits.size());
    for (const size_t ordinal : hits)
    {
        const auto found = verified.find(ordinal);
        if (found != verified.end())
        {
            anchors.push_back({.trace_id = found->second.trace_id});
        }
        else
        {
            anchors.push_back({.trace_id = {}, .unavailable = MayHaveTraceId(corpus, ordinal)});
        }
    }

    std::vector<TraceLine> lines;
    std::vector<size_t> unverified;
    size_t with_trace = 0;
    for (const size_t ordinal : marked)
    {
        const auto found = verified.find(ordinal);
        if (found == verified.end())
        {
            unverified.push_back(ordinal);
            ++with_trace;
            continue;
        }
        if (found->second.trace_id.empty())
        {
            continue;
        }
        ++with_trace;
        lines.push_back(VerifiedTraceLine(corpus, ordinal, found->second));
    }
    // An unverified line joins each followed trace whose id is among its terms.
    std::map<std::string_view, std::vector<std::string>> followed;
    for (const TraceAnchor &anchor : anchors)
    {
        if (!anchor.trace_id.empty())
        {
            followed.try_emplace(anchor.trace_id, nesso::core::LexicalTerms(anchor.trace_id));
        }
    }
    for (const size_t ordinal : unverified)
    {
        for (const auto &[trace_id, terms] : followed)
        {
            if (!terms.empty() && LineHasTerms(corpus, ordinal, terms))
            {
                TraceLine line = CorpusTraceLine(corpus, ordinal);
                line.trace_id = trace_id;
                line.verified = false;
                lines.push_back(std::move(line));
            }
        }
    }
    return FollowTraces(anchors, lines, kept - with_trace);
}

} // namespace nesso::detail

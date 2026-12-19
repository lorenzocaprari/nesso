// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <core/bm25.hpp>
#include <core/heap_bytes.hpp>
#include <core/lexical_terms.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nesso::core
{

static auto FrequencyOf(std::span<const std::pair<std::uint32_t, std::uint32_t>> frequencies,
                        std::uint32_t term_id) noexcept -> std::uint32_t
{
    for (const auto &entry : frequencies)
    {
        if (entry.first == term_id)
        {
            return entry.second;
        }
    }
    return 0;
}

static auto IdfOf(std::size_t line_count, std::size_t document_frequency) noexcept -> double
{
    const double numerator = static_cast<double>(line_count - document_frequency) + 0.5;
    const double denominator = static_cast<double>(document_frequency) + 0.5;
    return std::log(1.0 + (numerator / denominator));
}

namespace
{
struct TermWeightInput
{
    std::uint32_t frequency = 0;
    std::uint32_t length = 0;
    double average_length = 0.0;
};
} // namespace

static auto TermWeight(const TermWeightInput &input) noexcept -> double
{
    const auto term_freq = static_cast<double>(input.frequency);
    const double norm = (1.0 - BM25_B) + (BM25_B * (static_cast<double>(input.length) / input.average_length));
    const double denominator = term_freq + (BM25_K1 * norm);
    return (term_freq * (BM25_K1 + 1.0)) / denominator;
}

static auto DistinctQueryTerms(std::span<const std::string_view> query) -> std::vector<std::string>
{
    std::vector<std::string> distinct;
    distinct.reserve(query.size());
    for (const std::string_view term : query)
    {
        distinct.emplace_back(term);
    }
    std::ranges::sort(distinct, TermByteLess);
    std::vector<std::string> unique_terms;
    unique_terms.reserve(distinct.size());
    for (std::string &term : distinct)
    {
        if (unique_terms.empty() || unique_terms.back() != term)
        {
            unique_terms.push_back(std::move(term));
        }
    }
    return unique_terms;
}

static auto DictionaryId(std::span<const std::string_view> dictionary, std::string_view term) noexcept
    -> std::optional<std::uint32_t>
{
    const auto found = std::ranges::lower_bound(dictionary, term, TermByteLess);
    if (found == dictionary.end() || *found != term)
    {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(found - dictionary.begin());
}

static auto ScoreLines(std::size_t line_count, std::size_t total_length,
                       std::span<const std::size_t> document_frequency, auto &&line_at,
                       std::span<const std::string_view> query, auto &&resolve_id) -> Bm25Result
{
    Bm25Result result{.scores = std::vector<double>(line_count, 0.0), .coverage = std::vector<double>(line_count, 0.0)};
    if (line_count == 0 || query.empty() || total_length == 0)
    {
        return result;
    }

    const double average_length = static_cast<double>(total_length) / static_cast<double>(line_count);
    const std::vector<std::string> distinct = DistinctQueryTerms(query);
    // Integer counts, divided once at the end, so coverage does not depend on
    // the order terms were visited.
    std::vector<std::uint32_t> matched(line_count, 0);

    for (const std::string &term : distinct)
    {
        const std::optional<std::uint32_t> term_id = resolve_id(term);
        if (!term_id)
        {
            continue;
        }
        const std::size_t doc_freq = document_frequency[*term_id];
        if (doc_freq == 0)
        {
            continue;
        }
        const double idf = IdfOf(line_count, doc_freq);
        for (std::size_t line = 0; line < line_count; ++line)
        {
            const auto [frequencies, length] = line_at(line);
            const std::uint32_t frequency = FrequencyOf(frequencies, *term_id);
            if (frequency == 0)
            {
                continue;
            }
            result.scores[line] +=
                idf * TermWeight({.frequency = frequency, .length = length, .average_length = average_length});
            ++matched[line];
        }
    }
    if (!distinct.empty())
    {
        const auto terms = static_cast<double>(distinct.size());
        for (std::size_t line = 0; line < line_count; ++line)
        {
            result.coverage[line] = static_cast<double>(matched[line]) / terms;
        }
    }
    return result;
}

auto Bm25Index::TermTable::Term(std::uint32_t term_id) const noexcept -> std::string_view
{
    const std::size_t begin = term_id == 0 ? 0 : ends_[term_id - 1];
    return std::string_view{bytes_}.substr(begin, ends_[term_id] - begin);
}

auto Bm25Index::TermTable::SlotOf(std::string_view term, std::size_t hash) const noexcept -> std::size_t
{
    const std::size_t mask = slots_.size() - 1;
    for (std::size_t slot = hash & mask;; slot = (slot + 1) & mask)
    {
        const std::uint32_t entry = slots_[slot];
        if (entry == 0 || (hashes_[entry - 1] == hash && Term(entry - 1) == term))
        {
            return slot;
        }
    }
}

void Bm25Index::TermTable::Grow()
{
    constexpr std::size_t first_slots = 64;
    slots_.assign(slots_.empty() ? first_slots : slots_.size() * 2, 0);
    const std::size_t mask = slots_.size() - 1;
    for (std::size_t term_id = 0; term_id < hashes_.size(); ++term_id)
    {
        std::size_t slot = hashes_[term_id] & mask;
        while (slots_[slot] != 0)
        {
            slot = (slot + 1) & mask;
        }
        slots_[slot] = static_cast<std::uint32_t>(term_id + 1);
    }
}

auto Bm25Index::TermTable::Find(std::string_view term) const noexcept -> std::optional<std::uint32_t>
{
    if (slots_.empty())
    {
        return std::nullopt;
    }
    const std::uint32_t entry = slots_[SlotOf(term, std::hash<std::string_view>{}(term))];
    if (entry == 0)
    {
        return std::nullopt;
    }
    return entry - 1;
}

auto Bm25Index::TermTable::Intern(std::string_view term) -> std::uint32_t
{
    // At most half the slots are used, so a probe ends soon.
    if ((hashes_.size() + 1) * 2 > slots_.size())
    {
        Grow();
    }
    const std::size_t hash = std::hash<std::string_view>{}(term);
    const std::size_t slot = SlotOf(term, hash);
    if (slots_[slot] != 0)
    {
        return slots_[slot] - 1;
    }
    const auto term_id = static_cast<std::uint32_t>(hashes_.size());
    bytes_.append(term);
    ends_.push_back(bytes_.size());
    hashes_.push_back(hash);
    slots_[slot] = term_id + 1;
    return term_id;
}

auto Bm25Index::InternTerm(std::string_view term) -> std::uint32_t
{
    const std::uint32_t term_id = terms_.Intern(term);
    if (term_id == document_frequency_.size())
    {
        document_frequency_.push_back(0);
    }
    return term_id;
}

void Bm25Index::FinishLine(std::size_t begin, std::uint32_t length)
{
    const auto line = std::span{postings_}.subspan(begin);
    std::ranges::sort(line, [](const auto &left, const auto &right) -> auto { return left.first < right.first; });
    for (const auto &[term_id, frequency] : line)
    {
        (void)frequency;
        if (term_id >= document_frequency_.size())
        {
            continue;
        }
        ++document_frequency_[term_id];
    }
    line_begin_.push_back(postings_.size());
    line_length_.push_back(length);
    total_length_ += length;
}

void Bm25Index::AddLine(std::span<const std::string_view> terms)
{
    std::unordered_map<std::string, std::size_t> counts;
    counts.reserve(terms.size());
    for (const std::string_view term : terms)
    {
        ++counts[std::string(term)];
    }

    const std::size_t begin = postings_.size();
    for (const auto &entry : counts)
    {
        postings_.emplace_back(InternTerm(entry.first), static_cast<std::uint32_t>(entry.second));
    }
    FinishLine(begin, static_cast<std::uint32_t>(terms.size()));
}

void Bm25Index::AddLineTerms(std::span<const std::string_view> terms)
{
    term_ids_.clear();
    for (const std::string_view term : terms)
    {
        term_ids_.push_back(InternTerm(term));
    }
    std::ranges::sort(term_ids_);
    const std::size_t begin = postings_.size();
    for (const std::uint32_t term_id : term_ids_)
    {
        if (postings_.size() > begin && postings_.back().first == term_id)
        {
            ++postings_.back().second;
            continue;
        }
        postings_.emplace_back(term_id, 1U);
    }
    FinishLine(begin, static_cast<std::uint32_t>(terms.size()));
}

void Bm25Index::AddLinePostings(std::span<const std::pair<std::uint32_t, std::uint32_t>> entries, std::uint32_t length)
{
    const std::size_t begin = postings_.size();
    postings_.insert(postings_.end(), entries.begin(), entries.end());
    FinishLine(begin, length);
}

auto Bm25Index::LineCount() const noexcept -> std::size_t { return line_length_.size(); }

auto Bm25Index::TermTable::ApproxBytes() const noexcept -> std::size_t
{
    return StringHeapBytes(bytes_) + VectorHeapBytes(ends_) + VectorHeapBytes(hashes_) + VectorHeapBytes(slots_);
}

auto Bm25Index::ApproxBytes() const noexcept -> std::size_t
{
    return terms_.ApproxBytes() + VectorHeapBytes(postings_) + VectorHeapBytes(line_begin_) +
           VectorHeapBytes(line_length_) + VectorHeapBytes(document_frequency_) + VectorHeapBytes(term_ids_);
}

auto Bm25Index::AverageLength() const noexcept -> double
{
    if (line_length_.empty())
    {
        return 0.0;
    }
    return static_cast<double>(total_length_) / static_cast<double>(line_length_.size());
}

auto Bm25Index::Scores(std::span<const std::string_view> query) const -> std::vector<double>
{
    return ScoresAndCoverage(query).scores;
}

auto Bm25Index::ScoresAndCoverage(std::span<const std::string_view> query) const -> Bm25Result
{
    const std::span<const std::pair<std::uint32_t, std::uint32_t>> postings{postings_};
    return ScoreLines(
        line_length_.size(), total_length_, document_frequency_,
        [this,
         postings](std::size_t line) -> std::pair<std::span<const std::pair<unsigned int, unsigned int>>, unsigned int>
        {
            const std::size_t begin = line_begin_[line];
            return std::pair{postings.subspan(begin, line_begin_[line + 1] - begin), line_length_[line]};
        },
        query, [this](std::string_view term) -> std::optional<std::uint32_t> { return terms_.Find(term); });
}

auto ScoresFromPostings(std::span<const std::string_view> dictionary, std::span<const Bm25LinePostings> lines,
                        std::span<const std::string_view> query) -> std::vector<double>
{
    return ScoresAndCoverageFromPostings(dictionary, lines, query).scores;
}

auto ScoresAndCoverageFromPostings(std::span<const std::string_view> dictionary,
                                   std::span<const Bm25LinePostings> lines, std::span<const std::string_view> query)
    -> Bm25Result
{
    std::vector<std::size_t> document_frequency(dictionary.size(), 0);
    std::size_t total_length = 0;
    for (const Bm25LinePostings &line : lines)
    {
        total_length += line.length;
        for (const auto &[term_id, frequency] : line.entries)
        {
            (void)frequency;
            if (term_id < document_frequency.size())
            {
                ++document_frequency[term_id];
            }
        }
    }
    return ScoreLines(
        lines.size(), total_length, document_frequency,
        [&lines](std::size_t line) -> std::pair<std::span<const std::pair<unsigned int, unsigned int>>, unsigned int>
        { return std::pair{lines[line].entries, lines[line].length}; }, query,
        [&dictionary](std::string_view term) -> std::optional<std::uint32_t>
        { return DictionaryId(dictionary, term); });
}

} // namespace nesso::core

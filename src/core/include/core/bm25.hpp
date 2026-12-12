// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef CORE_BM25_HPP
#define CORE_BM25_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nesso::core
{

/// Okapi BM25 `k1`.
inline constexpr double BM25_K1 = 1.5;

/// Okapi BM25 `b`.
inline constexpr double BM25_B = 0.75;

/// Policy-block value for these BM25 constants (`bm25=…`).
inline constexpr std::string_view BM25_POLICY{"k1:1.5,b:0.75"};

/// One line's postings for `ScoresFromPostings`: `|D|` and unique `(termId,
/// tf)`.
struct Bm25LinePostings
{
    std::uint32_t length = 0;
    std::span<const std::pair<std::uint32_t, std::uint32_t>> entries;
};

/// Per-line BM25 scores and query-term coverage, both in line order.
///
/// `coverage[i]` is the number of distinct query terms that occur in line `i`,
/// divided by the number of distinct query terms. A query term missing from
/// the corpus still counts in the divisor, so a line that matches one word of
/// a long description has low coverage. An empty query gives all zeros.
struct Bm25Result
{
    std::vector<double> scores;
    std::vector<double> coverage;
};

/// In-memory Okapi BM25 over lines.
///
/// `idf = ln(1 + (N - df + 0.5) / (df + 0.5))`, with `std::log`. `|D|` is the
/// number of tokens passed to `AddLine` for that line. `df` is the number of
/// lines that contain the term. `N` is `LineCount()`. `avgdl` is
/// `AverageLength()`.
///
/// `scores` sums in double over the distinct query terms in unsigned byte
/// order. A repeated query term counts once. A term present in no line adds
/// nothing. The returned vector has one score per line, in `AddLine` order.
/// It does not rank: equal scores stay equal, and a higher score does not move
/// toward the front. Breaking a tie by line ordinal is the caller's job.
///
/// Terms are interned once into a shared dictionary; each line keeps
/// `(termId, tf)` rows. Scoring starts no threads and does no parallel
/// reduction, so the scores do not depend on a thread count.
class Bm25Index
{
  public:
    /// Appends one line. Each token counts once toward `|D|` and toward that
    /// term's frequency. An empty span is a zero-length line and still counts in
    /// `N`.
    void AddLine(std::span<const std::string_view> terms);

    /// Appends one line from already-interned `(termId, tf)` rows. `termId`
    /// values index this index's dictionary from prior `AddLine` /
    /// `InternTerm` calls. `length` is `|D|` (token multiset size).
    void AddLinePostings(std::span<const std::pair<std::uint32_t, std::uint32_t>> entries, std::uint32_t length);

    /// Interns each term, counts repeats, and appends the line, as
    /// `AddLinePostings` would with those counts and `length = terms.size()`.
    /// Terms are interned in span order. Reuses buffers between calls, so it
    /// does not allocate per line once they have grown.
    void AddLineTerms(std::span<const std::string_view> terms);

    /// Interns `term` into the shared dictionary; returns its id.
    [[nodiscard]] auto InternTerm(std::string_view term) -> std::uint32_t;

    /// Lines added so far.
    [[nodiscard]] auto LineCount() const noexcept -> std::size_t;

    /// Mean `|D|`, or `0` when `LineCount()` is `0`.
    [[nodiscard]] auto AverageLength() const noexcept -> double;

    /// One score per added line, in insertion order.
    [[nodiscard]] auto Scores(std::span<const std::string_view> query) const -> std::vector<double>;

    /// `Scores` plus per-line query-term coverage (see `Bm25Result`).
    [[nodiscard]] auto ScoresAndCoverage(std::span<const std::string_view> query) const -> Bm25Result;

  private:
    /// Hashes a `std::string` key and a `std::string_view` probe alike, so a
    /// lookup does not build a string.
    struct TermHash
    {
        using is_transparent = void;
        [[nodiscard]] auto operator()(std::string_view term) const noexcept -> std::size_t
        {
            return std::hash<std::string_view>{}(term);
        }
    };

    /// Sorts the rows of the line being appended by term id and counts each
    /// term toward its document frequency.
    void FinishLine(std::size_t begin, std::uint32_t length);

    std::unordered_map<std::string, std::uint32_t, TermHash, std::equal_to<>> ids_;
    // Every line's unique `(termId, tf)` rows by rising term id, back to back.
    // Line `i` is `postings_[line_begin_[i], line_begin_[i + 1])`.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> postings_;
    std::vector<std::size_t> line_begin_{0};
    std::vector<std::uint32_t> line_length_;
    std::vector<std::size_t> document_frequency_;
    std::size_t total_length_ = 0;
    // Scratch for `AddLineTerms`.
    std::vector<std::uint32_t> term_ids_;
};

/// BM25 over mapped corpus postings. `dictionary` is sorted unique terms;
/// `lines[i].entries` use those ids. Does not copy the dictionary or postings.
/// Distinct query terms are scored in unsigned byte order, same formula as
/// `Bm25Index::scores`.
[[nodiscard]] auto ScoresFromPostings(std::span<const std::string_view> dictionary,
                                      std::span<const Bm25LinePostings> lines, std::span<const std::string_view> query)
    -> std::vector<double>;

/// `ScoresFromPostings` plus per-line query-term coverage (see `Bm25Result`).
[[nodiscard]] auto ScoresAndCoverageFromPostings(std::span<const std::string_view> dictionary,
                                                 std::span<const Bm25LinePostings> lines,
                                                 std::span<const std::string_view> query) -> Bm25Result;

} // namespace nesso::core

#endif // CORE_BM25_HPP

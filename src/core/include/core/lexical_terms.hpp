// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef CORE_LEXICAL_TERMS_HPP
#define CORE_LEXICAL_TERMS_HPP

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::core
{

/// Rule-set version recorded with these terms. `v1` is the rules below.
inline constexpr std::string_view LEXICAL_TERMS_VERSION{"v1"};

/// Terms of `text` under `LEXICAL_TERMS_VERSION`.
///
/// ASCII `A`-`Z` is lowercased. A term byte is an ASCII letter, an ASCII digit,
/// or any byte `>= 0x80`. Every other byte is a separator. The scan is written
/// out by hand and does not use `std::regex`.
///
/// CamelCase boundaries are decided on the original bytes, before lowercasing.
/// Lowercasing first would erase the boundary. Inside one run of term bytes, a
/// boundary falls before an ASCII uppercase letter that follows an ASCII
/// lowercase letter (`fooBar` -> `foo`, `bar`). An uppercase run is not split,
/// so `XMLParser` stays `xmlparser` and `IPv4` stays `ipv4`. Digits and bytes
/// `>= 0x80` do not open a boundary. A single leading capital (`Ab`) is not a
/// boundary. The unsplit run is not kept; only the pieces are.
///
/// A maximal sequence of two or more runs separated only by `-`, `_`, `.`, or
/// `:` is also kept as one compound term. The compound is that original span
/// with ASCII lowercased, and it is emitted after the pieces of the runs
/// (`blk_-123`, `10.0.0.1`). Any other separator ends the sequence.
///
/// Order is left to right. Duplicates are kept, one entry per occurrence, so
/// the result is a multiset: `a-a` is `a`, `a`, `a-a`.
[[nodiscard]] auto LexicalTerms(std::string_view text) -> std::vector<std::string>;

/// Reusable storage for `LexicalTermsInto`. One object kept across many calls
/// stops allocating once its buffers have grown to the longest line seen.
class LexicalTermScratch
{
  public:
    /// The terms of the last `LexicalTermsInto` call. The views point into
    /// this object and stay valid until the next call.
    [[nodiscard]] auto Terms() const noexcept -> std::span<const std::string_view>;

  private:
    friend auto LexicalTermsInto(std::string_view text, LexicalTermScratch &scratch)
        -> std::span<const std::string_view>;

    std::string bytes_;
    std::vector<std::pair<std::size_t, std::size_t>> spans_;
    std::vector<std::string_view> views_;
};

/// `LexicalTerms(text)` without a string per term: the same terms, in the same
/// order, as views into `scratch`. Clears what `scratch` held before.
auto LexicalTermsInto(std::string_view text, LexicalTermScratch &scratch) -> std::span<const std::string_view>;

/// Strict weak ordering on term bytes as unsigned values (not signed char).
[[nodiscard]] auto TermByteLess(std::string_view left, std::string_view right) noexcept -> bool;

} // namespace nesso::core

#endif // CORE_LEXICAL_TERMS_HPP

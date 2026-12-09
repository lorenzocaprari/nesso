// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_MCP_RENDER_HPP
#define NESSO_MCP_RENDER_HPP

#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace nesso::cli
{

/// What a `grep` or `search` tool call returns: one compact text block, or
/// one `--json` row per block.
enum class ResultFormat : std::uint8_t
{
    Text,
    Json,
};

/// `text` as one row line: every C0 control, DEL, C1 control (U+0080 to
/// U+009F), U+2028, and U+2029 becomes a space. `text` must be valid UTF-8;
/// other bytes are copied.
[[nodiscard]] auto OneLine(std::string_view text) -> std::string;

/// `score` with exactly two decimals, as a text row prints it. The digits are
/// the shortest round-trip form that `--json` prints, rounded half away from
/// zero, so 0.005 is `0.01` and 1.995 is `2.00`. A negative value gets `-`, a
/// positive one no `+`, and a value that rounds to zero is `0.00`, never
/// `-0.00`. Does not read the locale. A non-finite score prints as `to_chars`
/// writes it (`inf`, `-inf`, `nan`).
[[nodiscard]] auto FormatRowScore(float score) -> std::string;

/// Best hybrid score under which a compact text block ends with the
/// weak-match line. The raw score is compared, not the printed one.
inline constexpr float WEAK_MATCH_SCORE = 5.0F;

/// `Weak matches: best score <s> is under 5.00; try other words or overview.`
/// when the first (best) match of `results` was ranked in hybrid mode and its
/// raw score is below `WEAK_MATCH_SCORE`, with `<s>` its `FormatRowScore`.
/// Otherwise, including for dense and lexical matches and for no match, an
/// empty string.
[[nodiscard]] auto WeakMatchFooter(const TextResults &results) -> std::string;

/// The compact text block of `results.matches`, in rank order. A header line
/// `== <source>` comes before the first row and whenever a row's source
/// differs from the row above (compared as stored). Each row is
/// `<line>:<score>:<text>`, plus ` x<N>` when `group` is true and N, its
/// occurrences, is more than 1. When `group` is false and the row collapsed
/// identical text, ` x<N> also <lines>` names the repeat count and the other
/// line numbers (capped; `,...` when more were collapsed). `<score>` is
/// `FormatRowScore` of the `score`
/// the JSON row prints. Lines are joined by '\n', with no final newline, and no
/// match is an empty string. The text is `OneLine(PrintedText(text, values))`,
/// so it is the `text` of the JSON row on one line; the source is `OneLine` of
/// the source with invalid UTF-8 replaced by U+FFFD. No rank, mode, kind,
/// `trace_id`, or `span_id` is printed. A non-empty `WeakMatchFooter` is the
/// last line.
[[nodiscard]] auto RenderCompactRows(const TextResults &results, bool group, ValueDisplay values) -> std::string;

} // namespace nesso::cli

#endif // NESSO_MCP_RENDER_HPP

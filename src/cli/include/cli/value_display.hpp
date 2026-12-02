// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_VALUE_DISPLAY_HPP
#define NESSO_VALUE_DISPLAY_HPP

#include <cstdint>

namespace nesso::cli
{

/// How rows print the variable values of a line.
///
/// `Shown` prints the line, its trace and span ids, and the grouping key as
/// stored: today's output. `Masked` is privacy mode: `text` is
/// `nesso::parser::PrivacyMask` of the line, a printed `key` gets
/// `nesso::parser::MaskEmails`, and `trace_id` and `span_id` are left out.
/// Counts, ranks, scores, sources, and line numbers print in both.
enum class ValueDisplay : std::uint8_t
{
    Shown,
    Masked,
};

/// `Masked` when privacy is on and values were not asked for.
[[nodiscard]] constexpr auto ValueDisplayFor(bool privacy, bool reveal_values) noexcept -> ValueDisplay
{
    return privacy && !reveal_values ? ValueDisplay::Masked : ValueDisplay::Shown;
}

} // namespace nesso::cli

#endif // NESSO_VALUE_DISPLAY_HPP

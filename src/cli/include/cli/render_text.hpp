// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_RENDER_TEXT_HPP
#define NESSO_RENDER_TEXT_HPP

#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>
#include <nesso/overview.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace nesso::cli
{

/// Escapes control characters and invalid UTF-8 bytes for safe terminal output.
[[nodiscard]] auto EscapeTerminalControls(std::string_view text) -> std::string;

/// `Message(error)` with the stored and loaded values of a model mismatch
/// escaped by `EscapeTerminalControls`.
/// `field_option` names how the caller selects the JSON field.
[[nodiscard]] auto FormatErrorMessage(const Error &error, std::string_view field_option = "--json-field")
    -> std::string;

/// `Warning: source 'PATH' STATUS.`, where STATUS is `changed since indexing`,
/// `is missing`, or `could not be read`: the line for a source `search` could
/// not read again. PATH is the stored source path, not escaped.
[[nodiscard]] auto FormatStaleSource(const StaleSource &source) -> std::string;

/// One text row for `match`, without the newline: `[SOURCE:]line N[ (COUNT)]:
/// SCORE: TEXT`. The source prefix is printed for several sources, stdin, and
/// archive members. `--group` results add the count. Source and text are
/// escaped. `Masked` prints `PrivacyMask` of the text.
[[nodiscard]] auto FormatTextRow(const TextResults &results, const TextMatch &match,
                                 ValueDisplay values = ValueDisplay::Shown) -> std::string;

/// `trace ID (rank R):`, the line above a followed trace's rows. The id is
/// escaped.
[[nodiscard]] auto FormatTraceHeader(const FollowedTrace &trace) -> std::string;

/// `trace N (rank R):`, the privacy-mode header: `ordinal` (from 1) in place
/// of the trace id.
[[nodiscard]] auto FormatMaskedTraceHeader(const FollowedTrace &trace, std::size_t ordinal) -> std::string;

/// One row of a followed trace: `[SOURCE:]line N: TEXT`, with the source prefix
/// of `FormatTextRow` and no score. `Masked` prints `PrivacyMask` of the text.
[[nodiscard]] auto FormatTraceRow(const TextResults &results, const TraceRow &row,
                                  ValueDisplay values = ValueDisplay::Shown) -> std::string;

/// One `overview` row, without the newline: `SOURCE:line N (COUNT): TEXT`, or
/// `element N` for a JSON array slot. The source is always printed, so the row
/// cites its first line. Source and text are escaped. There is no score.
/// `Masked` prints `PrivacyMask` of the text, not the first line's values.
[[nodiscard]] auto FormatEventTypeRow(const EventTypeRow &row, ValueDisplay values = ValueDisplay::Shown)
    -> std::string;

} // namespace nesso::cli

#endif // NESSO_RENDER_TEXT_HPP

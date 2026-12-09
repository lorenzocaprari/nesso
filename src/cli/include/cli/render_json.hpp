// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_RENDER_JSON_HPP
#define NESSO_RENDER_JSON_HPP

#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>
#include <nesso/overview.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace nesso::cli
{

/// One JSON Lines object. Keys, in order: schema_version, rank, source, kind,
/// line, score, text, occurrences, mode, dense, lexical, then `trace_id` and
/// `span_id` when present, then `repeats` and `also_lines` when identical text
/// was collapsed (`repeats` > 1). `also_lines` is capped.
/// `span_id` only when the line has them. `schema_version` is 2.
/// `score` is the shortest round-trip form of the float, independent of locale.
/// `dense` and `lexical` are null when not computed. Invalid UTF-8 in `source`
/// and `text` becomes U+FFFD. `Masked` prints `PrivacyMask` of `text` and
/// leaves out `trace_id` and `span_id`. `repeats` and `also_lines` are still
/// added when `repeats` > 1.
[[nodiscard]] auto RenderMatchJson(const TextMatch &match, std::size_t rank, ValueDisplay values = ValueDisplay::Shown)
    -> std::string;

/// `RenderMatchJson` with `,"final":false,"refresh":N` before the closing
/// brace. `refresh` counts provisional updates from 1. Final records have no
/// `final` key.
[[nodiscard]] auto RenderProvisionalMatchJson(const TextMatch &match, std::size_t rank, std::size_t refresh,
                                              ValueDisplay values = ValueDisplay::Shown) -> std::string;

/// One followed-trace JSON Lines object, for row `position` (from 1) of the
/// `ordinal`-th trace (from 1). Keys, in order: schema_version, record, trace,
/// rank, position, source, kind, line, text, trace_id, span_id. `record` is
/// `trace_line` and `span_id` is null when the line has none. `Masked` prints
/// `PrivacyMask` of `text` and leaves out `trace_id` and `span_id`, so the keys
/// end at `text`; `trace` and `position` still place the row.
[[nodiscard]] auto RenderTraceLineJson(const FollowedTrace &trace, std::size_t ordinal, std::size_t position,
                                       ValueDisplay values = ValueDisplay::Shown) -> std::string;

/// The text a JSON row prints, before escaping: `PrivacyMask` of `text` under
/// `Masked`, then invalid UTF-8 replaced by U+FFFD, as in `RenderMatchJson`.
/// The result is valid UTF-8, so it can be cut on any code point.
[[nodiscard]] auto PrintedText(std::string_view text, ValueDisplay values) -> std::string;

/// One `overview` JSON Lines object. Keys, in order: schema_version, record,
/// rank, count, source, kind, line, text, key, first_seen, last_seen, lines,
/// types. `schema_version` is 2, shared with match records, and `record` is
/// `event_type`. `lines` and `types` are the totals of `results`. Invalid UTF-8
/// in `source`, `text`, and `key` becomes U+FFFD. `Masked` prints `PrivacyMask`
/// of `text` and `MaskEmails` of `key`, which are then the same string.
[[nodiscard]] auto RenderEventTypeJson(const OverviewResults &results, const EventTypeRow &row, std::size_t rank,
                                       ValueDisplay values = ValueDisplay::Shown) -> std::string;

/// The `overview` MCP result: one JSON object of at most `max_bytes` UTF-8
/// bytes. Keys, in order: schema_version (2), record (`overview`), by (`rare`
/// or `new`, from `order`), lines, types, source when every row of `results`
/// has the same source, rows, omitted, truncated. Each row has, in order:
/// rank, count, first_seen, last_seen, source when the rows of `results` do
/// not share one, line, text. There is no `kind` and no `key`. `text` is the
/// first line of the type, `PrivacyMask`ed under `Masked`, and invalid UTF-8
/// in `source` and `text` becomes U+FFFD.
///
/// Rows of `results` are added in order. When the next one would pass
/// `max_bytes`, its `text` is cut on a code point, never inside an escape, to
/// the longest prefix that fits and is shorter than the whole text. If it does
/// not fit with an empty `text`, it is left out. Either way no later row is
/// added and `truncated` is true. A shared `source` counts toward the first
/// row and is printed only with it. `omitted` is `results.types` minus the
/// rows printed. Only an object with no row can be longer than `max_bytes`.
[[nodiscard]] auto RenderOverviewJson(const OverviewResults &results, EventOrder order, ValueDisplay values,
                                      std::size_t max_bytes) -> std::string;

} // namespace nesso::cli

#endif // NESSO_RENDER_JSON_HPP

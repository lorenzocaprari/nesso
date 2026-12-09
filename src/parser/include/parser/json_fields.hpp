// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_JSON_FIELDS_HPP
#define PARSER_JSON_FIELDS_HPP

#include <parser/line_header.hpp>

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <string_view>

namespace nesso::parser
{

/// Strings a record names for the `HeaderFields` slots.
///
/// `ReadJsonHeaderFields` fills `time`, `host`, `level`, and `process` from
/// top-level strings of a JSON object: a slot is empty when that key is missing,
/// not a string, or an empty string, and nested keys, numbers, booleans, null,
/// and arrays do not fill it. An export format fills the slots from its own
/// fields (`record_formats.hpp`). `ReadHeaderFields` does not read these. `ApplyJsonHeaderFields` points a
/// non-empty slot at this storage, which must outlive the views.
struct JsonHeaderFields
{
    // The brace lets a partial aggregate compile under -Wmissing-field-initializers.
    // NOLINTBEGIN(readability-redundant-member-init)
    std::string time{};
    std::string host{};
    std::string level{};
    std::string process{};
    std::string service{};
    std::string trace_id{};
    std::string span_id{};
    // NOLINTEND(readability-redundant-member-init)
};

/// Lexical bag of one JSON object. `field_text` is the kept `--json-field`
/// string (already truncated). It is emitted first as `field` then
/// `field_text`. Every other key follows in byte order. A nested object uses
/// `parent.child`. An array repeats that path and adds no index. A string,
/// number, or boolean contributes the path and the value. A number or boolean
/// uses `nlohmann::json::dump` (shortest JSON decimal, `true`, or `false`).
/// Null is omitted. Not an object: empty.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): field name, then the kept field text.
[[nodiscard]] auto FlattenJsonLexicalText(const nlohmann::json &document, std::string_view json_field,
                                          std::string_view field_text) -> std::string;

/// Copies header slots from a JSON object that is not an export record.
///
/// `time`, `host`, `level`, and `process` are the top-level strings of those
/// names. `level` also accepts `severity` and `severityText`. `service` accepts
/// `service`, `service.name`, and `serviceName`, then the same name in
/// `attributes` or `resource.attributes` (a string map or an OpenTelemetry
/// key/value array). `trace_id` and `span_id` accept those names and
/// `traceId`/`traceID` and `spanId`/`spanID`, including under `attributes`.
/// An empty string or an all-zero id fills nothing. Nested keys other than
/// those, numbers, booleans, null, and arrays do not fill a slot.
[[nodiscard]] auto ReadJsonHeaderFields(const nlohmann::json &document) -> JsonHeaderFields;

/// Replaces each `HeaderFields` view whose JSON string is non-empty.
/// Does not cut the line and does not read a level token inside the message.
void ApplyJsonHeaderFields(HeaderFields &fields, const JsonHeaderFields &json) noexcept;

} // namespace nesso::parser

#endif // PARSER_JSON_FIELDS_HPP

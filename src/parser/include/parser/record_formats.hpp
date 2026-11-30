// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_RECORD_FORMATS_HPP
#define PARSER_RECORD_FORMATS_HPP

#include <parser/json_fields.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <istream>
#include <optional>
#include <string>
#include <string_view>

namespace nesso::parser
{

/// An export format recognized from the content of a source's first record.
enum class RecordFormat : uint8_t
{
    None,
    OtelJson,
    DockerJson,
    JournalJson,
    JournalExport,
    Cri
};

/// Bytes read from the start of a source to recognize a journald export record.
inline constexpr std::size_t FORMAT_PROBE_BYTES = 65536;

/// True when the first record of `prefix` (after any blank lines, up to the next
/// one) is a
/// `journalctl -o export` record: every field is `NAME=value`, or `NAME`
/// followed by a little-endian 64-bit size, the data, and a newline, with names
/// of `A-Z`, `0-9`, and `_`, and one field is `__CURSOR=` or
/// `__REALTIME_TIMESTAMP=`. A record cut off by the end of `prefix` counts.
[[nodiscard]] auto IsJournalExportRecord(std::string_view prefix) noexcept -> bool;

/// The payload of a Kubernetes CRI log line,
/// `YYYY-MM-DDTHH:MM:SS[.fraction](Z|+HH:MM) (stdout|stderr) (F|P) payload`,
/// as a suffix of `line`. Empty when `line` is not one.
[[nodiscard]] auto ParseCriLine(std::string_view line) noexcept -> std::optional<std::string_view>;

/// The format `object` belongs to: an OpenTelemetry Collector `resourceLogs`
/// array, a Docker json-file record (string `log`, `stream`, and `time`), or a
/// `journalctl -o json` record (`__CURSOR` and `__REALTIME_TIMESTAMP`).
[[nodiscard]] auto DetectJsonObjectFormat(const nlohmann::json &object) -> RecordFormat;

/// The format of one line, from a JSON object or the CRI grammar. Journald
/// export is a multi-line record: see `IsJournalExportRecord`.
[[nodiscard]] auto DetectLineFormat(std::string_view line) -> RecordFormat;

/// One message taken from a JSON record.
struct FormatRecord
{
    /// Empty when the record has no string message.
    std::optional<std::string> text;
    /// The record's other fields, for BM25.
    nlohmann::json fields;
    /// Name the message is listed under in the BM25 text.
    std::string_view field;
    /// Header slots the record names.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    JsonHeaderFields headers{};
};

/// Header slots of a journald record, from a JSON or an export one: `host` is
/// `_HOSTNAME`, `process` is `SYSLOG_IDENTIFIER`, `service` is `_SYSTEMD_UNIT`
/// or else `SYSLOG_IDENTIFIER`, `level` names the `PRIORITY` digit 0 to 7, and
/// `time` is `__REALTIME_TIMESTAMP`. Only non-empty strings count, so a
/// repeated field (an array) does not fill a slot.
[[nodiscard]] auto ReadJournalHeaderFields(const nlohmann::json &fields) -> JsonHeaderFields;

/// Visits the messages `object` holds under `format`. An OpenTelemetry object
/// can hold several log records. False, with no visit, when `object` is not a
/// record of `format`.
[[nodiscard]] auto ForEachJsonRecord(const nlohmann::json &object, RecordFormat format,
                                     const std::function<void(FormatRecord)> &visit) -> bool;

/// One record of a journald export stream.
struct JournalExportRecord
{
    /// Field name to value. A repeated name is an array. A value that holds a
    /// NUL byte or is not UTF-8 is left out.
    nlohmann::json fields;
    /// The first `MESSAGE` value, when the record has one.
    std::optional<std::string> message;
    /// A field is not well formed, the record ends inside a binary field, or
    /// `MESSAGE` holds a NUL byte.
    bool malformed = false;
    uint64_t line_number = 0;
    uint64_t byte_offset = 0;
    uint64_t byte_length = 0;
};

/// Where a journald export read stands. Start from the default value.
struct JournalExportCursor
{
    uint64_t newlines = 0;
    uint64_t byte_offset = 0;
    /// The last byte read was a newline.
    bool newline_last = false;
};

/// Reads the next record. Blank lines between records are skipped. False at the
/// end of the stream, and on a read error, including one inside a record.
[[nodiscard]] auto ReadJournalExportRecord(std::istream &input, JournalExportCursor &cursor,
                                           JournalExportRecord &record) -> bool;

} // namespace nesso::parser

#endif // PARSER_RECORD_FORMATS_HPP

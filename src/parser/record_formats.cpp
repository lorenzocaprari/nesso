// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <parser/record_formats.hpp>

#include <parser/json_fields.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ios>
#include <istream>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::parser
{

static constexpr std::size_t BINARY_SIZE_BYTES = 8;

static auto IsDigit(char character) noexcept -> bool { return character >= '0' && character <= '9'; }

static auto IsFieldName(std::string_view name) noexcept -> bool
{
    return !name.empty() &&
           std::ranges::all_of(
               name, [](char character) -> bool
               { return IsDigit(character) || character == '_' || (character >= 'A' && character <= 'Z'); });
}

static auto DecodeSize(std::string_view bytes) noexcept -> uint64_t
{
    uint64_t size = 0;
    for (std::size_t index = BINARY_SIZE_BYTES; index > 0; --index)
    {
        size = (size << 8U) | static_cast<unsigned char>(bytes[index - 1]);
    }
    return size;
}

// Moves `position` past the size, data, and newline of a binary field. False
// when the data is not followed by a newline. A field cut off by the end of
// `bytes` moves to the end.
static auto SkipBinaryValue(std::string_view bytes, std::size_t &position) noexcept -> bool
{
    if (bytes.size() - position < BINARY_SIZE_BYTES)
    {
        position = bytes.size();
        return true;
    }
    const uint64_t size = DecodeSize(bytes.substr(position));
    position += BINARY_SIZE_BYTES;
    if (size >= bytes.size() - position)
    {
        position = bytes.size();
        return true;
    }
    position += static_cast<std::size_t>(size);
    if (bytes[position] != '\n')
    {
        return false;
    }
    ++position;
    return true;
}

auto IsJournalExportRecord(std::string_view prefix) noexcept -> bool
{
    bool identified = false;
    // Blank lines before the first record are separators, as between records.
    std::size_t position = std::min(prefix.find_first_not_of('\n'), prefix.size());
    while (position < prefix.size())
    {
        const std::size_t newline = prefix.find('\n', position);
        const bool cut = newline == std::string_view::npos;
        const std::string_view line = prefix.substr(position, cut ? std::string_view::npos : newline - position);
        if (line.empty())
        {
            break;
        }
        const std::size_t equals = line.find('=');
        const std::string_view name = line.substr(0, equals);
        if (!IsFieldName(name))
        {
            return false;
        }
        const bool textual = equals != std::string_view::npos;
        identified = identified || (textual && (name == "__CURSOR" || name == "__REALTIME_TIMESTAMP"));
        if (cut)
        {
            break;
        }
        position = newline + 1;
        if (!textual && !SkipBinaryValue(prefix, position))
        {
            return false;
        }
    }
    return identified;
}

// Consumes `count` digits at `position`.
static auto TakeDigits(std::string_view line, std::size_t &position, std::size_t count) noexcept -> bool
{
    for (std::size_t taken = 0; taken < count; ++taken, ++position)
    {
        if (position >= line.size() || !IsDigit(line[position]))
        {
            return false;
        }
    }
    return true;
}

static auto TakeCharacter(std::string_view line, std::size_t &position, char expected) noexcept -> bool
{
    if (position >= line.size() || line[position] != expected)
    {
        return false;
    }
    ++position;
    return true;
}

static auto TakeDateTime(std::string_view line, std::size_t &position) noexcept -> bool
{
    return TakeDigits(line, position, 4) && TakeCharacter(line, position, '-') && TakeDigits(line, position, 2) &&
           TakeCharacter(line, position, '-') && TakeDigits(line, position, 2) && TakeCharacter(line, position, 'T') &&
           TakeDigits(line, position, 2) && TakeCharacter(line, position, ':') && TakeDigits(line, position, 2) &&
           TakeCharacter(line, position, ':') && TakeDigits(line, position, 2);
}

static auto TakeFraction(std::string_view line, std::size_t &position) noexcept -> bool
{
    if (!TakeCharacter(line, position, '.'))
    {
        return true;
    }
    std::size_t digits = 0;
    while (position < line.size() && IsDigit(line[position]))
    {
        ++position;
        ++digits;
    }
    return digits >= 1 && digits <= 9;
}

static auto TakeZone(std::string_view line, std::size_t &position) noexcept -> bool
{
    if (TakeCharacter(line, position, 'Z'))
    {
        return true;
    }
    if (!TakeCharacter(line, position, '+') && !TakeCharacter(line, position, '-'))
    {
        return false;
    }
    return TakeDigits(line, position, 2) && TakeCharacter(line, position, ':') && TakeDigits(line, position, 2);
}

auto ParseCriLine(std::string_view line) noexcept -> std::optional<std::string_view>
{
    std::size_t position = 0;
    if (!TakeDateTime(line, position) || !TakeFraction(line, position) || !TakeZone(line, position))
    {
        return std::nullopt;
    }
    std::string_view rest = line.substr(position);
    if (!rest.starts_with(" stdout ") && !rest.starts_with(" stderr "))
    {
        return std::nullopt;
    }
    rest.remove_prefix(std::string_view{" stdout "}.size());
    if (!rest.starts_with("F ") && !rest.starts_with("P "))
    {
        return std::nullopt;
    }
    rest.remove_prefix(2);
    return rest;
}

static auto HasString(const nlohmann::json &object, const char *key) -> bool
{
    const auto found = object.find(key);
    return found != object.end() && found->is_string();
}

static auto HasArray(const nlohmann::json &object, const char *key) -> bool
{
    const auto found = object.find(key);
    return found != object.end() && found->is_array();
}

auto DetectJsonObjectFormat(const nlohmann::json &object) -> RecordFormat
{
    if (!object.is_object())
    {
        return RecordFormat::None;
    }
    if (HasArray(object, "resourceLogs"))
    {
        return RecordFormat::OtelJson;
    }
    if (HasString(object, "log") && HasString(object, "stream") && HasString(object, "time"))
    {
        return RecordFormat::DockerJson;
    }
    if (object.contains("__CURSOR") && object.contains("__REALTIME_TIMESTAMP"))
    {
        return RecordFormat::JournalJson;
    }
    return RecordFormat::None;
}

auto DetectLineFormat(std::string_view line) -> RecordFormat
{
    // The JSON parser also skips a UTF-8 byte order mark and this whitespace.
    std::string_view json = line;
    if (json.starts_with("\xEF\xBB\xBF"))
    {
        json.remove_prefix(3);
    }
    const std::size_t start = json.find_first_not_of(" \t\n\r");
    if (start != std::string_view::npos && json[start] == '{')
    {
        // A line that does not parse is a discarded value, which is no format.
        return DetectJsonObjectFormat(nlohmann::json::parse(line, nullptr, false));
    }
    return ParseCriLine(line) ? RecordFormat::Cri : RecordFormat::None;
}

static auto StringMember(const nlohmann::json &object, const char *key) -> std::optional<std::string>
{
    if (!object.is_object())
    {
        return std::nullopt;
    }
    const auto found = object.find(key);
    if (found == object.end() || !found->is_string())
    {
        return std::nullopt;
    }
    return found->get<std::string>();
}

namespace
{
// `resource` and `scope` belong to the enclosing OpenTelemetry arrays and are
// repeated for each of their records. Null when the array element has none.
struct OtelContext
{
    nlohmann::json resource;
    nlohmann::json scope;
};
} // namespace

static auto NonEmptyString(const nlohmann::json &object, const char *key) -> std::string
{
    return StringMember(object, key).value_or(std::string{});
}

// The scalar an OpenTelemetry `AnyValue` holds, or the value itself for an
// array, a key-value list, bytes, or another shape.
static auto AnyValueScalar(const nlohmann::json &value) -> nlohmann::json
{
    if (value.is_object() && value.size() == 1)
    {
        for (const char *key : {"stringValue", "intValue", "doubleValue", "boolValue"})
        {
            const auto found = value.find(key);
            if (found != value.end() && found->is_primitive())
            {
                return *found;
            }
        }
    }
    return value;
}

// A second value under one name makes an array, which BM25 reads under the
// same path.
static void AddNamed(nlohmann::json &fields, const std::string &name, nlohmann::json value)
{
    const auto found = fields.find(name);
    if (found == fields.end())
    {
        fields[name] = std::move(value);
        return;
    }
    if (!found->is_array())
    {
        *found = nlohmann::json::array({std::move(*found)});
    }
    found->push_back(std::move(value));
}

using NamedValues = std::vector<std::pair<std::string, nlohmann::json>>;

// Moves each `{"key", "value"}` entry of `owner.attributes` to `hoisted`,
// so BM25 sees `service.name checkout`. Other entries stay where they are.
static void HoistAttributes(nlohmann::json &owner, NamedValues &hoisted)
{
    if (!owner.is_object() || !HasArray(owner, "attributes"))
    {
        return;
    }
    nlohmann::json rest = nlohmann::json::array();
    for (const auto &entry : owner.at("attributes"))
    {
        const std::string name = entry.is_object() ? NonEmptyString(entry, "key") : std::string{};
        if (name.empty())
        {
            rest.push_back(entry);
            continue;
        }
        const auto value = entry.find("value");
        // `body` is the message's own name, which the flattening skips.
        hoisted.emplace_back(name == "body" ? std::string{"attributes.body"} : name,
                             value == entry.end() ? nlohmann::json{} : AnyValueScalar(*value));
    }
    if (rest.empty())
    {
        owner.erase("attributes");
        return;
    }
    owner["attributes"] = std::move(rest);
}

// The string value of attribute `name`, empty when absent or not a string.
static auto AttributeString(const nlohmann::json &owner, std::string_view name) -> std::string
{
    if (!owner.is_object() || !HasArray(owner, "attributes"))
    {
        return {};
    }
    for (const auto &entry : owner.at("attributes"))
    {
        if (!entry.is_object() || NonEmptyString(entry, "key") != name)
        {
            continue;
        }
        const auto value = entry.find("value");
        if (value != entry.end())
        {
            std::string text = NonEmptyString(*value, "stringValue");
            if (!text.empty())
            {
                return text;
            }
        }
    }
    return {};
}

// A trace or span id. Empty, and all zeros (the W3C invalid id), are absent.
static auto OtelId(const nlohmann::json &log_record, const char *key) -> std::string
{
    std::string value = NonEmptyString(log_record, key);
    if (value.find_first_not_of('0') == std::string::npos)
    {
        return {};
    }
    return value;
}

static auto SeverityName(const nlohmann::json &log_record) -> std::string
{
    std::string text = NonEmptyString(log_record, "severityText");
    if (!text.empty())
    {
        return text;
    }
    const auto number = log_record.find("severityNumber");
    if (number == log_record.end() || !number->is_number_integer())
    {
        return {};
    }
    // Each severity covers four numbers, from TRACE at 1 to FATAL at 24.
    static constexpr std::array<std::string_view, 6> NAMES{"TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"};
    static constexpr int64_t PER_NAME = 4;
    const auto value = number->get<int64_t>();
    if (value < 1 || value > static_cast<int64_t>(NAMES.size()) * PER_NAME)
    {
        return {};
    }
    return std::string{NAMES.at(static_cast<std::size_t>((value - 1) / PER_NAME))};
}

// Nanoseconds as a decimal string. OTLP JSON writes a string, and a number is
// also accepted. 0 means unknown.
static auto OtelNanos(const nlohmann::json &log_record, const char *key) -> std::string
{
    const auto found = log_record.find(key);
    if (found == log_record.end())
    {
        return {};
    }
    std::string text;
    if (found->is_string())
    {
        text = found->get<std::string>();
    }
    else if (found->is_number_unsigned())
    {
        text = found->dump();
    }
    if (!std::ranges::all_of(text, IsDigit) || text.find_first_not_of('0') == std::string::npos)
    {
        return {};
    }
    return text;
}

static auto OtelHeaders(const nlohmann::json &log_record, const OtelContext &context) -> JsonHeaderFields
{
    JsonHeaderFields headers;
    headers.service = AttributeString(context.resource, "service.name");
    headers.host = AttributeString(context.resource, "host.name");
    if (!log_record.is_object())
    {
        return headers;
    }
    headers.level = SeverityName(log_record);
    headers.trace_id = OtelId(log_record, "traceId");
    headers.span_id = OtelId(log_record, "spanId");
    headers.time = OtelNanos(log_record, "timeUnixNano");
    if (headers.time.empty())
    {
        headers.time = OtelNanos(log_record, "observedTimeUnixNano");
    }
    return headers;
}

// The BM25 shape of one log record's fields: attributes under their own names,
// and `trace_id` / `span_id`.
static void ShapeOtelFields(nlohmann::json &fields, const JsonHeaderFields &headers)
{
    NamedValues hoisted;
    HoistAttributes(fields, hoisted);
    for (const char *owner : {"resource", "scope"})
    {
        const auto found = fields.find(owner);
        if (found == fields.end())
        {
            continue;
        }
        HoistAttributes(*found, hoisted);
        if (found->is_object() && found->empty())
        {
            fields.erase(owner);
        }
    }
    fields.erase("traceId");
    fields.erase("spanId");
    if (!headers.trace_id.empty())
    {
        hoisted.emplace_back("trace_id", headers.trace_id);
    }
    if (!headers.span_id.empty())
    {
        hoisted.emplace_back("span_id", headers.span_id);
    }
    for (auto &[name, value] : hoisted)
    {
        AddNamed(fields, name, std::move(value));
    }
}

static auto OtelRecord(const nlohmann::json &log_record, const OtelContext &context) -> FormatRecord
{
    FormatRecord record{.text = std::nullopt, .fields = nlohmann::json::object(), .field = "body"};
    if (log_record.is_object())
    {
        record.fields = log_record;
        const auto body = log_record.find("body");
        if (body != log_record.end())
        {
            record.text = StringMember(*body, "stringValue");
        }
        record.fields.erase("body");
    }
    if (!context.resource.is_null())
    {
        record.fields["resource"] = context.resource;
    }
    if (!context.scope.is_null())
    {
        record.fields["scope"] = context.scope;
    }
    record.headers = OtelHeaders(log_record, context);
    ShapeOtelFields(record.fields, record.headers);
    return record;
}

static auto Member(const nlohmann::json &object, const char *key) -> nlohmann::json
{
    if (!object.is_object())
    {
        return {};
    }
    const auto found = object.find(key);
    return found == object.end() ? nlohmann::json{} : *found;
}

static auto ForEachOtelRecord(const nlohmann::json &object, const std::function<void(FormatRecord)> &visit) -> bool
{
    bool visited = false;
    for (const auto &resource_logs : object.at("resourceLogs"))
    {
        if (!resource_logs.is_object() || !HasArray(resource_logs, "scopeLogs"))
        {
            continue;
        }
        OtelContext context{.resource = Member(resource_logs, "resource"), .scope = {}};
        for (const auto &scope_logs : resource_logs.at("scopeLogs"))
        {
            if (!scope_logs.is_object() || !HasArray(scope_logs, "logRecords"))
            {
                continue;
            }
            context.scope = Member(scope_logs, "scope");
            for (const auto &log_record : scope_logs.at("logRecords"))
            {
                visited = true;
                visit(OtelRecord(log_record, context));
            }
        }
    }
    return visited;
}

auto ReadJournalHeaderFields(const nlohmann::json &fields) -> JsonHeaderFields
{
    static constexpr std::array<std::string_view, 8> PRIORITIES{"EMERG",   "ALERT",  "CRIT", "ERR",
                                                                "WARNING", "NOTICE", "INFO", "DEBUG"};
    JsonHeaderFields headers;
    headers.host = NonEmptyString(fields, "_HOSTNAME");
    headers.process = NonEmptyString(fields, "SYSLOG_IDENTIFIER");
    headers.service = NonEmptyString(fields, "_SYSTEMD_UNIT");
    if (headers.service.empty())
    {
        headers.service = headers.process;
    }
    const std::string priority = NonEmptyString(fields, "PRIORITY");
    if (priority.size() == 1 && priority.front() >= '0' && priority.front() <= '7')
    {
        headers.level = PRIORITIES.at(static_cast<std::size_t>(priority.front() - '0'));
    }
    headers.time = NonEmptyString(fields, "__REALTIME_TIMESTAMP");
    return headers;
}

auto ForEachJsonRecord(const nlohmann::json &object, RecordFormat format,
                       const std::function<void(FormatRecord)> &visit) -> bool
{
    if (format == RecordFormat::None || DetectJsonObjectFormat(object) != format)
    {
        return false;
    }
    if (format == RecordFormat::OtelJson)
    {
        return ForEachOtelRecord(object, visit);
    }
    const bool docker = format == RecordFormat::DockerJson;
    const char *field = docker ? "log" : "MESSAGE";
    FormatRecord record{.text = StringMember(object, field), .fields = object, .field = field};
    if (docker)
    {
        record.headers.time = NonEmptyString(object, "time");
    }
    else
    {
        record.headers = ReadJournalHeaderFields(object);
    }
    // The Docker daemon keeps the newline that ended the container's line.
    if (docker && record.text && record.text->ends_with('\n'))
    {
        record.text->pop_back();
        if (record.text->ends_with('\r'))
        {
            record.text->pop_back();
        }
    }
    visit(std::move(record));
    return true;
}

// A value BM25 can index: no NUL byte, and UTF-8.
static auto IsIndexable(const std::string &value) -> bool
{
    if (value.contains('\0'))
    {
        return false;
    }
    try
    {
        static_cast<void>(nlohmann::json(value).dump());
    }
    catch (const nlohmann::json::type_error &)
    {
        return false;
    }
    return true;
}

static void AddField(JournalExportRecord &record, const std::string &name, std::string value)
{
    if (name == "MESSAGE")
    {
        // Any MESSAGE with a NUL byte makes the record malformed; the first one
        // is the message.
        record.malformed = record.malformed || value.contains('\0');
        if (!record.message)
        {
            record.message = value;
        }
    }
    if (!IsIndexable(value))
    {
        return;
    }
    const auto found = record.fields.find(name);
    if (found == record.fields.end())
    {
        record.fields[name] = std::move(value);
        return;
    }
    if (!found->is_array())
    {
        *found = nlohmann::json::array({std::move(*found)});
    }
    found->push_back(std::move(value));
}

// Reads exactly `size` bytes in pieces, so a size past the end of the stream
// does not allocate it.
static auto ReadBytes(std::istream &input, uint64_t size, std::string &out, JournalExportCursor &cursor) -> bool
{
    std::array<char, 4096> buffer{};
    while (size > 0)
    {
        const auto wanted = static_cast<std::streamsize>(std::min<uint64_t>(size, buffer.size()));
        input.read(buffer.data(), wanted);
        const std::streamsize got = input.gcount();
        const std::string_view piece{buffer.data(), static_cast<std::size_t>(got)};
        out.append(piece);
        cursor.byte_offset += piece.size();
        cursor.newlines += static_cast<uint64_t>(std::ranges::count(piece, '\n'));
        cursor.newline_last = piece.ends_with('\n');
        if (got != wanted)
        {
            return false;
        }
        size -= static_cast<uint64_t>(got);
    }
    return true;
}

static auto ReadBinaryValue(std::istream &input, std::string &value, JournalExportCursor &cursor) -> bool
{
    std::string size_bytes;
    if (!ReadBytes(input, BINARY_SIZE_BYTES, size_bytes, cursor) ||
        !ReadBytes(input, DecodeSize(size_bytes), value, cursor))
    {
        return false;
    }
    std::string terminator;
    return ReadBytes(input, 1, terminator, cursor) && terminator == "\n";
}

// Reads the field that `line` starts. `line` is not blank.
static void ReadField(std::istream &input, const std::string &line, JournalExportCursor &cursor,
                      JournalExportRecord &record)
{
    const std::size_t equals = line.find('=');
    const std::string name = line.substr(0, equals);
    if (!IsFieldName(name))
    {
        record.malformed = true;
        return;
    }
    if (equals != std::string::npos)
    {
        AddField(record, name, line.substr(equals + 1));
        return;
    }
    std::string value;
    if (!ReadBinaryValue(input, value, cursor))
    {
        record.malformed = true;
        return;
    }
    AddField(record, name, std::move(value));
}

auto ReadJournalExportRecord(std::istream &input, JournalExportCursor &cursor, JournalExportRecord &record) -> bool
{
    record = JournalExportRecord{.fields = nlohmann::json::object(), .message = std::nullopt};
    bool started = false;
    std::string line;
    while (true)
    {
        const uint64_t start = cursor.byte_offset;
        const uint64_t newlines = cursor.newlines;
        if (!std::getline(input, line))
        {
            // A read error drops the record it cut off.
            return started && !input.bad();
        }
        const bool terminated = !input.eof();
        cursor.byte_offset += line.size() + (terminated ? 1U : 0U);
        cursor.newlines += terminated ? 1U : 0U;
        cursor.newline_last = terminated;
        if (line.empty())
        {
            if (started)
            {
                return true;
            }
            continue;
        }
        if (!started)
        {
            started = true;
            record.line_number = newlines + 1;
            record.byte_offset = start;
        }
        ReadField(input, line, cursor, record);
        // The range stops before the newline that ends the record's last field.
        record.byte_length = cursor.byte_offset - record.byte_offset - (cursor.newline_last ? 1U : 0U);
    }
}

} // namespace nesso::parser

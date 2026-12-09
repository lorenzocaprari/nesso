// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <nlohmann/json_fwd.hpp>
#include <parser/archive_source.hpp>
#include <parser/gzip_path.hpp>
#include <parser/gzip_reader.hpp>
#include <parser/json_fields.hpp>
#include <parser/log_chunker.hpp>
#include <parser/record_formats.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <ios>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::parser
{

static constexpr size_t BINARY_PROBE_BYTES = 4096;

static auto ExtensionLower(const std::filesystem::path &path) -> std::string
{
    std::string extension = path.extension().string();
    for (char &character : extension)
    {
        if (character >= 'A' && character <= 'Z')
        {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return extension;
}

static auto ContainsNul(std::string_view bytes) -> bool { return bytes.contains('\0'); }

// A NUL byte in the first 4 KiB marks binary input, except in a journald export,
// whose binary fields hold them. `bytes` starts at the first byte of the input.
static auto IsBinaryInput(std::string_view bytes) -> bool
{
    return ContainsNul(bytes.substr(0, BINARY_PROBE_BYTES)) &&
           !IsJournalExportRecord(bytes.substr(0, FORMAT_PROBE_BYTES));
}

// Appends up to `limit` bytes of `input` to `bytes`.
static auto ReadUpTo(std::istream &input, std::string &bytes, std::size_t limit) -> bool
{
    const std::size_t before = bytes.size();
    bytes.resize(before + limit);
    input.read(std::span{bytes}.subspan(before).data(), static_cast<std::streamsize>(limit));
    bytes.resize(before + static_cast<std::size_t>(input.gcount()));
    return !input.bad() && (!input.fail() || input.eof());
}

// The first bytes of `input`: 4 KiB, or enough to recognize a journald export
// when those hold a NUL byte.
static auto ReadProbe(std::istream &input, std::string &probe) -> std::expected<void, ParseError>
{
    if (!ReadUpTo(input, probe, BINARY_PROBE_BYTES) ||
        (ContainsNul(probe) && !input.eof() && !ReadUpTo(input, probe, FORMAT_PROBE_BYTES - BINARY_PROBE_BYTES)))
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    if (IsBinaryInput(probe))
    {
        return std::unexpected(ParseError::BinaryFile);
    }
    return {};
}

static auto OpenChecked(const std::filesystem::path &path) -> std::expected<std::ifstream, ParseError>
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    std::string probe;
    if (const auto checked = ReadProbe(input, probe); !checked)
    {
        return std::unexpected(checked.error());
    }
    input.clear();
    input.seekg(0);
    if (!input)
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    return input;
}

static auto ReadStdinChecked() -> std::expected<std::string, ParseError>
{
    std::string bytes;
    if (const auto checked = ReadProbe(std::cin, bytes); !checked)
    {
        return std::unexpected(checked.error());
    }
    std::array<char, BINARY_PROBE_BYTES> buffer{};
    while (std::cin)
    {
        std::cin.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        bytes.append(buffer.data(), static_cast<size_t>(std::cin.gcount()));
    }
    if (std::cin.bad() || !std::cin.eof())
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    return bytes;
}

static auto StripCarriageReturn(std::string &line) -> bool
{
    if (line.empty() || line.back() != '\r')
    {
        return false;
    }
    line.pop_back();
    return true;
}

static auto IsBlank(std::string_view text) -> bool
{
    return text.find_first_not_of(" \t\n\r\f\v") == std::string_view::npos;
}

namespace
{
enum class SkipReason : uint8_t
{
    Empty,
    Malformed,
    MissingField
};
} // namespace

static void CountSkip(ParseStats *stats, SkipReason reason)
{
    if (stats == nullptr)
    {
        return;
    }
    ++stats->skipped_lines;
    switch (reason)
    {
    case SkipReason::Empty:
        ++stats->empty_lines;
        break;
    case SkipReason::Malformed:
        ++stats->malformed_lines;
        break;
    case SkipReason::MissingField:
        ++stats->missing_field_lines;
        break;
    }
}

static void CountTruncation(ParseStats *stats)
{
    if (stats != nullptr)
    {
        ++stats->truncated_lines;
    }
}

// How many missing-field objects are sampled, and how many of their string keys
// are named in the error. The first objects, in input order, so the list is stable.
constexpr std::size_t FIELD_SAMPLE_LINES = 8;
constexpr std::size_t FIELD_NAME_CAP = 12;

static void NoteMissingField(ParseStats *stats, const nlohmann::json &document, std::string_view field)
{
    if (stats == nullptr || !document.is_object())
    {
        return;
    }
    const auto selected = document.find(field);
    const bool selected_not_string = selected != document.end() && !selected->is_string();
    if (selected_not_string)
    {
        stats->selected_field_not_string = true;
    }
    if (stats->field_sample_lines >= FIELD_SAMPLE_LINES)
    {
        return;
    }
    ++stats->field_sample_lines;
    for (const auto &item : document.items())
    {
        if (!item.value().is_string())
        {
            continue;
        }
        if (std::ranges::find(stats->present_fields, item.key()) != stats->present_fields.end())
        {
            continue;
        }
        if (stats->present_fields.size() >= FIELD_NAME_CAP)
        {
            stats->present_fields_truncated = true;
            return;
        }
        stats->present_fields.push_back(item.key());
    }
}

// Bytes in the code point at `index`. A lead byte with its continuation bytes
// counts as one code point. Any other byte counts on its own, as the tokenizer
// replaces it with U+FFFD.
static auto CodePointBytes(std::string_view text, size_t index) -> size_t
{
    const auto lead = static_cast<std::uint32_t>(static_cast<unsigned char>(text[index]));
    size_t length = 1;
    if ((lead & 0xE0U) == 0xC0U)
    {
        length = 2;
    }
    else if ((lead & 0xF0U) == 0xE0U)
    {
        length = 3;
    }
    else if ((lead & 0xF8U) == 0xF0U)
    {
        length = 4;
    }
    if (length == 1 || length > text.size() - index)
    {
        return 1;
    }
    for (size_t offset = 1; offset < length; ++offset)
    {
        const auto byte = static_cast<std::uint32_t>(static_cast<unsigned char>(text[index + offset]));
        if ((byte & 0xC0U) != 0x80U)
        {
            return 1;
        }
    }
    return length;
}

static void LimitValue(std::string &text, size_t max_code_points, ParseStats *stats)
{
    if (text.size() <= max_code_points)
    {
        return;
    }
    size_t end = 0;
    for (size_t count = 0; count < max_code_points && end < text.size(); ++count)
    {
        end += CodePointBytes(text, end);
    }
    if (end < text.size())
    {
        text.resize(end);
        CountTruncation(stats);
    }
}

static void AdvanceOffset(uint64_t &byte_offset, size_t file_bytes, bool delimiter_pending)
{
    byte_offset += file_bytes;
    if (delimiter_pending)
    {
        ++byte_offset;
    }
}

static void ConsumeSkipped(ParseStats *stats, SkipReason reason, ParsedChunk loc,
                           const std::function<void(ParsedChunk)> &consume)
{
    CountSkip(stats, reason);
    loc.text.clear();
    loc.skipped = true;
    consume(std::move(loc));
}

// One message of an export format. BM25 gets the record's other fields.
static void ConsumeFormatRecord(FormatRecord record, ParsedChunk loc, size_t max_line_length, ParseStats *stats,
                                const std::function<void(ParsedChunk)> &consume)
{
    loc.store_text = true;
    if (!record.text)
    {
        ConsumeSkipped(stats, SkipReason::MissingField, std::move(loc), consume);
        return;
    }
    if (IsBlank(*record.text))
    {
        ConsumeSkipped(stats, SkipReason::Empty, std::move(loc), consume);
        return;
    }
    loc.text = std::move(*record.text);
    LimitValue(loc.text, max_line_length, stats);
    loc.lexical_text = FlattenJsonLexicalText(record.fields, record.field, loc.text);
    loc.json_headers = std::move(record.headers);
    consume(std::move(loc));
}

static auto ConsumeJsonFormat(const nlohmann::json &document, RecordFormat format, const ParsedChunk &loc,
                              size_t max_line_length, ParseStats *stats,
                              const std::function<void(ParsedChunk)> &consume) -> bool
{
    return ForEachJsonRecord(document, format, [&](FormatRecord record) -> void
                             { ConsumeFormatRecord(std::move(record), loc, max_line_length, stats, consume); });
}

// The payload is the message and BM25 gets the line, both cut at the same place.
static void ConsumeCri(std::string_view line, std::string_view payload, ParsedChunk loc, size_t max_line_length,
                       ParseStats *stats, const std::function<void(ParsedChunk)> &consume)
{
    loc.store_text = true;
    if (IsBlank(payload))
    {
        ConsumeSkipped(stats, SkipReason::Empty, std::move(loc), consume);
        return;
    }
    loc.text = std::string{payload};
    LimitValue(loc.text, max_line_length, stats);
    loc.lexical_text = std::string{line.substr(0, line.size() - payload.size())} + loc.text;
    // `ParseCriLine` matched, so the timestamp ends at the first space.
    loc.json_headers.time = std::string{line.substr(0, line.find(' '))};
    consume(std::move(loc));
}

// False when `line` is not a record of `format`, and is then read as a plain line.
static auto ConsumeFormatLine(std::string_view line, RecordFormat format, const ParsedChunk &loc,
                              size_t max_line_length, ParseStats *stats,
                              const std::function<void(ParsedChunk)> &consume) -> bool
{
    if (format == RecordFormat::None)
    {
        return false;
    }
    if (format == RecordFormat::Cri)
    {
        const auto payload = ParseCriLine(line);
        if (payload)
        {
            ConsumeCri(line, *payload, loc, max_line_length, stats, consume);
        }
        return payload.has_value();
    }
    const auto document = nlohmann::json::parse(line, nullptr, false);
    return ConsumeJsonFormat(document, format, loc, max_line_length, stats, consume);
}

static auto ReadJournalExportStream(std::istream &input, size_t max_line_length, ParseStats *stats,
                                    const std::function<void(ParsedChunk)> &consume) -> std::expected<void, ParseError>
{
    JournalExportCursor cursor;
    JournalExportRecord record;
    while (ReadJournalExportRecord(input, cursor, record))
    {
        ParsedChunk loc{.text = {},
                        .line_number = record.line_number,
                        .byte_offset = record.byte_offset,
                        .byte_length = record.byte_length,
                        .source = {}};
        if (record.malformed)
        {
            loc.store_text = true;
            ConsumeSkipped(stats, SkipReason::Malformed, std::move(loc), consume);
            continue;
        }
        JsonHeaderFields headers = ReadJournalHeaderFields(record.fields);
        ConsumeFormatRecord({.text = std::move(record.message),
                             .fields = std::move(record.fields),
                             .field = "MESSAGE",
                             .headers = std::move(headers)},
                            std::move(loc), max_line_length, stats, consume);
    }
    if (input.bad() || !input.eof())
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    return {};
}

static auto ReadLogStream(std::istream &input, size_t max_line_length, ParseStats *stats,
                          const std::function<void(ParsedChunk)> &consume, RecordFormat format)
    -> std::expected<void, ParseError>
{
    std::string line;
    uint64_t line_number = 0;
    uint64_t byte_offset = 0;
    while (std::getline(input, line))
    {
        ++line_number;
        const bool had_carriage_return = StripCarriageReturn(line);
        const size_t file_bytes = line.size() + (had_carriage_return ? 1U : 0U);
        if (IsBlank(line))
        {
            CountSkip(stats, SkipReason::Empty);
            consume(ParsedChunk{.text = {},
                                .line_number = line_number,
                                .byte_offset = byte_offset,
                                .skipped = true,
                                .byte_length = file_bytes,
                                .source = {}});
        }
        else if (!ConsumeFormatLine(line, format,
                                    {.text = {},
                                     .line_number = line_number,
                                     .byte_offset = byte_offset,
                                     .byte_length = file_bytes,
                                     .source = {}},
                                    max_line_length, stats, consume))
        {
            LimitValue(line, max_line_length, stats);
            consume(ParsedChunk{.text = line,
                                .line_number = line_number,
                                .byte_offset = byte_offset,
                                .byte_length = file_bytes,
                                .source = {}});
        }
        AdvanceOffset(byte_offset, file_bytes, !input.eof());
    }
    if (input.bad() || !input.eof())
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    return {};
}

namespace
{
// What a JSON record is read by: the `--json-field` string, or else the format
// its source was detected as.
struct JsonSelect
{
    std::string field;
    RecordFormat format = RecordFormat::None;
};
} // namespace

static void AppendJsonField(const nlohmann::json &document, const JsonSelect &select, ParsedChunk loc,
                            size_t max_line_length, ParseStats *stats, const std::function<void(ParsedChunk)> &consume)
{
    const std::string &field = select.field;
    if (!document.contains(field) || !document.at(field).is_string())
    {
        if (ConsumeJsonFormat(document, select.format, loc, max_line_length, stats, consume))
        {
            return;
        }
        NoteMissingField(stats, document, field);
        ConsumeSkipped(stats, SkipReason::MissingField, std::move(loc), consume);
        return;
    }
    std::string text = document.at(field).get<std::string>();
    if (IsBlank(text))
    {
        ConsumeSkipped(stats, SkipReason::Empty, std::move(loc), consume);
        return;
    }
    LimitValue(text, max_line_length, stats);
    loc.text = std::move(text);
    if (document.is_object())
    {
        loc.lexical_text = FlattenJsonLexicalText(document, field, loc.text);
        loc.json_headers = ReadJsonHeaderFields(document);
    }
    consume(std::move(loc));
}

static auto ReadJsonLinesStream(std::istream &input, ParseStats *stats, const JsonSelect &select,
                                size_t max_line_length, const std::function<void(ParsedChunk)> &consume)
    -> std::expected<void, ParseError>
{
    std::string line;
    uint64_t line_number = 0;
    uint64_t byte_offset = 0;
    while (std::getline(input, line))
    {
        ++line_number;
        const bool had_carriage_return = StripCarriageReturn(line);
        const size_t file_bytes = line.size() + (had_carriage_return ? 1U : 0U);
        if (IsBlank(line))
        {
            ConsumeSkipped(
                stats, SkipReason::Empty,
                {.text = {}, .line_number = line_number, .byte_offset = byte_offset, .byte_length = file_bytes},
                consume);
        }
        else
        {
            nlohmann::json document;
            bool parsed = true;
            try
            {
                document = nlohmann::json::parse(line);
            }
            catch (const nlohmann::json::exception &)
            {
                ConsumeSkipped(
                    stats, SkipReason::Malformed,
                    {.text = {}, .line_number = line_number, .byte_offset = byte_offset, .byte_length = file_bytes},
                    consume);
                parsed = false;
            }
            if (parsed)
            {
                AppendJsonField(
                    document, select,
                    {.text = {}, .line_number = line_number, .byte_offset = byte_offset, .byte_length = file_bytes},
                    max_line_length, stats, consume);
            }
        }
        AdvanceOffset(byte_offset, file_bytes, !input.eof());
    }
    if (input.bad() || !input.eof())
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    return {};
}

namespace
{
// What one source was detected as, from its first record, and the record count
// OpenTelemetry sources are numbered by.
struct SourceRecords
{
    RecordFormat format = RecordFormat::None;
    // The document was read line by line, which `ReadRecord` does not do.
    bool store_all = false;
    uint64_t elements = 0;
};
} // namespace

static auto FirstLineFormat(std::istream &input) -> RecordFormat
{
    std::string line;
    while (std::getline(input, line))
    {
        static_cast<void>(StripCarriageReturn(line));
        if (!IsBlank(line))
        {
            return DetectLineFormat(line);
        }
    }
    return RecordFormat::None;
}

static auto Rewind(std::istream &input) -> std::expected<void, ParseError>
{
    if (input.bad())
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    input.clear();
    input.seekg(0);
    if (!input)
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    return {};
}

// A journald export is recognized before the file name is read, because no
// JSON or JSONL record starts with `NAME=`.
static auto IsJournalExportStream(std::istream &input) -> std::expected<bool, ParseError>
{
    std::string probe;
    if (!ReadUpTo(input, probe, FORMAT_PROBE_BYTES))
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    if (const auto rewound = Rewind(input); !rewound)
    {
        return std::unexpected(rewound.error());
    }
    return IsJournalExportRecord(probe);
}

static auto DetectLineStreamFormat(std::istream &input) -> std::expected<RecordFormat, ParseError>
{
    const RecordFormat format = FirstLineFormat(input);
    if (const auto rewound = Rewind(input); !rewound)
    {
        return std::unexpected(rewound.error());
    }
    return format;
}

// A `.json` file that is not one document, but starts with a line of an export
// format, holds one record per line.
static auto ReadUnparsedDocument(std::istream &input, ParseStats *stats, const std::string &field,
                                 size_t max_line_length, const std::function<void(ParsedChunk)> &consume,
                                 SourceRecords &records) -> std::expected<void, ParseError>
{
    if (const auto rewound = Rewind(input); !rewound)
    {
        return std::unexpected(rewound.error());
    }
    const RecordFormat format = FirstLineFormat(input);
    if (format != RecordFormat::None && format != RecordFormat::Cri)
    {
        if (const auto rewound = Rewind(input); !rewound)
        {
            return std::unexpected(rewound.error());
        }
        records = {.format = format, .store_all = true};
        return ReadJsonLinesStream(input, stats, {.field = field, .format = format}, max_line_length, consume);
    }
    CountSkip(stats, SkipReason::Malformed);
    consume(ParsedChunk{.text = {}, .line_number = 1, .skipped = true, .source = {}});
    return {};
}

static auto ReadJsonDocumentStream(std::istream &input, ParseStats *stats, const std::string &field,
                                   size_t max_line_length, const std::function<void(ParsedChunk)> &consume,
                                   SourceRecords &records) -> std::expected<void, ParseError>
{
    nlohmann::json document;
    try
    {
        document = nlohmann::json::parse(input);
    }
    catch (const std::ios_base::failure &)
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    catch (const nlohmann::json::exception &)
    {
        return ReadUnparsedDocument(input, stats, field, max_line_length, consume, records);
    }
    if (document.is_array())
    {
        if (!document.empty())
        {
            records.format = DetectJsonObjectFormat(document.front());
        }
        uint64_t index = 0;
        for (const auto &entry : document)
        {
            ++index;
            AppendJsonField(entry, {.field = field, .format = records.format},
                            {.text = {}, .line_number = index, .array_element = true}, max_line_length, stats, consume);
        }
        return {};
    }
    records.format = DetectJsonObjectFormat(document);
    AppendJsonField(document, {.field = field, .format = records.format}, {.text = {}, .line_number = 1},
                    max_line_length, stats, consume);
    return {};
}

static auto ReadDetectedJsonLines(std::istream &input, ParseStats *stats, const std::string &field,
                                  size_t max_line_length, const std::function<void(ParsedChunk)> &consume,
                                  SourceRecords &records) -> std::expected<void, ParseError>
{
    records.format = FirstLineFormat(input);
    if (const auto rewound = Rewind(input); !rewound)
    {
        return std::unexpected(rewound.error());
    }
    return ReadJsonLinesStream(input, stats, {.field = field, .format = records.format}, max_line_length, consume);
}

static auto GzipParseError(GzipError error) -> ParseError
{
    switch (error)
    {
    case GzipError::OpenFailure:
        return ParseError::FileOpenFailure;
    case GzipError::Corrupt:
        return ParseError::CorruptGzip;
    }
    std::unreachable();
}

static auto ArchiveParseError(const ArchiveFailure &error) -> ParseError
{
    switch (error.code)
    {
    case ArchiveError::OpenFailure:
        return ParseError::FileOpenFailure;
    case ArchiveError::Corrupt:
        return ParseError::CorruptArchive;
    case ArchiveError::CorruptGzip:
        return ParseError::CorruptGzip;
    case ArchiveError::Encrypted:
        return ParseError::EncryptedArchive;
    case ArchiveError::EntryTooLarge:
        return ParseError::ArchiveEntryLimit;
    case ArchiveError::TotalTooLarge:
        return ParseError::ArchiveTotalLimit;
    case ArchiveError::TooManyEntries:
        return ParseError::ArchiveCountLimit;
    case ArchiveError::RatioExceeded:
        return ParseError::ArchiveRatioLimit;
    }
    std::unreachable();
}

// `.gz` is one layer. The extension under it selects lines, JSON, or JSONL.
static auto FormatExtension(const std::filesystem::path &path) -> std::string
{
    if (IsGzipPath(path))
    {
        return ExtensionLower(path.stem());
    }
    return ExtensionLower(path);
}

// Reads one source: a file, an archive member, or stdin. Each OpenTelemetry
// record is numbered `element N` across the source, because one line can hold
// several.
static auto DispatchStream(std::istream &input, const std::string &extension, size_t max_line_length, ParseStats *stats,
                           std::string_view json_field, const std::function<void(ParsedChunk)> &consume)
    -> std::expected<void, ParseError>
{
    SourceRecords records;
    const auto emit = [&](ParsedChunk chunk) -> void
    {
        if (records.format == RecordFormat::OtelJson)
        {
            chunk.line_number = ++records.elements;
            chunk.array_element = true;
            chunk.store_text = true;
        }
        chunk.store_text = chunk.store_text || records.store_all;
        consume(std::move(chunk));
    };
    const auto journal = IsJournalExportStream(input);
    if (!journal)
    {
        return std::unexpected(journal.error());
    }
    if (*journal)
    {
        return ReadJournalExportStream(input, max_line_length, stats, emit);
    }
    if (extension == ".jsonl")
    {
        return ReadDetectedJsonLines(input, stats, std::string{json_field}, max_line_length, emit, records);
    }
    if (extension == ".json")
    {
        return ReadJsonDocumentStream(input, stats, std::string{json_field}, max_line_length, emit, records);
    }
    const auto format = DetectLineStreamFormat(input);
    if (!format)
    {
        return std::unexpected(format.error());
    }
    records.format = *format;
    return ReadLogStream(input, max_line_length, stats, emit, records.format);
}

static auto SelectJsonRecordEntry(const nlohmann::json &document, uint64_t line_number, bool array_element)
    -> std::expected<const nlohmann::json *, ParseError>
{
    if (array_element)
    {
        if (!document.is_array() || line_number == 0 || line_number > document.size())
        {
            return std::unexpected(ParseError::UnsupportedFormat);
        }
        return &document.at(line_number - 1);
    }
    if (document.is_array() || line_number != 1)
    {
        return std::unexpected(ParseError::UnsupportedFormat);
    }
    return &document;
}

static auto ReadOpenedJsonRecord(std::istream &input, const ParsedChunk &key, std::string_view json_field,
                                 size_t max_line_length) -> std::expected<std::string, ParseError>
{
    if (key.byte_offset != 0 || key.byte_length != 0)
    {
        return std::unexpected(ParseError::UnsupportedFormat);
    }
    try
    {
        const auto document = nlohmann::json::parse(input);
        const auto entry = SelectJsonRecordEntry(document, key.line_number, key.array_element);
        if (!entry)
        {
            return std::unexpected(entry.error());
        }
        const std::string field{json_field};
        if (!(*entry)->contains(field) || !(*entry)->at(field).is_string())
        {
            return std::unexpected(ParseError::UnsupportedFormat);
        }
        std::string text = (*entry)->at(field).get<std::string>();
        LimitValue(text, max_line_length, nullptr);
        return text;
    }
    catch (const std::ios_base::failure &)
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    catch (const nlohmann::json::exception &)
    {
        return std::unexpected(input.bad() ? ParseError::FileOpenFailure : ParseError::UnsupportedFormat);
    }
}

static auto DecodeJsonlField(std::string &text, std::string_view json_field) -> std::expected<void, ParseError>
{
    try
    {
        const auto document = nlohmann::json::parse(text);
        const std::string field{json_field};
        if (!document.contains(field) || !document.at(field).is_string())
        {
            return std::unexpected(ParseError::UnsupportedFormat);
        }
        text = document.at(field).get<std::string>();
        return {};
    }
    catch (const nlohmann::json::exception &)
    {
        return std::unexpected(ParseError::UnsupportedFormat);
    }
}

namespace
{
struct ByteRange
{
    uint64_t offset = 0;
    uint64_t length = 0;
};
} // namespace

static auto ReadOpenedRangedRecord(std::istream &input, const std::string &extension, const ByteRange &range,
                                   std::string_view json_field, size_t max_line_length)
    -> std::expected<std::string, ParseError>
{
    input.seekg(static_cast<std::streamoff>(range.offset));
    if (!input)
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    uint64_t read_length = range.length;
    if (extension != ".jsonl" && max_line_length <= (std::numeric_limits<size_t>::max() - 4) / 4)
    {
        read_length = std::min<uint64_t>(range.length, (max_line_length * 4) + 4);
    }
    if (!std::in_range<std::streamsize>(read_length) || !std::in_range<size_t>(read_length))
    {
        return std::unexpected(ParseError::UnsupportedFormat);
    }
    std::string text(static_cast<size_t>(read_length), '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!std::cmp_equal(input.gcount(), text.size()))
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    if (extension == ".jsonl")
    {
        if (const auto decoded = DecodeJsonlField(text, json_field); !decoded)
        {
            return std::unexpected(decoded.error());
        }
    }
    else if (read_length == range.length)
    {
        static_cast<void>(StripCarriageReturn(text));
    }
    LimitValue(text, max_line_length, nullptr);
    return text;
}

static auto ReadOpenedRecord(std::istream &input, const std::string &extension, const ParsedChunk &key,
                             std::string_view json_field, size_t max_line_length)
    -> std::expected<std::string, ParseError>
{
    if (!input || key.byte_offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()))
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    if (key.array_element && extension != ".json")
    {
        return std::unexpected(ParseError::UnsupportedFormat);
    }
    if (extension == ".json")
    {
        return ReadOpenedJsonRecord(input, key, json_field, max_line_length);
    }
    return ReadOpenedRangedRecord(input, extension, {.offset = key.byte_offset, .length = key.byte_length}, json_field,
                                  max_line_length);
}

auto Chunker::ForEach(const std::filesystem::path &path, size_t max_line_length, ParseStats *stats,
                      std::string_view json_field, const std::function<void(ParsedChunk)> &consume,
                      const ArchiveLimits &limits) -> std::expected<void, ParseError>
{
    return ForEachRecord(
        path, max_line_length, stats, json_field,
        [&consume](ParsedChunk chunk) -> void
        {
            if (!chunk.skipped)
            {
                consume(std::move(chunk));
            }
        },
        limits);
}

namespace
{
struct ArchiveMemberIngest
{
    std::filesystem::path path;
    size_t max_line_length = 0;
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::string json_field{};
};
} // namespace

namespace
{
struct ArchiveMemberContent
{
    std::string_view name;
    std::string_view bytes;
};
} // namespace

static void IngestArchiveMember(const ArchiveMemberContent &member, const ArchiveMemberIngest &opts, ParseStats *stats,
                                const std::function<void(ParsedChunk)> &consume, std::optional<ParseError> &failed)
{
    if (failed)
    {
        return;
    }
    if (IsBinaryInput(member.bytes))
    {
        if (stats != nullptr)
        {
            ++stats->binary_entries;
        }
        return;
    }
    const std::string label = opts.path.string() + ":" + std::string{member.name};
    bool first = true;
    std::istringstream input{std::string{member.bytes}};
    const auto streamed = DispatchStream(input, FormatExtension(std::filesystem::path{std::string{member.name}}),
                                         opts.max_line_length, stats, opts.json_field,
                                         [&](ParsedChunk chunk) -> void
                                         {
                                             chunk.source = label;
                                             chunk.entry_start = first;
                                             first = false;
                                             consume(std::move(chunk));
                                         });
    if (!streamed)
    {
        failed = streamed.error();
    }
}

static auto ForEachArchivePath(const std::filesystem::path &path, size_t max_line_length, ParseStats *stats,
                               std::string_view json_field, const std::function<void(ParsedChunk)> &consume,
                               const ArchiveLimits &limits) -> std::expected<void, ParseError>
{
    std::optional<ParseError> failed;
    ArchiveSkipStats skips{};
    const ArchiveMemberIngest opts{
        .path = path, .max_line_length = max_line_length, .json_field = std::string{json_field}};
    const auto read = ReadArchive(
        path, limits, [&](std::string_view name, std::string_view bytes) -> void
        { IngestArchiveMember({.name = name, .bytes = bytes}, opts, stats, consume, failed); }, &skips);
    if (stats != nullptr)
    {
        stats->archive_directories += skips.directories;
        stats->archive_symlinks += skips.symlinks;
        stats->archive_hardlinks += skips.hardlinks;
        stats->archive_other_skipped += skips.other;
    }
    if (!read)
    {
        if (stats != nullptr && read.error().code == ArchiveError::Encrypted)
        {
            stats->encrypted_entry = read.error().entry;
        }
        return std::unexpected(ArchiveParseError(read.error()));
    }
    if (failed)
    {
        return std::unexpected(*failed);
    }
    return {};
}

static auto ForEachStdinPath(size_t max_line_length, ParseStats *stats, const std::function<void(ParsedChunk)> &consume)
    -> std::expected<void, ParseError>
{
    auto bytes = ReadStdinChecked();
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::istringstream input{*bytes};
    return DispatchStream(input, {}, max_line_length, stats, {}, consume);
}

static auto ForEachGzipPath(const std::filesystem::path &path, size_t max_line_length, ParseStats *stats,
                            std::string_view json_field, const std::function<void(ParsedChunk)> &consume)
    -> std::expected<void, ParseError>
{
    auto bytes = ReadGzip(path);
    if (!bytes)
    {
        return std::unexpected(GzipParseError(bytes.error()));
    }
    if (IsBinaryInput(*bytes))
    {
        return std::unexpected(ParseError::BinaryFile);
    }
    std::istringstream input{*bytes};
    return DispatchStream(input, FormatExtension(path), max_line_length, stats, json_field, consume);
}

static auto ForEachPlainPath(const std::filesystem::path &path, size_t max_line_length, ParseStats *stats,
                             std::string_view json_field, const std::function<void(ParsedChunk)> &consume)
    -> std::expected<void, ParseError>
{
    auto input = OpenChecked(path);
    if (!input)
    {
        return std::unexpected(input.error());
    }
    return DispatchStream(*input, ExtensionLower(path), max_line_length, stats, json_field, consume);
}

auto Chunker::ForEachRecord(const std::filesystem::path &path, size_t max_line_length, ParseStats *stats,
                            std::string_view json_field, const std::function<void(ParsedChunk)> &consume,
                            const ArchiveLimits &limits) -> std::expected<void, ParseError>
{
    if (IsArchivePath(path))
    {
        return ForEachArchivePath(path, max_line_length, stats, json_field, consume, limits);
    }
    if (path == "-")
    {
        return ForEachStdinPath(max_line_length, stats, consume);
    }
    if (IsGzipPath(path))
    {
        return ForEachGzipPath(path, max_line_length, stats, json_field, consume);
    }
    return ForEachPlainPath(path, max_line_length, stats, json_field, consume);
}

auto Chunker::ReadRecord(const std::filesystem::path &path, const ParsedChunk &key, std::string_view json_field,
                         size_t max_line_length) -> std::expected<std::string, ParseError>
{
    if (path == "-" || IsArchivePath(path))
    {
        return std::unexpected(ParseError::UnsupportedFormat);
    }
    if (IsGzipPath(path))
    {
        auto bytes = ReadGzip(path);
        if (!bytes)
        {
            return std::unexpected(GzipParseError(bytes.error()));
        }
        std::istringstream input{std::move(*bytes)};
        return ReadOpenedRecord(input, FormatExtension(path), key, json_field, max_line_length);
    }
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return std::unexpected(ParseError::FileOpenFailure);
    }
    return ReadOpenedRecord(input, ExtensionLower(path), key, json_field, max_line_length);
}

// cppcheck-suppress unusedFunction
auto Chunker::FromFile(const std::filesystem::path &path, size_t max_line_length, ParseStats *stats,
                       std::string_view json_field, const ArchiveLimits &limits)
    -> std::expected<std::vector<ParsedChunk>, ParseError>
{
    std::vector<ParsedChunk> chunks;
    const auto streamed = ForEach(
        path, max_line_length, stats, json_field,
        [&chunks](ParsedChunk chunk) -> void { chunks.push_back(std::move(chunk)); }, limits);
    if (!streamed)
    {
        return std::unexpected(streamed.error());
    }
    return chunks;
}

// cppcheck-suppress unusedFunction
auto Chunker::FromLogFile(const std::filesystem::path &path, size_t max_line_length, ParseStats *stats)
    -> std::expected<std::vector<ParsedChunk>, ParseError>
{
    auto input = OpenChecked(path);
    if (!input)
    {
        return std::unexpected(input.error());
    }
    std::vector<ParsedChunk> chunks;
    const auto streamed = DispatchStream(*input, {}, max_line_length, stats, {},
                                         [&chunks](ParsedChunk chunk) -> void
                                         {
                                             if (!chunk.skipped)
                                             {
                                                 chunks.push_back(std::move(chunk));
                                             }
                                         });
    if (!streamed)
    {
        return std::unexpected(streamed.error());
    }
    return chunks;
}

// cppcheck-suppress unusedFunction
auto Chunker::FromJsonFile(const std::filesystem::path &path, ParseStats *stats, std::string_view json_field,
                           size_t max_line_length) -> std::expected<std::vector<ParsedChunk>, ParseError>
{
    auto input = OpenChecked(path);
    if (!input)
    {
        return std::unexpected(input.error());
    }
    std::vector<ParsedChunk> chunks;
    const std::string extension = ExtensionLower(path) == ".jsonl" ? ".jsonl" : ".json";
    const auto streamed = DispatchStream(*input, extension, max_line_length, stats, json_field,
                                         [&chunks](ParsedChunk chunk) -> void
                                         {
                                             if (!chunk.skipped)
                                             {
                                                 chunks.push_back(std::move(chunk));
                                             }
                                         });
    if (!streamed)
    {
        return std::unexpected(streamed.error());
    }
    return chunks;
}

} // namespace nesso::parser

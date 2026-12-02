// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0
// Licensed under the Apache License, Version 2.0. See LICENSE for details.

#include <core/lexical_terms.hpp>
#include <parser/json_fields.hpp>
#include <parser/line_header.hpp>
#include <parser/line_structure.hpp>
#include <parser/log_chunker.hpp>
#include <parser/privacy_mask.hpp>
#include <parser/record_formats.hpp>
#include <parser/template_mask.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace
{

// Splits `text` and aborts unless header + message is `text`, byte for byte.
auto CheckedSplit(std::string_view text) -> std::size_t
{
    const nesso::parser::LineParts parts = nesso::parser::SplitLogLine(text);
    if (parts.header.data() != text.data() || parts.header.size() + parts.message.size() != text.size() ||
        parts.message.data() != text.data() + parts.header.size() ||
        parts.header.size() > nesso::parser::MAX_HEADER_BYTES)
    {
        std::abort();
    }
    return parts.header.size();
}

// Aborts unless the structured split joins back to `text` and names fields on
// the same cut `SplitLogLine` already returns.
auto CheckedStructure(std::string_view text) -> std::size_t
{
    const nesso::parser::LineStructure structure = nesso::parser::SplitLineStructure(text);
    if (nesso::parser::JoinLineStructure(structure) != text || structure.templ != nesso::parser::MaskTemplate(text) ||
        structure.variables.size() != structure.placeholder_at.size() ||
        structure.parts.header != nesso::parser::SplitLogLine(text).header ||
        structure.parts.message != nesso::parser::SplitLogLine(text).message)
    {
        std::abort();
    }
    const auto inside = [text](std::string_view field) -> bool
    {
        return field.empty() ||
               (field.data() >= text.data() && field.data() + field.size() <= text.data() + text.size());
    };
    if (!inside(structure.fields.time) || !inside(structure.fields.host) || !inside(structure.fields.level) ||
        !inside(structure.fields.process))
    {
        std::abort();
    }
    for (const std::string_view variable : structure.variables)
    {
        if (!inside(variable))
        {
            std::abort();
        }
    }
    return structure.variables.size();
}

auto IsAddressByte(char byte) -> bool
{
    return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte == '-';
}

// Aborts unless the privacy text is the template with addresses masked, masking
// it again changes nothing, it never grows the template, and no `@` is left
// between a local byte (or a placeholder) and a domain byte (or a placeholder).
auto CheckedPrivacy(std::string_view text) -> std::size_t
{
    const std::string templ = nesso::parser::MaskTemplate(text);
    const std::string masked = nesso::parser::PrivacyMask(text);
    if (masked != nesso::parser::MaskEmails(templ) || nesso::parser::MaskEmails(masked) != masked ||
        masked.size() > templ.size() || (!templ.contains('@') && masked != templ))
    {
        std::abort();
    }
    const std::string_view view{masked};
    for (std::size_t sign = view.find('@'); sign != std::string_view::npos; sign = view.find('@', sign + 1))
    {
        const bool local =
            sign > 0 && (IsAddressByte(view[sign - 1]) || view[sign - 1] == '_' || view[sign - 1] == '%' ||
                         view[sign - 1] == '+' || view.substr(0, sign).ends_with(nesso::parser::MASKED_TOKEN));
        const bool domain = sign + 1 < view.size() && (IsAddressByte(view[sign + 1]) ||
                                                       view.substr(sign + 1).starts_with(nesso::parser::MASKED_TOKEN));
        if (local && domain)
        {
            std::abort();
        }
    }
    return masked.size();
}

auto IsBlank(std::string_view text) -> bool { return text.find_first_not_of(" \t\n\r\f\v") == std::string_view::npos; }

void AddTerms(std::map<std::string, std::uint32_t> &allowed, std::string_view text)
{
    for (const std::string &term : nesso::core::LexicalTerms(text))
    {
        ++allowed[term];
    }
}

void AllowValue(std::map<std::string, std::uint32_t> &allowed, std::string path, const nlohmann::json &root)
{
    struct Pending
    {
        std::string path;
        const nlohmann::json *value = nullptr;
    };
    std::vector<Pending> pending;
    pending.push_back({.path = std::move(path), .value = &root});
    while (!pending.empty())
    {
        Pending current = std::move(pending.back());
        pending.pop_back();
        const nlohmann::json &value = *current.value;
        if (value.is_null() || current.path.empty())
        {
            continue;
        }
        if (value.is_object())
        {
            std::vector<std::string> keys;
            keys.reserve(value.size());
            for (const auto &item : value.items())
            {
                keys.push_back(item.key());
            }
            for (std::size_t index = keys.size(); index > 0; --index)
            {
                const std::string &key = keys[index - 1];
                std::string child;
                child.reserve(current.path.size() + key.size() + 1);
                child.append(current.path);
                child.push_back('.');
                child.append(key);
                pending.push_back({.path = std::move(child), .value = &value.at(key)});
            }
            continue;
        }
        if (value.is_array())
        {
            for (std::size_t index = value.size(); index > 0; --index)
            {
                pending.push_back({.path = current.path, .value = &value.at(index - 1)});
            }
            continue;
        }
        if (value.is_string())
        {
            AddTerms(allowed, current.path);
            AddTerms(allowed, value.get_ref<const std::string &>());
            continue;
        }
        if (value.is_boolean() || value.is_number())
        {
            AddTerms(allowed, current.path);
            AddTerms(allowed, value.dump());
        }
    }
}

auto KeptField(const nlohmann::json &document) -> std::optional<std::string>
{
    if (!document.is_object())
    {
        return std::nullopt;
    }
    const auto found = document.find("message");
    if (found == document.end() || !found->is_string())
    {
        return std::nullopt;
    }
    std::string text = found->get_ref<const std::string &>();
    if (IsBlank(text))
    {
        return std::nullopt;
    }
    return text;
}

void CheckHeaderSlot(std::string_view got, const nlohmann::json &document, const char *key)
{
    std::string expected;
    if (document.is_object())
    {
        const auto found = document.find(key);
        if (found != document.end() && found->is_string())
        {
            expected = found->get_ref<const std::string &>();
        }
    }
    if (expected.empty())
    {
        if (!got.empty())
        {
            std::abort();
        }
        return;
    }
    if (got != expected)
    {
        std::abort();
    }
}

void CheckOverlay(const nesso::parser::ParsedChunk &chunk)
{
    nesso::parser::HeaderFields fields = nesso::parser::ReadHeaderFields(chunk.text);
    const nesso::parser::HeaderFields original = fields;
    nesso::parser::ApplyJsonHeaderFields(fields, chunk.json_headers);
    const auto expect = [](std::string_view overlaid, std::string_view json_value, std::string_view previous) -> void
    {
        if (!json_value.empty())
        {
            if (overlaid != json_value)
            {
                std::abort();
            }
            return;
        }
        if (overlaid != previous)
        {
            std::abort();
        }
    };
    expect(fields.time, chunk.json_headers.time, original.time);
    expect(fields.host, chunk.json_headers.host, original.host);
    expect(fields.level, chunk.json_headers.level, original.level);
    expect(fields.process, chunk.json_headers.process, original.process);
    expect(fields.service, chunk.json_headers.service, original.service);
    expect(fields.trace_id, chunk.json_headers.trace_id, original.trace_id);
    expect(fields.span_id, chunk.json_headers.span_id, original.span_id);
}

void CheckKeptObject(const nlohmann::json &document, const nesso::parser::ParsedChunk &chunk)
{
    const std::optional<std::string> field = KeptField(document);
    if (!field || chunk.skipped || chunk.text.empty() || !field->starts_with(chunk.text) || chunk.lexical_text.empty())
    {
        std::abort();
    }
    CheckHeaderSlot(chunk.json_headers.time, document, "time");
    CheckHeaderSlot(chunk.json_headers.host, document, "host");
    CheckHeaderSlot(chunk.json_headers.level, document, "level");
    CheckHeaderSlot(chunk.json_headers.process, document, "process");
    CheckOverlay(chunk);

    std::map<std::string, std::uint32_t> allowed;
    AddTerms(allowed, "message");
    AddTerms(allowed, chunk.text);
    for (const auto &item : document.items())
    {
        if (item.key() == "message")
        {
            continue;
        }
        AllowValue(allowed, item.key(), item.value());
    }
    std::map<std::string, std::uint32_t> got;
    for (const std::string &term : nesso::core::LexicalTerms(chunk.lexical_text))
    {
        ++got[term];
    }
    for (const auto &[term, count] : got)
    {
        const auto found = allowed.find(term);
        if (found == allowed.end() || found->second < count)
        {
            std::abort();
        }
    }
}

void CheckJsonChunks(std::string_view bytes, bool json_lines, const std::vector<nesso::parser::ParsedChunk> &chunks)
{
    std::size_t index = 0;
    const auto match = [&](const nlohmann::json &document) -> void
    {
        if (!KeptField(document))
        {
            return;
        }
        if (index >= chunks.size())
        {
            std::abort();
        }
        CheckKeptObject(document, chunks[index]);
        ++index;
    };
    if (json_lines)
    {
        std::istringstream input{std::string{bytes}};
        std::string line;
        while (std::getline(input, line))
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            if (IsBlank(line))
            {
                continue;
            }
            try
            {
                match(nlohmann::json::parse(line));
            }
            catch (const nlohmann::json::exception &)
            {
                continue;
            }
        }
    }
    else
    {
        try
        {
            const nlohmann::json document = nlohmann::json::parse(bytes);
            if (document.is_array())
            {
                for (const nlohmann::json &element : document)
                {
                    match(element);
                }
            }
            else
            {
                match(document);
            }
        }
        catch (const nlohmann::json::exception &)
        {
            if (!chunks.empty())
            {
                std::abort();
            }
            return;
        }
    }
    if (index != chunks.size())
    {
        std::abort();
    }
}

// True when the input was read as an export format, whose records
// `CheckJsonChunks` does not describe.
auto HasFormatRecords(const std::vector<nesso::parser::ParsedChunk> &chunks) -> bool
{
    return std::ranges::any_of(chunks,
                               [](const nesso::parser::ParsedChunk &chunk) -> bool { return chunk.store_text; });
}

// The corpus writer needs record numbers that increase, and ranges inside the
// file.
void CheckRecordOrder(const std::filesystem::path &path, std::optional<std::size_t> file_size)
{
    std::uint64_t last = 0;
    const auto walked = nesso::parser::Chunker::ForEachRecord(
        path, 4096, nullptr, "message",
        [&](const nesso::parser::ParsedChunk &chunk) -> void
        {
            if (chunk.line_number <= last ||
                (file_size && (chunk.byte_offset > *file_size || chunk.byte_length > *file_size - chunk.byte_offset)))
            {
                std::abort();
            }
            last = chunk.line_number;
        });
    static_cast<void>(walked);
}

void CheckDetectors(std::string_view bytes)
{
    static_cast<void>(nesso::parser::IsJournalExportRecord(bytes));
    const std::optional<std::string_view> payload = nesso::parser::ParseCriLine(bytes);
    if (payload && (payload->size() > bytes.size() || payload->data() != bytes.data() + bytes.size() - payload->size()))
    {
        std::abort();
    }
}

auto HasHeaderSlot(const nesso::parser::JsonHeaderFields &headers) -> bool
{
    return !headers.time.empty() || !headers.host.empty() || !headers.level.empty() || !headers.process.empty() ||
           !headers.service.empty() || !headers.trace_id.empty() || !headers.span_id.empty();
}

void CheckPlainChunks(const std::vector<nesso::parser::ParsedChunk> &chunks)
{
    for (const nesso::parser::ParsedChunk &chunk : chunks)
    {
        if (!chunk.store_text && (!chunk.lexical_text.empty() || HasHeaderSlot(chunk.json_headers)))
        {
            std::abort();
        }
    }
}

void CheckSkippedRecords(const std::filesystem::path &path)
{
    const auto walked = nesso::parser::Chunker::ForEachRecord(
        path, 4096, nullptr, "message",
        [](const nesso::parser::ParsedChunk &chunk) -> void
        {
            if (!chunk.skipped)
            {
                return;
            }
            if (!chunk.text.empty() || !chunk.lexical_text.empty() || HasHeaderSlot(chunk.json_headers))
            {
                std::abort();
            }
        });
    static_cast<void>(walked);
}

auto BytesFrom(const std::uint8_t *data, std::size_t size) -> std::string
{
    if (data == nullptr || size == 0)
    {
        return {};
    }
    return std::string(reinterpret_cast<const char *>(data), size);
}

} // namespace

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) -> int
{
    const std::string bytes = BytesFrom(data, size);
    volatile std::size_t sink = nesso::parser::MaskTemplate(bytes).size() + CheckedSplit(bytes) +
                                CheckedStructure(bytes) + CheckedPrivacy(bytes);
    CheckDetectors(bytes);

    const auto dir = std::filesystem::temp_directory_path() / ("nesso-fuzz-parser-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    for (const char *ext : {".log", ".json", ".jsonl", ".gz"})
    {
        const std::filesystem::path path = dir / (std::string("input") + ext);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close();
        const auto chunks = nesso::parser::Chunker::FromFile(path);
        const std::string_view extension{ext};
        CheckRecordOrder(path, extension == ".log" ? std::optional<std::size_t>{bytes.size()} : std::nullopt);
        if (chunks.has_value())
        {
            for (const nesso::parser::ParsedChunk &chunk : *chunks)
            {
                sink = sink + nesso::parser::MaskTemplate(chunk.text).size() + CheckedSplit(chunk.text) +
                       CheckedStructure(chunk.text) + CheckedPrivacy(chunk.text);
            }
            if (HasFormatRecords(*chunks))
            {
                continue;
            }
            if (extension == ".json" || extension == ".jsonl")
            {
                try
                {
                    CheckJsonChunks(bytes, extension == ".jsonl", *chunks);
                    CheckSkippedRecords(path);
                }
                catch (const std::exception &)
                {
                    std::abort();
                }
            }
            else
            {
                CheckPlainChunks(*chunks);
            }
        }
    }

    std::filesystem::remove_all(dir, ec);
    return sink == static_cast<std::size_t>(-1) && bytes.empty() ? 1 : 0;
}

// libFuzzer supplies main. The AFL++ CI job keeps this file-input entry point.
#ifndef NESSO_LIBFUZZER
auto main(int argc, char *argv[]) -> int
{
    if (argc < 2)
    {
        return 1;
    }

    std::ifstream in(argv[1], std::ios::binary);
    if (!in)
    {
        return 0;
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
}
#endif

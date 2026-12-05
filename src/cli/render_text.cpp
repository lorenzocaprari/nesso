// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/render_text.hpp>
#include <cli/value_display.hpp>

#include <nesso/nesso.hpp>
#include <nesso/overview.hpp>
#include <parser/privacy_mask.hpp>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace nesso::cli
{

static constexpr std::string_view HEX_DIGITS = "0123456789ABCDEF";

static void AppendHexByte(std::string &output, unsigned char byte)
{
    output.append("\\x");
    output.push_back(HEX_DIGITS.at(byte >> 4U));
    output.push_back(HEX_DIGITS.at(byte & 0x0FU));
}

static auto Utf8SequenceLength(unsigned char lead) -> std::size_t
{
    if (lead >= 0xC2U && lead <= 0xDFU)
    {
        return 2;
    }
    if (lead >= 0xE0U && lead <= 0xEFU)
    {
        return 3;
    }
    if (lead >= 0xF0U && lead <= 0xF4U)
    {
        return 4;
    }
    return 0;
}

namespace
{
struct Utf8Slice
{
    std::size_t offset = 0;
    std::size_t length = 0;
};
} // namespace

static auto DecodeUtf8(std::string_view text, const Utf8Slice &slice, std::uint32_t &codepoint) -> bool
{
    const auto byte = [&text](std::size_t index) -> unsigned char { return static_cast<unsigned char>(text[index]); };
    const unsigned char lead = byte(slice.offset);
    if (slice.length == 2)
    {
        codepoint = lead & 0x1FU;
    }
    else if (slice.length == 3)
    {
        codepoint = lead & 0x0FU;
    }
    else
    {
        codepoint = lead & 0x07U;
    }
    for (std::size_t index = 1; index < slice.length; ++index)
    {
        const unsigned char continuation = byte(slice.offset + index);
        if ((continuation & 0xC0U) != 0x80U)
        {
            return false;
        }
        codepoint = (codepoint << 6U) | (continuation & 0x3FU);
    }
    return (slice.length != 2 || codepoint >= 0x80U) && (slice.length != 3 || codepoint >= 0x800U) &&
           (slice.length != 4 || codepoint >= 0x10000U) && codepoint <= 0x10FFFFU &&
           (codepoint < 0xD800U || codepoint > 0xDFFFU);
}

auto EscapeTerminalControls(std::string_view text) -> std::string
{
    std::string output;
    output.reserve(text.size());
    for (std::size_t index = 0; index < text.size();)
    {
        const auto current = static_cast<unsigned char>(text[index]);
        if (current < 0x20U || current == 0x7FU)
        {
            AppendHexByte(output, current);
            ++index;
            continue;
        }
        if (current < 0x80U)
        {
            output.push_back(static_cast<char>(current));
            ++index;
            continue;
        }

        const std::size_t length = Utf8SequenceLength(current);
        std::uint32_t codepoint = 0;
        if (length == 0 || length > text.size() - index ||
            !DecodeUtf8(text, {.offset = index, .length = length}, codepoint))
        {
            AppendHexByte(output, current);
            ++index;
            continue;
        }
        if (codepoint >= 0x80U && codepoint <= 0x9FU)
        {
            output.append("\\u00");
            output.push_back(HEX_DIGITS.at((codepoint >> 4U) & 0x0FU));
            output.push_back(HEX_DIGITS.at(codepoint & 0x0FU));
        }
        else
        {
            output.append(text.substr(index, length));
        }
        index += length;
    }
    return output;
}

auto FormatStaleSource(const StaleSource &source) -> std::string
{
    std::string_view status = "changed since indexing";
    if (source.unreadable)
    {
        status = "could not be read";
    }
    else if (source.missing)
    {
        status = "is missing";
    }
    return std::format("Warning: source '{}' {}.", source.path, status);
}

auto FormatErrorMessage(const Error &error, std::string_view field_option) -> std::string
{
    if (!error.model_mismatch)
    {
        return Message(error, field_option);
    }
    Error escaped = error;
    if (std::optional<ModelMismatchDetail> &detail = escaped.model_mismatch; detail)
    {
        detail->stored = EscapeTerminalControls(detail->stored);
        detail->loaded = EscapeTerminalControls(detail->loaded);
    }
    return Message(escaped, field_option);
}

// The line as printed and escaped: as stored, or masked in privacy mode.
static auto EscapeText(std::string_view text, ValueDisplay values) -> std::string
{
    if (values == ValueDisplay::Masked)
    {
        return EscapeTerminalControls(nesso::parser::PrivacyMask(text));
    }
    return EscapeTerminalControls(text);
}

// Archive labels are `bundle:entry`. A single member still prints that label.
static auto PrintsSource(const TextResults &results, const std::string &source) -> bool
{
    return results.multiple_sources || source == "-" || source.contains(':');
}

auto FormatTraceHeader(const FollowedTrace &trace) -> std::string
{
    return std::format("trace {} (rank {}):", EscapeTerminalControls(trace.trace_id), trace.rank);
}

auto FormatMaskedTraceHeader(const FollowedTrace &trace, std::size_t ordinal) -> std::string
{
    return std::format("trace {} (rank {}):", ordinal, trace.rank);
}

auto FormatTraceRow(const TextResults &results, const TraceRow &row, ValueDisplay values) -> std::string
{
    const char *place = row.array_element ? "element" : "line";
    if (PrintsSource(results, row.source))
    {
        return std::format("{}:{} {}: {}", EscapeTerminalControls(row.source), place, row.line,
                           EscapeText(row.text, values));
    }
    return std::format("{} {}: {}", place, row.line, EscapeText(row.text, values));
}

auto FormatTextRow(const TextResults &results, const TextMatch &match, ValueDisplay values) -> std::string
{
    const char *place = match.array_element ? "element" : "line";
    const bool prefixed = PrintsSource(results, match.source);
    const std::string text = EscapeText(match.text, values);
    if (!results.grouped)
    {
        if (prefixed)
        {
            return std::format("{}:{} {}: {:.4f}: {}", EscapeTerminalControls(match.source), place, match.line,
                               match.score, text);
        }
        return std::format("{} {}: {:.4f}: {}", place, match.line, match.score, text);
    }
    if (prefixed)
    {
        return std::format("{}:{} {} ({}): {:.4f}: {}", EscapeTerminalControls(match.source), place, match.line,
                           match.occurrences, match.score, text);
    }
    return std::format("{} {} ({}): {:.4f}: {}", place, match.line, match.occurrences, match.score, text);
}

auto FormatEventTypeRow(const EventTypeRow &row, ValueDisplay values) -> std::string
{
    return std::format("{}:{} {} ({}): {}", EscapeTerminalControls(row.source), row.array_element ? "element" : "line",
                       row.line, row.count, EscapeText(row.text, values));
}

} // namespace nesso::cli

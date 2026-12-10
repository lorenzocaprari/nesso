// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include "nesso/nesso.hpp"
#include "nesso/overview.hpp"
#include <cli/render_json.hpp>
#include <cli/value_display.hpp>
#include <parser/privacy_mask.hpp>

#include <cstddef>
#include <memory>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nesso::cli
{

static constexpr int SCHEMA_VERSION = 2;

// nlohmann stores a JSON number as double. Promoting the match float first
// prints the widened value (0.1 becomes 0.10000000149011612). to_chars on the
// float is the shortest round-trip and does not read the locale.
static auto FormatScore(float score) -> std::string
{
    std::array<char, 64> buffer{};
    const std::to_chars_result result =
        std::to_chars(buffer.data(), std::to_address(buffer.end()), score, std::chars_format::general);
    return {buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())};
}

static auto DumpString(std::string_view text) -> std::string
{
    return nlohmann::json(std::string{text}).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

// The line as printed: as stored, or masked in privacy mode.
static auto DumpText(std::string_view text, ValueDisplay values) -> std::string
{
    return DumpString(values == ValueDisplay::Masked ? nesso::parser::PrivacyMask(text) : std::string{text});
}

static void AppendRepeats(std::string &out, const TextMatch &match)
{
    if (match.repeats <= 1)
    {
        return;
    }
    out.append(",\"repeats\":");
    out.append(std::format("{}", match.repeats));
    out.append(",\"also_lines\":[");
    for (std::size_t index = 0; index < match.also_lines.size(); ++index)
    {
        if (index != 0)
        {
            out.push_back(',');
        }
        out.append(std::format("{}", match.also_lines[index]));
    }
    out.push_back(']');
}

static void AppendOptionalFloat(std::string &out, std::optional<float> value)
{
    if (!value)
    {
        out.append("null");
        return;
    }
    out.append(FormatScore(*value));
}

auto RenderMatchJson(const TextMatch &match, std::size_t rank, ValueDisplay values) -> std::string
{
    std::string out;
    out.reserve(match.source.size() + match.text.size() + 128);
    out.append("{\"schema_version\":");
    out.append(std::format("{}", SCHEMA_VERSION));
    out.append(",\"rank\":");
    out.append(std::format("{}", rank));
    out.append(",\"source\":");
    out.append(DumpString(match.source));
    out.append(",\"kind\":");
    out.append(DumpString(match.array_element ? "element" : "line"));
    out.append(",\"line\":");
    out.append(std::format("{}", match.line));
    out.append(",\"score\":");
    out.append(FormatScore(match.score));
    out.append(",\"text\":");
    out.append(DumpText(match.text, values));
    out.append(",\"occurrences\":");
    out.append(std::format("{}", match.occurrences));
    out.append(",\"mode\":");
    out.append(DumpString(match.mode));
    out.append(",\"dense\":");
    AppendOptionalFloat(out, match.dense);
    out.append(",\"lexical\":");
    AppendOptionalFloat(out, match.lexical);
    if (values == ValueDisplay::Masked)
    {
        AppendRepeats(out, match);
        out.push_back('}');
        return out;
    }
    if (!match.trace_id.empty())
    {
        out.append(",\"trace_id\":");
        out.append(DumpString(match.trace_id));
    }
    if (!match.span_id.empty())
    {
        out.append(",\"span_id\":");
        out.append(DumpString(match.span_id));
    }
    AppendRepeats(out, match);
    out.push_back('}');
    return out;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): rank and refresh are both counts from 1.
auto RenderProvisionalMatchJson(const TextMatch &match, std::size_t rank, std::size_t refresh, ValueDisplay values)
    -> std::string
{
    std::string out = RenderMatchJson(match, rank, values);
    out.pop_back();
    out.append(R"(,"final":false,"refresh":)");
    out.append(std::format("{}", refresh));
    out.push_back('}');
    return out;
}

auto RenderTraceLineJson(const FollowedTrace &trace, std::size_t ordinal, std::size_t position, ValueDisplay values)
    -> std::string
{
    const TraceRow &row = trace.rows[position - 1];
    std::string out;
    out.reserve(row.source.size() + row.text.size() + 192);
    out.append("{\"schema_version\":");
    out.append(std::format("{}", SCHEMA_VERSION));
    out.append(R"(,"record":"trace_line","trace":)");
    out.append(std::format("{}", ordinal));
    out.append(",\"rank\":");
    out.append(std::format("{}", trace.rank));
    out.append(",\"position\":");
    out.append(std::format("{}", position));
    out.append(",\"source\":");
    out.append(DumpString(row.source));
    out.append(",\"kind\":");
    out.append(DumpString(row.array_element ? "element" : "line"));
    out.append(",\"line\":");
    out.append(std::format("{}", row.line));
    out.append(",\"text\":");
    out.append(DumpText(row.text, values));
    if (values == ValueDisplay::Masked)
    {
        out.push_back('}');
        return out;
    }
    out.append(",\"trace_id\":");
    out.append(DumpString(trace.trace_id));
    out.append(",\"span_id\":");
    out.append(row.span_id.empty() ? std::string{"null"} : DumpString(row.span_id));
    out.push_back('}');
    return out;
}

auto RenderEventTypeJson(const OverviewResults &results, const EventTypeRow &row, std::size_t rank, ValueDisplay values)
    -> std::string
{
    std::string out;
    out.reserve(row.source.size() + row.text.size() + row.key.size() + 192);
    out.append("{\"schema_version\":");
    out.append(std::format("{}", SCHEMA_VERSION));
    out.append(R"(,"record":"event_type","rank":)");
    out.append(std::format("{}", rank));
    out.append(",\"count\":");
    out.append(std::format("{}", row.count));
    out.append(",\"source\":");
    out.append(DumpString(row.source));
    out.append(",\"kind\":");
    out.append(DumpString(row.array_element ? "element" : "line"));
    out.append(",\"line\":");
    out.append(std::format("{}", row.line));
    out.append(",\"text\":");
    out.append(DumpText(row.text, values));
    out.append(",\"key\":");
    out.append(DumpString(values == ValueDisplay::Masked ? nesso::parser::MaskEmails(row.key) : row.key));
    out.append(",\"first_seen\":");
    out.append(std::format("{}", row.first_seen));
    out.append(",\"last_seen\":");
    out.append(std::format("{}", row.last_seen));
    out.append(",\"lines\":");
    out.append(std::format("{}", results.lines));
    out.append(",\"types\":");
    out.append(std::format("{}", results.types));
    out.push_back('}');
    return out;
}

auto PrintedText(std::string_view text, ValueDisplay values) -> std::string
{
    return nlohmann::json::parse(DumpText(text, values)).get<std::string>();
}

// Bytes of the UTF-8 sequence `lead` starts. `PrintedText` is valid UTF-8.
static auto SequenceLength(unsigned char lead) -> std::size_t
{
    if (lead < 0x80U)
    {
        return 1;
    }
    if (lead < 0xE0U)
    {
        return 2;
    }
    return lead < 0xF0U ? 3 : 4;
}

// The longest prefix of valid UTF-8 `text` whose escaped JSON string body is at
// most `room` bytes. Each code point is escaped on its own, so the sizes add up.
static auto FittingPrefix(std::string_view text, std::size_t room) -> std::string_view
{
    std::size_t end = 0;
    std::size_t used = 0;
    while (end < text.size())
    {
        const std::size_t length = std::min(SequenceLength(static_cast<unsigned char>(text[end])), text.size() - end);
        const std::size_t escaped = DumpString(text.substr(end, length)).size() - 2;
        if (used + escaped > room)
        {
            break;
        }
        used += escaped;
        end += length;
    }
    return text.substr(0, end);
}

// One compact row. `quoted_text` is the JSON string of its text. The row names
// its source only when the rows do not share one.
static auto CompactRow(const EventTypeRow &row, std::size_t rank, std::string_view quoted_text, bool with_source)
    -> std::string
{
    std::string out = std::format(R"({{"rank":{},"count":{},"first_seen":{},"last_seen":{},)", rank, row.count,
                                  row.first_seen, row.last_seen);
    if (with_source)
    {
        out.append(R"("source":)");
        out.append(DumpString(row.source));
        out.push_back(',');
    }
    out.append(std::format(R"("line":{},"text":{}}})", row.line, quoted_text));
    return out;
}

// True when there is a row and every row has the source of the first.
static auto SharesOneSource(const std::vector<EventTypeRow> &rows) -> bool
{
    return !rows.empty() && std::ranges::all_of(rows, [&rows](const EventTypeRow &row) -> bool
                                                { return row.source == rows.front().source; });
}

static auto OverviewTail(std::uint64_t omitted, bool truncated) -> std::string
{
    return std::format(R"(],"omitted":{},"truncated":{}}})", omitted, truncated);
}

auto RenderOverviewJson(const OverviewResults &results, EventOrder order, ValueDisplay values, std::size_t max_bytes)
    -> std::string
{
    std::string out =
        std::format(R"({{"schema_version":{},"record":"overview","by":"{}","lines":{},"types":{})", SCHEMA_VERSION,
                    order == EventOrder::New ? "new" : "rare", results.lines, results.types);
    // The layout is decided over every ranked row, printed or not. A shared
    // source is charged to the first row and printed only with it.
    const bool shared = SharesOneSource(results.rows);
    constexpr std::string_view rows_key = R"(,"rows":[)";
    const std::string opening = shared
                                    ? R"(,"source":)" + DumpString(results.rows.front().source) + std::string{rows_key}
                                    : std::string{rows_key};
    std::size_t printed = 0;
    bool truncated = false;
    for (const EventTypeRow &row : results.rows)
    {
        const std::string_view separator = printed == 0 ? std::string_view{opening} : ",";
        const std::uint64_t omitted = results.types - (printed + 1);
        const std::string text = PrintedText(row.text, values);
        const std::string quoted = DumpString(text);
        const std::string whole = CompactRow(row, printed + 1, quoted, !shared);
        if (out.size() + separator.size() + whole.size() + OverviewTail(omitted, false).size() <= max_bytes)
        {
            out.append(separator);
            out.append(whole);
            ++printed;
            continue;
        }
        truncated = true;
        const std::size_t fixed = out.size() + separator.size() +
                                  CompactRow(row, printed + 1, R"("")", !shared).size() +
                                  OverviewTail(omitted, true).size();
        // The cut text is shorter than the whole one, so an empty text is
        // never kept as if it were cut.
        const std::size_t escaped = quoted.size() - 2;
        if (fixed <= max_bytes && escaped > 0)
        {
            out.append(separator);
            out.append(CompactRow(row, printed + 1,
                                  DumpString(FittingPrefix(text, std::min(max_bytes - fixed, escaped - 1))), !shared));
            ++printed;
        }
        break;
    }
    if (printed == 0)
    {
        out.append(rows_key);
    }
    out.append(OverviewTail(results.types - printed, truncated));
    return out;
}

} // namespace nesso::cli

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <nesso/field_filter.hpp>

#include <parser/json_fields.hpp>
#include <parser/line_header.hpp>

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace nesso
{

static auto StripLevelWrapper(std::string_view level) noexcept -> std::string_view
{
    if (!level.empty() && (level.front() == '[' || level.front() == '<'))
    {
        level.remove_prefix(1);
    }
    if (!level.empty() && (level.back() == ']' || level.back() == '>' || level.back() == ':'))
    {
        level.remove_suffix(1);
    }
    return level;
}

auto FieldsOf(std::string_view text, const parser::JsonHeaderFields &json) noexcept -> LineFields
{
    parser::HeaderFields fields = parser::ReadHeaderFields(text);
    const bool level_from_text = json.level.empty();
    parser::ApplyJsonHeaderFields(fields, json);
    return {.host = fields.host,
            .level = level_from_text ? StripLevelWrapper(fields.level) : fields.level,
            .service = fields.service,
            .trace_id = fields.trace_id};
}

static auto Fold(char character) noexcept -> char
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

static auto SameBytes(std::string_view left, std::string_view right) noexcept -> bool { return left == right; }

static auto SameIgnoringCase(std::string_view left, std::string_view right) noexcept -> bool
{
    return std::ranges::equal(left, right, [](char first, char second) -> bool { return Fold(first) == Fold(second); });
}

using Equal = bool (*)(std::string_view, std::string_view) noexcept;

// An empty list does not filter. A line without a value never passes a list.
static auto Passes(const std::vector<std::string> &wanted, std::string_view value, Equal equal) noexcept -> bool
{
    if (wanted.empty())
    {
        return true;
    }
    return !value.empty() &&
           std::ranges::any_of(wanted, [value, equal](const std::string &item) -> bool { return equal(item, value); });
}

auto Matches(const FieldFilter &filter, const LineFields &fields) noexcept -> bool
{
    return Passes(filter.host, fields.host, SameBytes) && Passes(filter.level, fields.level, SameIgnoringCase) &&
           Passes(filter.service, fields.service, SameBytes) && Passes(filter.trace, fields.trace_id, SameBytes);
}

static auto LinePhrase(size_t count) -> std::string
{
    return std::format("{} {}", count, count == 1 ? "line" : "lines");
}

auto FormatFilterSummary(const FilterCounts &counts) -> std::string
{
    if (!counts.active)
    {
        return {};
    }
    std::string text = std::format("Filters kept {} of {}.", counts.kept, LinePhrase(counts.total));
    if (counts.unverified > 0)
    {
        text += std::format(" {} unverified: the source could not be read again.", LinePhrase(counts.unverified));
    }
    return text;
}

} // namespace nesso

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/mcp_render.hpp>
#include <cli/render_json.hpp>
#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>

namespace nesso::cli
{

// Bytes of the control character `rest` starts with, or 0 when it starts with
// anything else.
static auto ControlLength(std::string_view rest) -> std::size_t
{
    const auto lead = static_cast<unsigned char>(rest.front());
    if (lead < 0x20U || lead == 0x7FU)
    {
        return 1;
    }
    // U+0080 to U+009F are C2 80 to C2 9F.
    if (lead == 0xC2U && rest.size() > 1 && static_cast<unsigned char>(rest[1]) <= 0x9FU)
    {
        return 2;
    }
    if (rest.starts_with("\xE2\x80\xA8") || rest.starts_with("\xE2\x80\xA9"))
    {
        return 3;
    }
    return 0;
}

auto OneLine(std::string_view text) -> std::string
{
    std::string out;
    out.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size())
    {
        const std::size_t length = ControlLength(text.substr(index));
        if (length == 0)
        {
            out.push_back(text[index]);
            ++index;
            continue;
        }
        out.push_back(' ');
        index += length;
    }
    return out;
}

// Decimals of a text-row score.
constexpr std::size_t ROW_SCORE_DECIMALS = 2;
// Room for the shortest scientific form of any float, such as -1.1754944e-38.
constexpr std::size_t ROW_SCORE_BUFFER = 32;

namespace
{
// A non-negative decimal as its integer digits (at least one) and its fraction digits.
struct DecimalParts
{
    std::string whole;
    std::string fraction;
};
} // namespace

// `scientific`, a non-negative `d.ddde±XX` that to_chars wrote, in positional form.
static auto SplitScientific(std::string_view scientific) -> DecimalParts
{
    const std::size_t exponent_at = scientific.find('e');
    std::string significand{scientific.substr(0, exponent_at)};
    std::erase(significand, '.');
    std::string_view exponent_text = scientific.substr(exponent_at + 1);
    if (exponent_text.starts_with('+'))
    {
        exponent_text.remove_prefix(1);
    }
    int exponent = 0;
    const char *const first = std::to_address(exponent_text.begin());
    const char *const last = std::to_address(exponent_text.end());
    const std::from_chars_result parsed = std::from_chars(first, last, exponent);
    if (parsed.ec != std::errc{})
    {
        return {.whole = "0", .fraction = {}};
    }
    // Digits before the point: the first significand digit is at 10^exponent.
    const std::ptrdiff_t integer_digits = static_cast<std::ptrdiff_t>(exponent) + 1;
    const auto size = static_cast<std::ptrdiff_t>(significand.size());
    if (integer_digits <= 0)
    {
        return {.whole = "0", .fraction = std::string(static_cast<std::size_t>(-integer_digits), '0') + significand};
    }
    if (integer_digits >= size)
    {
        return {.whole = significand + std::string(static_cast<std::size_t>(integer_digits - size), '0'),
                .fraction = {}};
    }
    const auto split = static_cast<std::size_t>(integer_digits);
    return {.whole = significand.substr(0, split), .fraction = significand.substr(split)};
}

// Adds one unit in the last place of the decimal digits in `digits`.
static void IncrementDigits(std::string &digits)
{
    for (char &digit : std::views::reverse(digits))
    {
        if (digit != '9')
        {
            ++digit;
            return;
        }
        digit = '0';
    }
    digits.insert(digits.begin(), '1');
}

auto FormatRowScore(float score) -> std::string
{
    std::array<char, ROW_SCORE_BUFFER> buffer{};
    if (!std::isfinite(score))
    {
        const std::to_chars_result result = std::to_chars(buffer.data(), std::to_address(buffer.end()), score);
        return {buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())};
    }
    // The shortest round-trip digits, as --json prints them. The fixed form
    // would print every digit of a large float's exact value instead.
    const std::to_chars_result result =
        std::to_chars(buffer.data(), std::to_address(buffer.end()), std::fabs(score), std::chars_format::scientific);
    const DecimalParts parts = SplitScientific({buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())});
    std::string digits = parts.whole;
    std::string fraction = parts.fraction;
    // One digit past the kept ones decides; 5 rounds away from zero.
    fraction.resize(ROW_SCORE_DECIMALS + 1, '0');
    const bool round_up = fraction.back() >= '5';
    fraction.pop_back();
    digits += fraction;
    if (round_up)
    {
        IncrementDigits(digits);
    }
    const bool zero = digits.find_first_not_of('0') == std::string::npos;
    digits.insert(digits.size() - ROW_SCORE_DECIMALS, 1, '.');
    if (std::signbit(score) && !zero)
    {
        digits.insert(digits.begin(), '-');
    }
    return digits;
}

auto WeakMatchFooter(const TextResults &results) -> std::string
{
    if (results.matches.empty())
    {
        return {};
    }
    const TextMatch &best = results.matches.front();
    // isless is false for NaN, so a score that is not a number gets no footer.
    if (best.mode != "hybrid" || !std::isless(best.score, WEAK_MATCH_SCORE))
    {
        return {};
    }
    return std::format("Weak matches: best score {} is under {}; try other words or overview.",
                       FormatRowScore(best.score), FormatRowScore(WEAK_MATCH_SCORE));
}

static void AppendRepeatMark(std::string &out, const TextMatch &match)
{
    if (match.repeats <= 1)
    {
        return;
    }
    out.append(std::format(" x{}", match.repeats));
    if (match.also_lines.empty())
    {
        return;
    }
    out.append(" also ");
    bool first = true;
    for (const std::uint64_t line : match.also_lines)
    {
        if (!first)
        {
            out.push_back(',');
        }
        first = false;
        out.append(std::format("{}", line));
    }
    if (match.also_lines.size() < static_cast<std::size_t>(match.repeats - 1))
    {
        out.append(",...");
    }
}

auto RenderCompactRows(const TextResults &results, bool group, ValueDisplay values) -> std::string
{
    std::string out;
    const std::string *previous = nullptr;
    for (const TextMatch &match : results.matches)
    {
        if (previous == nullptr || *previous != match.source)
        {
            out.append(out.empty() ? "== " : "\n== ");
            out.append(OneLine(PrintedText(match.source, ValueDisplay::Shown)));
        }
        previous = &match.source;
        out.append(std::format("\n{}:", match.line));
        out.append(FormatRowScore(match.score));
        out.push_back(':');
        out.append(OneLine(PrintedText(match.text, values)));
        if (group && match.occurrences > 1)
        {
            out.append(std::format(" x{}", match.occurrences));
        }
        else
        {
            AppendRepeatMark(out, match);
        }
    }
    if (const std::string footer = WeakMatchFooter(results); !footer.empty())
    {
        out.push_back('\n');
        out.append(footer);
    }
    return out;
}

} // namespace nesso::cli

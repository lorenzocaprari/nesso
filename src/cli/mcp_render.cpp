// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/mcp_render.hpp>
#include <cli/render_json.hpp>
#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>

#include <cstddef>
#include <format>
#include <string>
#include <string_view>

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
        out.append(OneLine(PrintedText(match.text, values)));
        if (group && match.occurrences > 1)
        {
            out.append(std::format(" x{}", match.occurrences));
        }
    }
    return out;
}

} // namespace nesso::cli

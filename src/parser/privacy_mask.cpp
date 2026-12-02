// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <parser/privacy_mask.hpp>

#include <parser/template_mask.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace nesso::parser
{

static auto IsAlnum(char character) noexcept -> bool
{
    return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z');
}

static auto IsLocalByte(char character) noexcept -> bool
{
    return IsAlnum(character) || character == '.' || character == '_' || character == '%' || character == '+' ||
           character == '-';
}

static auto IsLabelByte(char character) noexcept -> bool { return IsAlnum(character) || character == '-'; }

static auto PlaceholderAt(std::string_view text, std::size_t index) noexcept -> bool
{
    return text.substr(index).starts_with(MASKED_TOKEN);
}

static auto PlaceholderEndsAt(std::string_view text, std::size_t end) noexcept -> bool
{
    return end >= MASKED_TOKEN.size() && PlaceholderAt(text, end - MASKED_TOKEN.size());
}

// Start of the local part that ends at `sign` (an `@`), or `sign` when there is none.
static auto LocalStart(std::string_view text, std::size_t sign) noexcept -> std::size_t
{
    std::size_t start = sign;
    while (start > 0)
    {
        if (PlaceholderEndsAt(text, start))
        {
            start -= MASKED_TOKEN.size();
        }
        else if (IsLocalByte(text[start - 1]))
        {
            --start;
        }
        else
        {
            break;
        }
    }
    while (start < sign && text[start] == '.')
    {
        ++start;
    }
    return start;
}

// End of one label that starts at `index`, or `index` when there is none.
static auto LabelEnd(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    std::size_t end = index;
    while (end < text.size())
    {
        if (PlaceholderAt(text, end))
        {
            end += MASKED_TOKEN.size();
        }
        else if (IsLabelByte(text[end]))
        {
            ++end;
        }
        else
        {
            break;
        }
    }
    return end;
}

// End of the dotted domain that starts at `index`, or `index` when there is none.
static auto DomainEnd(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    std::size_t end = LabelEnd(text, index);
    if (end == index)
    {
        return index;
    }
    while (end + 1 < text.size() && text[end] == '.')
    {
        const std::size_t next = LabelEnd(text, end + 1);
        if (next == end + 1)
        {
            break;
        }
        end = next;
    }
    return end;
}

namespace
{
struct Span
{
    std::size_t begin = 0;
    std::size_t end = 0;
};
} // namespace

auto MaskEmails(std::string_view text) -> std::string
{
    std::vector<Span> spans;
    for (std::size_t sign = text.find('@'); sign != std::string_view::npos; sign = text.find('@', sign + 1))
    {
        std::size_t begin = LocalStart(text, sign);
        std::size_t end = DomainEnd(text, sign + 1);
        if (begin == sign || end == sign + 1)
        {
            continue;
        }
        // An `@` right before this address would get its `<*>` as a domain
        // (`q@_a@b`), so that address is part of this one.
        while (begin > 0 && text[begin - 1] == '@')
        {
            const std::size_t outer = LocalStart(text, begin - 1);
            if (outer == begin - 1)
            {
                break;
            }
            begin = outer;
        }
        // The local part reached back into an earlier address: one span.
        while (!spans.empty() && begin < spans.back().end)
        {
            begin = std::min(begin, spans.back().begin);
            end = std::max(end, spans.back().end);
            spans.pop_back();
        }
        spans.push_back({.begin = begin, .end = end});
    }
    if (spans.empty())
    {
        return std::string{text};
    }
    std::string masked;
    masked.reserve(text.size());
    std::size_t copied = 0;
    for (const Span &span : spans)
    {
        masked.append(text.substr(copied, span.begin - copied));
        masked.append(MASKED_TOKEN);
        copied = span.end;
    }
    masked.append(text.substr(copied));
    return masked;
}

auto PrivacyMask(std::string_view text) -> std::string { return MaskEmails(MaskTemplate(text)); }

} // namespace nesso::parser

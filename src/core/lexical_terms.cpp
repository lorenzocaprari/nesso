// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <core/lexical_terms.hpp>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::core
{

static auto IsAsciiUpper(unsigned char byte) noexcept -> bool { return byte >= 'A' && byte <= 'Z'; }

static auto IsAsciiLower(unsigned char byte) noexcept -> bool { return byte >= 'a' && byte <= 'z'; }

static auto IsAsciiDigit(unsigned char byte) noexcept -> bool { return byte >= '0' && byte <= '9'; }

static auto IsTermByte(unsigned char byte) noexcept -> bool
{
    return IsAsciiUpper(byte) || IsAsciiLower(byte) || IsAsciiDigit(byte) || byte >= 0x80U;
}

static auto IsJoiner(unsigned char byte) noexcept -> bool
{
    return byte == '-' || byte == '_' || byte == '.' || byte == ':';
}

static auto AsciiLower(unsigned char byte) noexcept -> char
{
    if (IsAsciiUpper(byte))
    {
        return static_cast<char>(byte - 'A' + 'a');
    }
    return static_cast<char>(byte);
}

// `append(begin, end)` receives each term as a byte range of `text`.
template <typename Append>
static void AppendRun(Append &append, std::string_view text, std::size_t begin, std::size_t end)
{
    std::size_t piece_begin = begin;
    for (std::size_t index = begin + 1; index < end; ++index)
    {
        const auto current = static_cast<unsigned char>(text[index]);
        const auto previous = static_cast<unsigned char>(text[index - 1]);
        // Lowercase then uppercase is the camelCase hump. Acronyms stay intact:
        // splitting them would turn `IPv4` into `i` and `pv4`.
        if (IsAsciiUpper(current) && IsAsciiLower(previous))
        {
            append(piece_begin, index);
            piece_begin = index;
        }
    }
    append(piece_begin, end);
}

// The one scan behind `LexicalTerms` and `LexicalTermsInto`, so both give the
// same terms in the same order.
template <typename Append> static void ScanTerms(std::string_view text, Append &append)
{
    const std::size_t size = text.size();
    std::size_t index = 0;
    while (index < size)
    {
        if (!IsTermByte(static_cast<unsigned char>(text[index])))
        {
            ++index;
            continue;
        }

        const std::size_t group_begin = index;
        std::size_t runs = 0;
        while (index < size && IsTermByte(static_cast<unsigned char>(text[index])))
        {
            const std::size_t run_begin = index;
            while (index < size && IsTermByte(static_cast<unsigned char>(text[index])))
            {
                ++index;
            }
            AppendRun(append, text, run_begin, index);
            ++runs;

            std::size_t after_joiners = index;
            while (after_joiners < size && IsJoiner(static_cast<unsigned char>(text[after_joiners])))
            {
                ++after_joiners;
            }
            if (after_joiners > index && after_joiners < size &&
                IsTermByte(static_cast<unsigned char>(text[after_joiners])))
            {
                index = after_joiners;
                continue;
            }
            break;
        }

        if (runs >= 2)
        {
            append(group_begin, index);
        }
    }
}

auto LexicalTerms(std::string_view text) -> std::vector<std::string>
{
    std::vector<std::string> terms;
    auto append = [&terms, text](std::size_t begin, std::size_t end) -> void
    {
        std::string out(end - begin, '\0');
        for (std::size_t index = begin; index < end; ++index)
        {
            out[index - begin] = AsciiLower(static_cast<unsigned char>(text[index]));
        }
        terms.push_back(std::move(out));
    };
    ScanTerms(text, append);
    return terms;
}

auto LexicalTermScratch::Terms() const noexcept -> std::span<const std::string_view> { return views_; }

auto LexicalTermsInto(std::string_view text, LexicalTermScratch &scratch) -> std::span<const std::string_view>
{
    scratch.bytes_.clear();
    scratch.spans_.clear();
    scratch.views_.clear();
    auto append = [&scratch, text](std::size_t begin, std::size_t end) -> void
    {
        scratch.spans_.emplace_back(scratch.bytes_.size(), end - begin);
        for (std::size_t index = begin; index < end; ++index)
        {
            scratch.bytes_.push_back(AsciiLower(static_cast<unsigned char>(text[index])));
        }
    };
    ScanTerms(text, append);
    // Views are made only after the scan: appending can move the buffer.
    const std::string_view bytes{scratch.bytes_};
    for (const auto &[offset, length] : scratch.spans_)
    {
        scratch.views_.push_back(bytes.substr(offset, length));
    }
    return scratch.views_;
}

auto TermByteLess(std::string_view left, std::string_view right) noexcept -> bool
{
    const std::size_t count = left.size() < right.size() ? left.size() : right.size();
    for (std::size_t index = 0; index < count; ++index)
    {
        const auto left_byte = static_cast<unsigned char>(left[index]);
        const auto right_byte = static_cast<unsigned char>(right[index]);
        if (left_byte != right_byte)
        {
            return left_byte < right_byte;
        }
    }
    return left.size() < right.size();
}

} // namespace nesso::core

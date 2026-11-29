// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <parser/line_header.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <utility>

namespace nesso::parser
{

static constexpr std::size_t NO_MATCH = std::string_view::npos;
static constexpr std::size_t MAX_PREFIX_TOKEN = 128;
static constexpr std::size_t MAX_FIELD_BYTES = 128;
static constexpr std::size_t MAX_TAG_NAME = 96;
static constexpr std::size_t MAX_PIPE_FIELD = 64;

static auto IsDigit(char character) noexcept -> bool { return character >= '0' && character <= '9'; }

static auto IsUpper(char character) noexcept -> bool { return character >= 'A' && character <= 'Z'; }

static auto IsLetter(char character) noexcept -> bool
{
    return IsUpper(character) || (character >= 'a' && character <= 'z');
}

static auto IsBlank(char character) noexcept -> bool { return character == ' ' || character == '\t'; }

static auto Lower(char character) noexcept -> char
{
    return IsUpper(character) ? static_cast<char>(character - 'A' + 'a') : character;
}

static auto At(std::string_view text, std::size_t index, char character) noexcept -> bool
{
    return index < text.size() && text[index] == character;
}

// A token ends at the end of the line or before a blank or a `|`.
static auto IsBoundary(std::string_view text, std::size_t index) noexcept -> bool
{
    return index == text.size() || (index < text.size() && (IsBlank(text[index]) || text[index] == '|'));
}

// Exactly `count` digits at `index` whose value is in [low, high].
static auto ReadNumber(std::string_view text, std::size_t index, std::size_t count, int low, int high) noexcept -> bool
{
    if (index > text.size() || count > text.size() - index)
    {
        return false;
    }
    int value = 0;
    for (std::size_t offset = 0; offset < count; ++offset)
    {
        const char character = text[index + offset];
        if (!IsDigit(character))
        {
            return false;
        }
        value = (value * 10) + (character - '0');
    }
    return value >= low && value <= high;
}

static auto DigitRun(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    std::size_t end = index;
    while (end < text.size() && IsDigit(text[end]))
    {
        ++end;
    }
    return end - index;
}

static auto MatchWord(std::string_view text, std::size_t index, std::string_view word) noexcept -> bool
{
    return index <= text.size() && text.substr(index, word.size()) == word;
}

// `Jan` to `Dec`, case-exact.
static auto MatchMonthName(std::string_view text, std::size_t index) noexcept -> bool
{
    static constexpr std::array<std::string_view, 12> MONTHS{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                             "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    return std::ranges::any_of(MONTHS, [&](std::string_view month) -> bool { return MatchWord(text, index, month); });
}

static auto MatchWeekdayName(std::string_view text, std::size_t index) noexcept -> bool
{
    static constexpr std::array<std::string_view, 7> DAYS{"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    return std::ranges::any_of(DAYS, [&](std::string_view day) -> bool { return MatchWord(text, index, day); });
}

// `YYYY-MM-DD`.
static auto MatchIsoDate(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (ReadNumber(text, index, 4, 0, 9999) && At(text, index + 4, '-') && ReadNumber(text, index + 5, 2, 1, 12) &&
        At(text, index + 7, '-') && ReadNumber(text, index + 8, 2, 1, 31))
    {
        return index + 10;
    }
    return NO_MATCH;
}

// `YYYY.MM.DD`.
static auto MatchDottedDate(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (ReadNumber(text, index, 4, 0, 9999) && At(text, index + 4, '.') && ReadNumber(text, index + 5, 2, 1, 12) &&
        At(text, index + 7, '.') && ReadNumber(text, index + 8, 2, 1, 31))
    {
        return index + 10;
    }
    return NO_MATCH;
}

// `.` or `,` and 1 to 9 digits, or nothing.
static auto SkipFraction(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (!At(text, index, '.') && !At(text, index, ','))
    {
        return index;
    }
    const std::size_t digits = DigitRun(text, index + 1);
    return digits >= 1 && digits <= 9 ? index + 1 + digits : index;
}

// `HH:MM:SS` with an optional fraction.
static auto MatchClock(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (ReadNumber(text, index, 2, 0, 23) && At(text, index + 2, ':') && ReadNumber(text, index + 3, 2, 0, 59) &&
        At(text, index + 5, ':') && ReadNumber(text, index + 6, 2, 0, 60))
    {
        return SkipFraction(text, index + 8);
    }
    return NO_MATCH;
}

// `Z`, `+HH:MM`, `+HHMM`, or nothing.
static auto SkipZone(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (At(text, index, 'Z'))
    {
        return index + 1;
    }
    if (!At(text, index, '+') && !At(text, index, '-'))
    {
        return index;
    }
    if (!ReadNumber(text, index + 1, 2, 0, 23))
    {
        return index;
    }
    const std::size_t minutes = At(text, index + 3, ':') ? index + 4 : index + 3;
    return ReadNumber(text, minutes, 2, 0, 59) ? minutes + 2 : index;
}

// `YYYY-MM-DD` and `T` or a space and a clock, with an optional zone.
static auto MatchIsoTimestamp(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    const std::size_t date = MatchIsoDate(text, index);
    if (date == NO_MATCH || !(At(text, date, 'T') || At(text, date, ' ')))
    {
        return NO_MATCH;
    }
    const std::size_t clock = MatchClock(text, date + 1);
    return clock == NO_MATCH ? NO_MATCH : SkipZone(text, clock);
}

// RFC 3164 `Mmm D HH:MM:SS` (one or two blanks before a one-digit day), with
// an optional year.
static auto MatchSyslogTimestamp(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (!MatchMonthName(text, index) || !At(text, index + 3, ' '))
    {
        return NO_MATCH;
    }
    std::size_t cursor = index + 4;
    if (At(text, cursor, ' '))
    {
        ++cursor;
    }
    const std::size_t digits = DigitRun(text, cursor);
    if (digits < 1 || digits > 2 || !ReadNumber(text, cursor, digits, 1, 31) || !At(text, cursor + digits, ' '))
    {
        return NO_MATCH;
    }
    const std::size_t clock = MatchClock(text, cursor + digits + 1);
    if (clock == NO_MATCH)
    {
        return NO_MATCH;
    }
    if (At(text, clock, ' ') && ReadNumber(text, clock + 1, 4, 0, 9999) && IsBoundary(text, clock + 5))
    {
        return clock + 5;
    }
    return clock;
}

// `Www Mmm DD HH:MM:SS YYYY`.
static auto MatchCtime(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (!MatchWeekdayName(text, index) || !At(text, index + 3, ' ') || !MatchMonthName(text, index + 4) ||
        !At(text, index + 7, ' ') || !ReadNumber(text, index + 8, 2, 1, 31) || !At(text, index + 10, ' '))
    {
        return NO_MATCH;
    }
    const std::size_t clock = MatchClock(text, index + 11);
    if (clock == NO_MATCH || !At(text, clock, ' ') || !ReadNumber(text, clock + 1, 4, 0, 9999))
    {
        return NO_MATCH;
    }
    return clock + 5;
}

// `DD/Mmm/YYYY:HH:MM:SS +zzzz`.
static auto MatchCommonLogTime(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (!ReadNumber(text, index, 2, 1, 31) || !At(text, index + 2, '/') || !MatchMonthName(text, index + 3) ||
        !At(text, index + 6, '/') || !ReadNumber(text, index + 7, 4, 0, 9999) || !At(text, index + 11, ':'))
    {
        return NO_MATCH;
    }
    const std::size_t clock = MatchClock(text, index + 12);
    if (clock == NO_MATCH || !At(text, clock, ' '))
    {
        return NO_MATCH;
    }
    const std::size_t zone = SkipZone(text, clock + 1);
    return zone == clock + 1 ? NO_MATCH : zone;
}

// One of the timestamps above inside `[` and `]`.
static auto MatchBracketTimestamp(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (!At(text, index, '['))
    {
        return NO_MATCH;
    }
    for (const auto match : {MatchIsoTimestamp, MatchCtime, MatchCommonLogTime})
    {
        const std::size_t end = match(text, index + 1);
        if (end != NO_MATCH && At(text, end, ']'))
        {
            return end + 1;
        }
    }
    return NO_MATCH;
}

// A 10- or 13-digit epoch, then blanks and a date. The date is part of the
// match.
static auto MatchEpoch(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    const std::size_t digits = DigitRun(text, index);
    if ((digits != 10 && digits != 13) || !IsBlank(index + digits < text.size() ? text[index + digits] : '\0'))
    {
        return NO_MATCH;
    }
    std::size_t date = index + digits;
    while (date < text.size() && IsBlank(text[date]))
    {
        ++date;
    }
    for (const auto match : {MatchSyslogTimestamp, MatchIsoTimestamp, MatchIsoDate, MatchDottedDate})
    {
        if (const std::size_t end = match(text, date); end != NO_MATCH && IsBoundary(text, end))
        {
            return end;
        }
    }
    return NO_MATCH;
}

// 1 or 2 digits at `index` with a value in [low, high]. Returns the end.
static auto ReadShortNumber(std::string_view text, std::size_t index, int high) noexcept -> std::size_t
{
    const std::size_t digits = DigitRun(text, index);
    return digits >= 1 && digits <= 2 && ReadNumber(text, index, digits, 0, high) ? index + digits : NO_MATCH;
}

// `H:M:S`, each field 1 or 2 digits.
static auto MatchLooseClock(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    const std::size_t hours = ReadShortNumber(text, index, 23);
    if (hours == NO_MATCH || !At(text, hours, ':'))
    {
        return NO_MATCH;
    }
    const std::size_t minutes = ReadShortNumber(text, hours + 1, 59);
    if (minutes == NO_MATCH || !At(text, minutes, ':'))
    {
        return NO_MATCH;
    }
    return ReadShortNumber(text, minutes + 1, 60);
}

// `YYMMDD HHMMSS`, or `YYYYMMDD-H:M:S` (fields of 1 or 2 digits) with optional
// `:fff` or `.fff`.
static auto MatchCompactTimestamp(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (ReadNumber(text, index, 2, 0, 99) && ReadNumber(text, index + 2, 2, 1, 12) &&
        ReadNumber(text, index + 4, 2, 1, 31) && At(text, index + 6, ' ') && ReadNumber(text, index + 7, 2, 0, 23) &&
        ReadNumber(text, index + 9, 2, 0, 59) && ReadNumber(text, index + 11, 2, 0, 60) && IsBoundary(text, index + 13))
    {
        return index + 13;
    }
    if (!ReadNumber(text, index, 4, 0, 9999) || !ReadNumber(text, index + 4, 2, 1, 12) ||
        !ReadNumber(text, index + 6, 2, 1, 31) || !At(text, index + 8, '-'))
    {
        return NO_MATCH;
    }
    const std::size_t clock = MatchLooseClock(text, index + 9);
    if (clock == NO_MATCH)
    {
        return NO_MATCH;
    }
    const std::size_t millis = DigitRun(text, clock + 1);
    if ((At(text, clock, ':') || At(text, clock, '.')) && millis >= 1 && millis <= 6)
    {
        return clock + 1 + millis;
    }
    return clock;
}

namespace
{
struct Anchor
{
    std::size_t end = NO_MATCH;
    // An RFC 3164 timestamp: the next token is the host.
    bool host_next = false;
};
} // namespace

static auto MatchAnchor(std::string_view text, std::size_t index) noexcept -> Anchor
{
    if (const std::size_t end = MatchSyslogTimestamp(text, index); end != NO_MATCH)
    {
        return {.end = end, .host_next = true};
    }
    for (const auto match : {MatchIsoTimestamp, MatchBracketTimestamp, MatchEpoch, MatchCompactTimestamp})
    {
        if (const std::size_t end = match(text, index); end != NO_MATCH)
        {
            return {.end = end, .host_next = false};
        }
    }
    return {};
}

// `<N>`, 1 to 3 digits.
static auto SkipPriority(std::string_view text) noexcept -> std::size_t
{
    if (!At(text, 0, '<'))
    {
        return 0;
    }
    const std::size_t digits = DigitRun(text, 1);
    return digits >= 1 && digits <= 3 && At(text, 1 + digits, '>') ? digits + 2 : 0;
}

// `-` or an upper-case word of 2 to 16 bytes, a blank, then an epoch anchor.
// Returns where the epoch starts.
static auto SkipLabel(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    std::size_t end = index;
    if (At(text, index, '-'))
    {
        end = index + 1;
    }
    else if (index < text.size() && IsUpper(text[index]))
    {
        while (end < text.size() && (IsUpper(text[end]) || IsDigit(text[end]) || text[end] == '_') && end - index < 16)
        {
            ++end;
        }
        if (end - index < 2)
        {
            return NO_MATCH;
        }
    }
    else
    {
        return NO_MATCH;
    }
    if (!At(text, end, ' ') || MatchEpoch(text, end + 1) == NO_MATCH)
    {
        return NO_MATCH;
    }
    return end + 1;
}

// A token of up to 128 bytes that contains `.log`, blanks, then an ISO 8601
// date and time. Returns where the timestamp starts.
static auto SkipLogFileName(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    std::size_t end = index;
    while (end < text.size() && !IsBlank(text[end]) && end - index < MAX_PREFIX_TOKEN)
    {
        ++end;
    }
    if (end == index || end >= text.size() || !IsBlank(text[end]) || !text.substr(index, end - index).contains(".log"))
    {
        return NO_MATCH;
    }
    while (end < text.size() && IsBlank(text[end]))
    {
        ++end;
    }
    return MatchIsoTimestamp(text, end) == NO_MATCH ? NO_MATCH : end;
}

// One RFC 5424 structured-data element list: `-`, or `[...]` blocks that
// honor `\]`.
static auto SkipStructuredData(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (At(text, index, '-'))
    {
        return index + 1;
    }
    std::size_t cursor = index;
    while (At(text, cursor, '['))
    {
        ++cursor;
        while (cursor < text.size() && text[cursor] != ']')
        {
            cursor += text[cursor] == '\\' ? std::size_t{2} : std::size_t{1};
        }
        if (cursor >= text.size())
        {
            return NO_MATCH;
        }
        ++cursor;
    }
    return cursor == index ? NO_MATCH : cursor;
}

namespace
{
// RFC 5424 header spans. `header_end` is `NO_MATCH` when the header is not
// this shape. APP-NAME stays in the message, so it is not a span here.
struct Rfc5424
{
    std::size_t header_end = NO_MATCH;
    std::size_t time_begin = NO_MATCH;
    std::size_t time_end = NO_MATCH;
    std::size_t host_begin = NO_MATCH;
    std::size_t host_end = NO_MATCH;
};
} // namespace

// RFC 5424 after the priority: `1 TIMESTAMP HOST APP PROCID MSGID SD`. The
// header ends after HOST: APP-NAME is a program name and stays in the message.
static auto MatchRfc5424(std::string_view text, std::size_t index) noexcept -> Rfc5424
{
    if (!At(text, index, '1') || !At(text, index + 1, ' '))
    {
        return {};
    }
    const std::size_t time_begin = index + 2;
    const std::size_t time_end = At(text, time_begin, '-') ? time_begin + 1 : MatchIsoTimestamp(text, time_begin);
    if (time_end == NO_MATCH || !At(text, time_end, ' '))
    {
        return {};
    }
    std::size_t host_begin = NO_MATCH;
    std::size_t host_end = NO_MATCH;
    std::size_t cursor = time_end;
    for (int field = 0; field < 4; ++field)
    {
        const std::size_t start = ++cursor;
        while (cursor < text.size() && text[cursor] != ' ')
        {
            ++cursor;
        }
        if (cursor == start || cursor >= text.size())
        {
            return {};
        }
        if (field == 0)
        {
            host_begin = start;
            host_end = cursor;
        }
    }
    if (SkipStructuredData(text, cursor + 1) == NO_MATCH)
    {
        return {};
    }
    return {.header_end = host_end,
            .time_begin = time_begin,
            .time_end = time_end,
            .host_begin = host_begin,
            .host_end = host_end};
}

// Blanks, then an optional `|` or a `-` between blanks, then blanks.
static auto SkipSeparator(std::string_view text, std::size_t index, bool &pipe) noexcept -> std::size_t
{
    std::size_t cursor = index;
    while (cursor < text.size() && IsBlank(text[cursor]))
    {
        ++cursor;
    }
    if (At(text, cursor, '|'))
    {
        pipe = true;
        ++cursor;
    }
    else if (cursor > index && At(text, cursor, '-') && cursor + 1 < text.size() && IsBlank(text[cursor + 1]))
    {
        ++cursor;
    }
    while (cursor < text.size() && IsBlank(text[cursor]))
    {
        ++cursor;
    }
    return cursor;
}

static auto IsLevelWord(std::string_view word) noexcept -> bool
{
    static constexpr std::array<std::string_view, 17> LEVELS{
        "trace",  "debug", "dbg",      "info",  "notice", "warn",  "warning", "error",  "err",
        "severe", "crit",  "critical", "fatal", "alert",  "emerg", "panic",   "verbose"};
    if (word.empty() || word.size() > 8)
    {
        return false;
    }
    std::array<char, 8> lower{};
    std::ranges::transform(word, lower.begin(), Lower);
    const std::string_view folded{lower.data(), word.size()};
    return std::ranges::find(LEVELS, folded) != LEVELS.end();
}

// A level: bare, `[x]`, `<x>`, or `x:`.
static auto MatchLevel(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    char close = '\0';
    std::size_t start = index;
    if (At(text, index, '['))
    {
        close = ']';
        ++start;
    }
    else if (At(text, index, '<'))
    {
        close = '>';
        ++start;
    }
    std::size_t end = start;
    while (end < text.size() && IsLetter(text[end]))
    {
        ++end;
    }
    if (!IsLevelWord(text.substr(start, end - start)))
    {
        return NO_MATCH;
    }
    if (close != '\0')
    {
        return At(text, end, close) && IsBoundary(text, end + 1) ? end + 1 : NO_MATCH;
    }
    if (At(text, end, ':') && IsBoundary(text, end + 1))
    {
        return end + 1;
    }
    return IsBoundary(text, end) ? end : NO_MATCH;
}

static auto IsTagNameChar(char character) noexcept -> bool
{
    return IsLetter(character) || IsDigit(character) || character == '_' || character == '.' || character == '$' ||
           character == '/' || character == '@' || character == '-';
}

// `name`, an optional `(sub)`, an optional `[pid]`, and `:` before a blank.
static auto MatchTag(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (index >= text.size() || (!IsLetter(text[index]) && text[index] != '_'))
    {
        return NO_MATCH;
    }
    std::size_t cursor = index + 1;
    while (cursor < text.size() && IsTagNameChar(text[cursor]) && cursor - index < MAX_TAG_NAME)
    {
        ++cursor;
    }
    if (At(text, cursor, '('))
    {
        const std::size_t close = text.find(')', cursor);
        if (close == std::string_view::npos || close - cursor > MAX_FIELD_BYTES / 2 ||
            std::ranges::any_of(text.substr(cursor, close - cursor), IsBlank))
        {
            return NO_MATCH;
        }
        cursor = close + 1;
    }
    if (At(text, cursor, '['))
    {
        const std::size_t digits = DigitRun(text, cursor + 1);
        if (digits < 1 || digits > 10 || !At(text, cursor + 1 + digits, ']'))
        {
            return NO_MATCH;
        }
        cursor += digits + 2;
    }
    return At(text, cursor, ':') && (cursor + 1 == text.size() || IsBlank(text[cursor + 1])) ? cursor + 1 : NO_MATCH;
}

// `[...]`, up to 128 bytes, with no `[` inside.
static auto MatchBracketField(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    if (!At(text, index, '['))
    {
        return NO_MATCH;
    }
    const std::size_t close = text.find(']', index + 1);
    if (close == std::string_view::npos || close - index >= MAX_FIELD_BYTES ||
        text.substr(index + 1, close - index - 1).contains('[') || !IsBoundary(text, close + 1))
    {
        return NO_MATCH;
    }
    return close + 1;
}

// A dotted name such as `app.db` or `org.apache.Main$Inner`, with no dot
// leader (`..`).
static auto MatchComponent(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    std::size_t cursor = index;
    bool dot = false;
    bool letter = false;
    while (cursor < text.size() && cursor - index < MAX_FIELD_BYTES &&
           (IsLetter(text[cursor]) || IsDigit(text[cursor]) || text[cursor] == '_' || text[cursor] == '.' ||
            text[cursor] == '$'))
    {
        dot = dot || text[cursor] == '.';
        letter = letter || IsLetter(text[cursor]);
        ++cursor;
    }
    if (!dot || !letter || text[index] == '.' || text[cursor - 1] == '.' || !IsBoundary(text, cursor) ||
        text.substr(index, cursor - index).contains(".."))
    {
        return NO_MATCH;
    }
    return cursor;
}

// `YYYY-MM-DD-HH.MM.SS` with an optional fraction.
static auto MatchDashedTimestamp(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    const std::size_t date = MatchIsoDate(text, index);
    if (date == NO_MATCH || !At(text, date, '-') || !ReadNumber(text, date + 1, 2, 0, 23) || !At(text, date + 3, '.') ||
        !ReadNumber(text, date + 4, 2, 0, 59) || !At(text, date + 6, '.') || !ReadNumber(text, date + 7, 2, 0, 60))
    {
        return NO_MATCH;
    }
    return SkipFraction(text, date + 9);
}

// A date or time field after the anchor.
static auto MatchDateTimeField(std::string_view text, std::size_t index) noexcept -> Anchor
{
    if (const std::size_t end = MatchSyslogTimestamp(text, index); end != NO_MATCH && IsBoundary(text, end))
    {
        return {.end = end, .host_next = true};
    }
    for (const auto match : {MatchIsoTimestamp, MatchDashedTimestamp, MatchIsoDate, MatchDottedDate, MatchClock})
    {
        if (const std::size_t end = match(text, index); end != NO_MATCH && IsBoundary(text, end))
        {
            return {.end = end, .host_next = false};
        }
    }
    return {};
}

// 1 to 7 digits.
static auto MatchNumber(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    const std::size_t digits = DigitRun(text, index);
    return digits >= 1 && digits <= 7 && IsBoundary(text, index + digits) ? index + digits : NO_MATCH;
}

// An upper-case word of 2 to 10 bytes.
static auto MatchCapsWord(std::string_view text, std::size_t index) noexcept -> std::size_t
{
    std::size_t end = index;
    while (end < text.size() && IsUpper(text[end]))
    {
        ++end;
    }
    return end - index >= 2 && end - index <= 10 && IsBoundary(text, end) ? end : NO_MATCH;
}

// A host. After an RFC 3164 timestamp any token that does not end in `:`;
// otherwise letters and digits joined by `-`, `.`, `:`, `/`, or `_`, with at
// least one of each.
static auto MatchHost(std::string_view text, std::size_t index, bool any_token) noexcept -> std::size_t
{
    std::size_t end = index;
    bool letter = false;
    bool digit = false;
    while (end < text.size() && !IsBlank(text[end]) && text[end] != '|' && end - index < MAX_FIELD_BYTES)
    {
        const char character = text[end];
        const bool joiner =
            character == '-' || character == '.' || character == ':' || character == '/' || character == '_';
        if (!any_token && !IsLetter(character) && !IsDigit(character) && !joiner)
        {
            return NO_MATCH;
        }
        letter = letter || IsLetter(character);
        digit = digit || IsDigit(character);
        ++end;
    }
    if (end == index || !IsBoundary(text, end) || text[end - 1] == ':')
    {
        return NO_MATCH;
    }
    return any_token || (letter && digit) ? end : NO_MATCH;
}

namespace
{
struct FieldScan
{
    std::size_t position = 0;
    bool host_next = false;
};

enum class FieldKind : std::uint8_t
{
    None,
    // Timestamps, numbers, hosts, and `[...]` fields: cut with the header.
    Noise,
    // Levels, dotted components, and upper-case subsystem words: the message
    // starts here.
    Meaning,
    // A `program[pid]:` tag: the header ends after it.
    Tag
};

struct Field
{
    std::size_t end = NO_MATCH;
    FieldKind kind = FieldKind::None;
    // Set only for a host token. Other noise stays unlabeled.
    bool host = false;
};

struct FieldWalk
{
    std::size_t end = NO_MATCH;
    std::size_t host_begin = NO_MATCH;
    std::size_t host_end = NO_MATCH;
    std::size_t process_begin = NO_MATCH;
    std::size_t process_end = NO_MATCH;
};

struct Analysis
{
    bool whole = true;
    std::size_t header_end = 0;
    std::size_t time_begin = NO_MATCH;
    std::size_t time_end = NO_MATCH;
    std::size_t host_begin = NO_MATCH;
    std::size_t host_end = NO_MATCH;
    std::size_t level_begin = NO_MATCH;
    std::size_t level_end = NO_MATCH;
    std::size_t process_begin = NO_MATCH;
    std::size_t process_end = NO_MATCH;
};
} // namespace

static auto ReadField(std::string_view text, std::size_t index, FieldScan &scan) noexcept -> Field
{
    const bool host_next = std::exchange(scan.host_next, false);
    if (const std::size_t end = MatchLevel(text, index); end != NO_MATCH)
    {
        return {.end = end, .kind = FieldKind::Meaning};
    }
    if (const std::size_t end = MatchTag(text, index); end != NO_MATCH)
    {
        return {.end = end, .kind = FieldKind::Tag};
    }
    if (const Anchor time = MatchDateTimeField(text, index); time.end != NO_MATCH)
    {
        scan.host_next = time.host_next;
        return {.end = time.end, .kind = FieldKind::Noise};
    }
    for (const auto match : {MatchNumber, MatchBracketField})
    {
        if (const std::size_t end = match(text, index); end != NO_MATCH)
        {
            return {.end = end, .kind = FieldKind::Noise};
        }
    }
    for (const auto match : {MatchComponent, MatchCapsWord})
    {
        if (const std::size_t end = match(text, index); end != NO_MATCH)
        {
            return {.end = end, .kind = FieldKind::Meaning};
        }
    }
    if (const std::size_t end = MatchHost(text, index, host_next); end != NO_MATCH)
    {
        return {.end = end, .kind = FieldKind::Noise, .host = true};
    }
    return {};
}

// The program name of a tag, before `(sub)`, `[pid]`, or `:`.
static auto ProgramName(std::string_view tag) noexcept -> std::string_view
{
    std::size_t end = 0;
    while (end < tag.size() && tag[end] != '(' && tag[end] != '[' && tag[end] != ':')
    {
        ++end;
    }
    return tag.substr(0, end);
}

static auto FitsBeforeMessage(std::string_view text, std::size_t end) noexcept -> bool;

static auto TagWalk(std::string_view text, std::size_t start, const Field &tag, std::size_t kept_before) noexcept
    -> FieldWalk
{
    if (!FitsBeforeMessage(text, tag.end))
    {
        return {.end = kept_before};
    }
    const std::string_view name = ProgramName(text.substr(start, tag.end - start));
    return {.end = tag.end, .process_begin = start, .process_end = start + name.size()};
}

// A host recorded while scanning is kept only when its bytes are inside the
// header this walk actually returns. Noise that is later dropped (the header
// falls back to the anchor) stays unlabeled.
static auto FinishWalk(FieldWalk walk, std::size_t host_begin, std::size_t host_end) noexcept -> FieldWalk
{
    if (host_begin != NO_MATCH && host_end <= walk.end)
    {
        walk.host_begin = host_begin;
        walk.host_end = host_end;
    }
    return walk;
}

// A field that ends at `end` can join the header: it and the separator after
// it fit in `MAX_HEADER_BYTES`, and text follows them.
static auto FitsBeforeMessage(std::string_view text, std::size_t end) noexcept -> bool
{
    bool pipe = false;
    const std::size_t next = SkipSeparator(text, end, pipe);
    return next <= MAX_HEADER_BYTES && next < text.size();
}

// After an anchor followed by `|`: each field that ends in `|` joins the
// header.
static auto ScanPipeFields(std::string_view text, std::size_t start) noexcept -> std::size_t
{
    std::size_t header_end = start;
    std::size_t cursor = start;
    for (std::size_t field = 0; field < MAX_HEADER_FIELDS; ++field)
    {
        std::size_t end = cursor;
        while (end < text.size() && text[end] != '|' && !IsBlank(text[end]) && end - cursor < MAX_PIPE_FIELD)
        {
            ++end;
        }
        if (end == cursor || !At(text, end, '|') || !FitsBeforeMessage(text, end + 1))
        {
            break;
        }
        header_end = end + 1;
        cursor = header_end;
    }
    return header_end;
}

// Reads fields after the anchor and returns where the header ends: after the
// noise fields that come right before the first field with meaning, or after
// the anchor when no such field follows. Also names the first host and a
// program tag. A level at the message start is named in `AcceptCut`.
static auto ScanFields(std::string_view text, std::size_t anchor_end, bool host_next) noexcept -> FieldWalk
{
    FieldScan scan{.position = anchor_end, .host_next = host_next};
    std::size_t host_begin = NO_MATCH;
    std::size_t host_end = NO_MATCH;
    for (std::size_t field = 0; field < MAX_HEADER_FIELDS; ++field)
    {
        bool pipe = false;
        const std::size_t start = SkipSeparator(text, scan.position, pipe);
        if (start == scan.position || start >= text.size())
        {
            break;
        }
        if (pipe)
        {
            const std::size_t end = field == 0 ? ScanPipeFields(text, start) : anchor_end;
            return FinishWalk({.end = end}, host_begin, host_end);
        }
        const Field read = ReadField(text, start, scan);
        if (read.kind == FieldKind::Meaning)
        {
            return FinishWalk({.end = scan.position}, host_begin, host_end);
        }
        if (read.kind == FieldKind::Tag)
        {
            return FinishWalk(TagWalk(text, start, read, scan.position), host_begin, host_end);
        }
        if (read.kind == FieldKind::None || !FitsBeforeMessage(text, read.end))
        {
            break;
        }
        if (read.host && host_begin == NO_MATCH)
        {
            host_begin = start;
            host_end = read.end;
        }
        scan.position = read.end;
    }
    return FinishWalk({.end = anchor_end}, host_begin, host_end);
}

static auto Slice(std::string_view line, std::size_t begin, std::size_t end) noexcept -> std::string_view
{
    return begin == NO_MATCH ? std::string_view{} : line.substr(begin, end - begin);
}

static auto Informative(std::string_view message) noexcept -> bool;

// Applies the same fallback as `SplitLogLine`: no anchor, a header past
// `MAX_HEADER_BYTES`, or a message with nothing to embed, all keep the line
// whole and leave the named fields empty.
static auto AcceptCut(std::string_view line, std::size_t fields_end, Analysis named) noexcept -> Analysis
{
    bool pipe = false;
    const std::size_t header_end = SkipSeparator(line, fields_end, pipe);
    if (header_end > MAX_HEADER_BYTES || !Informative(line.substr(header_end)))
    {
        return {};
    }
    named.whole = false;
    named.header_end = header_end;
    // A level can sit at the message start after noise, a tag, or pipe fields.
    named.level_begin = NO_MATCH;
    named.level_end = NO_MATCH;
    if (const std::size_t level_end = MatchLevel(line, header_end); level_end != NO_MATCH)
    {
        named.level_begin = header_end;
        named.level_end = level_end;
    }
    return named;
}

static auto Analyze(std::string_view line) noexcept -> Analysis
{
    const std::size_t priority = SkipPriority(line);
    if (priority > 0)
    {
        if (const Rfc5424 rfc = MatchRfc5424(line, priority); rfc.header_end != NO_MATCH)
        {
            Analysis named;
            named.time_begin = rfc.time_begin;
            named.time_end = rfc.time_end;
            named.host_begin = rfc.host_begin;
            named.host_end = rfc.host_end;
            return AcceptCut(line, rfc.header_end, named);
        }
    }
    std::size_t start = priority;
    if (const std::size_t epoch = SkipLabel(line, start); epoch != NO_MATCH)
    {
        start = epoch;
    }
    else if (const std::size_t timestamp = SkipLogFileName(line, start); timestamp != NO_MATCH)
    {
        start = timestamp;
    }
    const Anchor anchor = MatchAnchor(line, start);
    if (anchor.end == NO_MATCH || !IsBoundary(line, anchor.end))
    {
        return {};
    }
    const FieldWalk walk = ScanFields(line, anchor.end, anchor.host_next);
    Analysis named;
    named.time_begin = start;
    named.time_end = anchor.end;
    named.host_begin = walk.host_begin;
    named.host_end = walk.host_end;
    named.process_begin = walk.process_begin;
    named.process_end = walk.process_end;
    return AcceptCut(line, walk.end, named);
}

static auto Informative(std::string_view message) noexcept -> bool
{
    return std::ranges::any_of(message, [](char character) -> bool
                               { return IsLetter(character) || static_cast<unsigned char>(character) >= 0x80; });
}

auto SplitLogLine(std::string_view line) noexcept -> LineParts
{
    const Analysis cut = Analyze(line);
    if (cut.whole)
    {
        return {.header = line.substr(0, 0), .message = line};
    }
    return {.header = line.substr(0, cut.header_end), .message = line.substr(cut.header_end)};
}

auto ReadHeaderFields(std::string_view line) noexcept -> HeaderFields
{
    const Analysis cut = Analyze(line);
    if (cut.whole)
    {
        return {};
    }
    return {.time = Slice(line, cut.time_begin, cut.time_end),
            .host = Slice(line, cut.host_begin, cut.host_end),
            .level = Slice(line, cut.level_begin, cut.level_end),
            .process = Slice(line, cut.process_begin, cut.process_end)};
}

} // namespace nesso::parser

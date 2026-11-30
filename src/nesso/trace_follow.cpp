// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <nesso/trace_follow.hpp>

#include <nesso/nesso.hpp>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace nesso
{

auto ParseTraceTime(std::string_view text) noexcept -> std::optional<uint64_t>
{
    uint64_t value = 0;
    const char *const first = std::to_address(text.begin());
    const char *const last = std::to_address(text.end());
    const std::from_chars_result result = std::from_chars(first, last, value);
    if (result.ec != std::errc{} || result.ptr != last)
    {
        return std::nullopt;
    }
    return value;
}

// Verified and timed, then verified, then unverified.
static auto OrderGroup(const TraceLine &line) -> int
{
    if (!line.verified)
    {
        return 2;
    }
    return line.time ? 0 : 1;
}

static auto TraceLineBefore(const TraceLine *left, const TraceLine *right) -> bool
{
    const int left_group = OrderGroup(*left);
    const int right_group = OrderGroup(*right);
    if (left_group != right_group)
    {
        return left_group < right_group;
    }
    if (left_group == 0 && left->time != right->time)
    {
        return left->time < right->time;
    }
    return left->ordinal < right->ordinal;
}

static auto MakeFollowedTrace(const std::string &trace_id, size_t rank, std::span<const TraceLine> lines)
    -> FollowedTrace
{
    std::vector<const TraceLine *> members;
    for (const TraceLine &line : lines)
    {
        if (line.trace_id == trace_id)
        {
            members.push_back(&line);
        }
    }
    std::ranges::sort(members, TraceLineBefore);
    FollowedTrace trace{.trace_id = trace_id, .rank = rank};
    std::set<std::string_view> sources;
    trace.rows.reserve(members.size());
    for (const TraceLine *line : members)
    {
        sources.insert(line->source);
        if (!line->verified)
        {
            ++trace.unverified;
        }
        else if (!line->time)
        {
            ++trace.untimed;
        }
        trace.rows.push_back({.source = line->source,
                              .line = line->line,
                              .array_element = line->array_element,
                              .text = line->text,
                              .span_id = line->span_id});
    }
    trace.sources = sources.size();
    return trace;
}

auto FollowTraces(std::span<const TraceAnchor> anchors, std::span<const TraceLine> lines, size_t lines_without_trace)
    -> TraceResults
{
    TraceResults results{.traces = {}, .unfollowed = {}, .lines_without_trace = lines_without_trace};
    std::set<std::string_view> followed;
    for (size_t index = 0; index < anchors.size(); ++index)
    {
        const TraceAnchor &anchor = anchors[index];
        const size_t rank = index + 1;
        if (anchor.trace_id.empty())
        {
            results.unfollowed.push_back({.rank = rank, .unavailable = anchor.unavailable});
        }
        else if (followed.insert(anchor.trace_id).second)
        {
            results.traces.push_back(MakeFollowedTrace(anchor.trace_id, rank, lines));
        }
    }
    return results;
}

} // namespace nesso

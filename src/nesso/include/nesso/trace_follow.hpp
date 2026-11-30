// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_TRACE_FOLLOW_HPP
#define NESSO_TRACE_FOLLOW_HPP

#include <nesso/nesso.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nesso
{

/// One input line that belongs to a trace.
struct TraceLine
{
    /// Position among all input lines. It orders lines whose times are equal.
    uint64_t ordinal = 0;
    std::string trace_id;
    std::string span_id;
    std::optional<uint64_t> time;
    std::string source;
    uint64_t line = 0;
    bool array_element = false;
    std::string text;
    /// False when the source could not be re-read, so the line's id and time
    /// were not confirmed.
    bool verified = true;
};

/// What one hit offers to follow, in rank order.
struct TraceAnchor
{
    /// Empty when the hit has no trace id.
    std::string trace_id;
    /// The hit may have a trace id, but its source could not be re-read.
    bool unavailable = false;
};

/// Nanoseconds from a decimal string. Empty for anything else, and past 2^64.
[[nodiscard]] auto ParseTraceTime(std::string_view text) noexcept -> std::optional<uint64_t>;

/// Follows each distinct trace id of `anchors` once, in the order of its best
/// rank. A trace lists the verified lines with a time (by time, then ordinal),
/// then the verified lines without one, then the unverified lines, both by
/// ordinal. `lines_without_trace` is carried into the result.
[[nodiscard]] auto FollowTraces(std::span<const TraceAnchor> anchors, std::span<const TraceLine> lines,
                                size_t lines_without_trace) -> TraceResults;

} // namespace nesso

#endif // NESSO_TRACE_FOLLOW_HPP

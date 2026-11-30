// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <nesso/nesso.hpp>
#include <nesso/trace_follow.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace
{

auto Line(uint64_t ordinal, const std::string &trace_id, std::optional<uint64_t> time, const std::string &source,
          bool verified = true) -> nesso::TraceLine
{
    return {.ordinal = ordinal,
            .trace_id = trace_id,
            .span_id = {},
            .time = time,
            .source = source,
            .line = ordinal + 1,
            .array_element = true,
            .text = std::to_string(ordinal),
            .verified = verified};
}

auto Texts(const nesso::FollowedTrace &trace) -> std::vector<std::string>
{
    std::vector<std::string> texts;
    for (const nesso::TraceRow &row : trace.rows)
    {
        texts.push_back(row.text);
    }
    return texts;
}

} // namespace

TEST_CASE("a trace time is an unsigned decimal", "[trace_follow]")
{
    CHECK(nesso::ParseTraceTime("1700000000000000000") == 1700000000000000000ULL);
    for (const char *text : {"", "-1", "12x", "99999999999999999999999"})
    {
        CAPTURE(text);
        CHECK_FALSE(nesso::ParseTraceTime(text).has_value());
    }
}

TEST_CASE("a trace is ordered by time, then input order", "[trace_follow]")
{
    const std::vector<nesso::TraceLine> lines{
        Line(0, "a", 300, "one"),          Line(1, "a", std::nullopt, "one"),
        Line(2, "a", 100, "two"),          Line(3, "b", 1, "two"),
        Line(4, "a", 100, "one"),          Line(5, "a", std::nullopt, "two", false),
        Line(6, "a", std::nullopt, "one"),
    };
    const std::vector<nesso::TraceAnchor> anchors{{.trace_id = "a"}};
    const nesso::TraceResults results = nesso::FollowTraces(anchors, lines, 4);
    REQUIRE(results.traces.size() == 1);
    const nesso::FollowedTrace &trace = results.traces.front();
    CHECK(Texts(trace) == std::vector<std::string>{"2", "4", "0", "1", "6", "5"});
    CHECK(trace.rank == 1);
    CHECK(trace.sources == 2);
    CHECK(trace.untimed == 2);
    CHECK(trace.unverified == 1);
    CHECK(results.lines_without_trace == 4);
    CHECK(results.unfollowed.empty());
}

TEST_CASE("each trace is followed once, and hits without one are reported", "[trace_follow]")
{
    const std::vector<nesso::TraceLine> lines{Line(0, "a", 1, "one"), Line(1, "b", 2, "one")};
    const std::vector<nesso::TraceAnchor> anchors{{.trace_id = "b"},
                                                  {.trace_id = {}},
                                                  {.trace_id = "b"},
                                                  {.trace_id = {}, .unavailable = true},
                                                  {.trace_id = "a"}};
    const nesso::TraceResults results = nesso::FollowTraces(anchors, lines, 0);
    REQUIRE(results.traces.size() == 2);
    CHECK(results.traces[0].trace_id == "b");
    CHECK(results.traces[0].rank == 1);
    CHECK(results.traces[1].trace_id == "a");
    CHECK(results.traces[1].rank == 5);
    REQUIRE(results.unfollowed.size() == 2);
    CHECK(results.unfollowed[0].rank == 2);
    CHECK_FALSE(results.unfollowed[0].unavailable);
    CHECK(results.unfollowed[1].rank == 4);
    CHECK(results.unfollowed[1].unavailable);
}

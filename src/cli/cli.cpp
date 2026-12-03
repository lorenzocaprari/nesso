// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include "nesso/field_filter.hpp"
#include "nesso/nesso.hpp"
#include "nesso/overview.hpp"
#include <cli/check_stdout.hpp>
#include <cli/cli.hpp>
#include <cli/live_view.hpp>
#include <cli/mcp_protocol.hpp>
#include <cli/mcp_serve.hpp>
#include <cli/mcp_tools.hpp>
#include <cli/render_json.hpp>
#include <cli/render_text.hpp>
#include <cli/value_display.hpp>
#include <cli/version.hpp>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <format>
#include <iostream>
#include <memory>
#include <print>
#include <signal.h> // NOLINT(modernize-deprecated-headers): SIGPIPE is POSIX, not in <csignal>.
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace nesso::cli
{

static auto CountPhrase(size_t count, std::string_view singular, std::string_view plural) -> std::string
{
    return std::format("{} {}", count, count == 1 ? singular : plural);
}

static auto JoinAnd(const std::vector<std::string> &parts) -> std::string
{
    if (parts.size() == 1)
    {
        return parts.front();
    }
    if (parts.size() == 2)
    {
        return parts[0] + " and " + parts[1];
    }
    std::string text = parts[0];
    for (size_t index = 1; index + 1 < parts.size(); ++index)
    {
        text += ", ";
        text += parts[index];
    }
    text += ", and ";
    text += parts.back();
    return text;
}

namespace
{
struct LineReport
{
    size_t empty_lines = 0;
    size_t malformed_lines = 0;
    size_t missing_field_lines = 0;
    size_t truncated_lines = 0;
    std::string_view json_field = "message";
    std::vector<BundleSkipSummary> bundle_skips;
};
} // namespace

static void RenderLineCounts(const LineReport &lines)
{
    std::vector<std::string> parts;
    if (lines.empty_lines > 0)
    {
        parts.push_back(CountPhrase(lines.empty_lines, "empty line", "empty lines"));
    }
    if (lines.malformed_lines > 0)
    {
        parts.push_back(CountPhrase(lines.malformed_lines, "malformed line", "malformed lines"));
    }
    if (lines.missing_field_lines > 0)
    {
        const std::string_view noun = lines.missing_field_lines == 1 ? "line missing" : "lines missing";
        parts.push_back(std::format("{} {} the \"{}\" field", lines.missing_field_lines, noun, lines.json_field));
    }
    if (!parts.empty())
    {
        std::println(std::cerr, "Skipped {}.", JoinAnd(parts));
    }
    for (const BundleSkipSummary &summary : lines.bundle_skips)
    {
        const std::string text = FormatBundleSkipSummary(summary);
        if (!text.empty())
        {
            std::println(std::cerr, "{}", text);
        }
    }
    if (lines.truncated_lines > 0)
    {
        std::println(std::cerr, "Truncated {}.", CountPhrase(lines.truncated_lines, "line", "lines"));
    }
}

static void RenderStaleSources(const std::vector<StaleSource> &sources)
{
    for (const StaleSource &source : sources)
    {
        std::string_view status = "changed since indexing";
        if (source.unreadable)
        {
            status = "could not be read";
        }
        else if (source.missing)
        {
            status = "is missing";
        }
        std::println(std::cerr, "Warning: source '{}' {}.", source.path, status);
    }
}

static void RenderPolicyWarning(bool mismatch)
{
    if (mismatch)
    {
        std::println(std::cerr, "Warning: corpus indexing policy differs from this "
                                "nesso; search results may differ.");
    }
}

// One line whenever a field filter was set, so stderr does not depend on the data.
static void RenderFilterSummary(const FilterCounts &counts)
{
    if (counts.active)
    {
        std::println(std::cerr, "{}", FormatFilterSummary(counts));
    }
}

static auto MakeLineReport(const TextResults &results) -> LineReport
{
    return {.empty_lines = results.empty_lines,
            .malformed_lines = results.malformed_lines,
            .missing_field_lines = results.missing_field_lines,
            .truncated_lines = results.truncated_lines,
            .json_field = results.json_field,
            .bundle_skips = results.bundle_skips};
}

static auto MakeLineReport(const IndexSummary &summary) -> LineReport
{
    return {.empty_lines = summary.empty_lines,
            .malformed_lines = summary.malformed_lines,
            .missing_field_lines = summary.missing_field_lines,
            .truncated_lines = summary.truncated_lines,
            .json_field = summary.json_field,
            .bundle_skips = summary.bundle_skips};
}

static auto MakeLineReport(const OverviewResults &results) -> LineReport
{
    return {.empty_lines = results.empty_lines,
            .malformed_lines = results.malformed_lines,
            .missing_field_lines = results.missing_field_lines,
            .truncated_lines = results.truncated_lines,
            .json_field = results.json_field,
            .bundle_skips = results.bundle_skips};
}

static auto MakeLineReport(const Error &error) -> LineReport
{
    return {.empty_lines = error.empty_lines,
            .malformed_lines = error.malformed_lines,
            .missing_field_lines = error.missing_field_lines,
            .truncated_lines = error.truncated_lines,
            .json_field = error.json_field,
            .bundle_skips = error.bundle_skips};
}

namespace
{
// How `grep` and `search` print their rows.
struct RowFormat
{
    bool json = false;
    ValueDisplay values = ValueDisplay::Shown;
};
} // namespace

static auto RenderText(const TextResults &results, ValueDisplay values) -> int
{
    for (const TextMatch &match : results.matches)
    {
        std::println("{}", FormatTextRow(results, match, values));
    }
    return 0;
}

static auto RenderJson(const TextResults &results, ValueDisplay values) -> int
{
    for (size_t index = 0; index < results.matches.size(); ++index)
    {
        std::println("{}", RenderMatchJson(results.matches[index], index + 1, values));
    }
    return 0;
}

static void RenderTrace(const TextResults &results, const TraceResults &followed, RowFormat format)
{
    const std::vector<FollowedTrace> &traces = followed.traces;
    for (std::size_t index = 0; index < traces.size(); ++index)
    {
        const FollowedTrace &trace = traces[index];
        if (!format.json)
        {
            std::println("{}", format.values == ValueDisplay::Masked ? FormatMaskedTraceHeader(trace, index + 1)
                                                                     : FormatTraceHeader(trace));
        }
        for (std::size_t position = 0; position < trace.rows.size(); ++position)
        {
            std::println("{}", format.json ? RenderTraceLineJson(trace, index + 1, position + 1, format.values)
                                           : FormatTraceRow(results, trace.rows[position], format.values));
        }
    }
}

// What was followed and what was left out, on stderr. Privacy mode names a
// trace by its number, not its id.
static void RenderTraceSummary(const TraceResults &trace, ValueDisplay values)
{
    for (const UnfollowedHit &hit : trace.unfollowed)
    {
        if (hit.unavailable)
        {
            std::println(std::cerr, "Hit at rank {}: its trace_id cannot be read, the source cannot be re-read.",
                         hit.rank);
        }
        else
        {
            std::println(std::cerr, "Hit at rank {} has no trace_id.", hit.rank);
        }
    }
    for (std::size_t index = 0; index < trace.traces.size(); ++index)
    {
        const FollowedTrace &followed = trace.traces[index];
        const std::string name =
            values == ValueDisplay::Masked ? std::format("{}", index + 1) : EscapeTerminalControls(followed.trace_id);
        std::println(
            std::cerr, "Followed trace {}: {} in {}; {} without a trace_id {} not considered.", name,
            CountPhrase(followed.rows.size(), "line", "lines"), CountPhrase(followed.sources, "source", "sources"),
            CountPhrase(trace.lines_without_trace, "line", "lines"), trace.lines_without_trace == 1 ? "was" : "were");
        if (followed.untimed > 0)
        {
            std::println(std::cerr, "{} in it without a timestamp, listed after the timed lines.",
                         CountPhrase(followed.untimed, "line", "lines"));
        }
        if (followed.unverified > 0)
        {
            std::println(std::cerr, "{} in it unverified (the source cannot be re-read), listed last.",
                         CountPhrase(followed.unverified, "line", "lines"));
        }
    }
}

static auto Render(const TextResults &results, RowFormat format) -> int
{
    RenderLineCounts(MakeLineReport(results));
    RenderPolicyWarning(results.policy_mismatch);
    RenderStaleSources(results.stale_sources);
    RenderFilterSummary(results.filter);
    if (results.lexical_fallback)
    {
        std::println(std::cerr, "Warning: no lexical match for the query; using hybrid");
    }
    if (results.trace)
    {
        RenderTraceSummary(*results.trace, format.values);
    }
    bool write_threw = false;
    try
    {
        if (results.trace)
        {
            RenderTrace(results, *results.trace, format);
        }
        else if (format.json)
        {
            RenderJson(results, format.values);
        }
        else
        {
            RenderText(results, format.values);
        }
    }
    catch (const std::system_error &)
    {
        write_threw = true;
    }
    if (write_threw || StdoutWriteFailed(stdout))
    {
        std::println(std::cerr, "Error: failed to write results");
        return 2;
    }
    // No hit had a trace to follow.
    return results.trace && results.trace->traces.empty() ? 1 : 0;
}

static auto Render(const OverviewResults &results, bool json, ValueDisplay values) -> int
{
    RenderLineCounts(MakeLineReport(results));
    std::println(std::cerr, "Listed {} of {} in {}.", results.rows.size(),
                 CountPhrase(results.types, "event type", "event types"), CountPhrase(results.lines, "line", "lines"));
    bool write_threw = false;
    try
    {
        for (size_t index = 0; index < results.rows.size(); ++index)
        {
            const EventTypeRow &row = results.rows[index];
            std::println("{}",
                         json ? RenderEventTypeJson(results, row, index + 1, values) : FormatEventTypeRow(row, values));
        }
    }
    catch (const std::system_error &)
    {
        write_threw = true;
    }
    if (write_threw || StdoutWriteFailed(stdout))
    {
        std::println(std::cerr, "Error: failed to write results");
        return 2;
    }
    return 0;
}

static auto Render(const IndexSummary &summary, const IndexRequest &request) -> int
{
    RenderLineCounts(MakeLineReport(summary));
    std::println(std::cerr, "Indexed {} chunks into '{}'.", summary.chunks, request.output.string());
    return 0;
}

static auto RenderError(const Error &error, int status) -> int
{
    const std::string text = FormatErrorMessage(error);
    if (!text.empty())
    {
        std::println(std::cerr, "{}", text);
    }
    LineReport lines = MakeLineReport(error);
    if (error.cause == ErrorCause::NothingIndexable)
    {
        // The message already names the missing field and its count.
        lines.missing_field_lines = 0;
    }
    RenderLineCounts(lines);
    RenderPolicyWarning(error.policy_mismatch);
    RenderStaleSources(error.stale_sources);
    RenderFilterSummary(error.filter);
    return status;
}

static auto FailureStatus(const Error &error) -> int
{
    if (error.kind == ErrorKind::EmptyInput || error.kind == ErrorKind::NoMatches)
    {
        return 1;
    }
    return 2;
}

template <typename Result, typename... Context>
static auto Report(const std::expected<Result, Error> &outcome, int failure_status, const Context &...context) -> int
{
    return outcome ? Render(*outcome, context...) : RenderError(outcome.error(), failure_status);
}

// `--json --provisional`: each provisional top-k as JSON records on stdout,
// before the final records. A write error stays on the stream and fails the
// final render.
namespace
{
class ProvisionalJson final : public GrepObserver
{
  public:
    explicit ProvisionalJson(ValueDisplay values) : values_(values) {}

    void OnProvisional(const TextResults &results, size_t /*lines_done*/, size_t /*lines_total*/) override
    {
        ++refresh_;
        for (size_t index = 0; index < results.matches.size(); ++index)
        {
            const std::string record = RenderProvisionalMatchJson(results.matches[index], index + 1, refresh_, values_);
            static_cast<void>(std::fputs(record.c_str(), stdout));
            static_cast<void>(std::fputc('\n', stdout));
        }
        static_cast<void>(std::fflush(stdout));
    }

    void OnScanDone() noexcept override {}

  private:
    ValueDisplay values_;
    std::size_t refresh_ = 0;
};
} // namespace

auto Execute(const Nesso &nesso, const GrepCommand &command) -> int
{
    GrepRequest request = command.request;
    ProvisionalJson json{command.values};
    std::unique_ptr<LiveView> view;
    if (request.json && command.provisional.value_or(false))
    {
        request.observer = &json;
    }
    else if (LiveViewEnabled({.requested = command.provisional,
                              .quiet = !request.progress,
                              .stderr_is_terminal = ::isatty(STDERR_FILENO) != 0,
                              // The CLI reads the environment once on the main
                              // thread. NOLINTNEXTLINE(concurrency-mt-unsafe)
                              .term = std::getenv("TERM")}))
    {
        view = MakeStderrLiveView(command.values);
        request.observer = view.get();
    }
    const auto outcome = nesso.Grep(request);
    return outcome ? Render(*outcome, RowFormat{.json = request.json, .values = command.values})
                   : RenderError(outcome.error(), FailureStatus(outcome.error()));
}

auto Execute(const Nesso &nesso, const IndexRequest &request) -> int
{
    const auto outcome = nesso.Index(request);
    return Report(outcome, outcome ? 0 : FailureStatus(outcome.error()), request);
}

auto Execute(const Nesso &nesso, const SearchCommand &command) -> int
{
    const auto outcome = nesso.Search(command.request);
    return outcome ? Render(*outcome, RowFormat{.json = command.request.json, .values = command.values})
                   : RenderError(outcome.error(), FailureStatus(outcome.error()));
}

auto Execute(const Nesso & /*nesso*/, const OverviewCommand &command) -> int
{
    const auto outcome = Overview(command.request);
    return outcome ? Render(*outcome, command.json, command.values)
                   : RenderError(outcome.error(), FailureStatus(outcome.error()));
}

auto Execute(const Nesso &nesso, const McpCommand &command) -> int
{
    // A client that went away closes the pipe. That must be a failed write and
    // exit 2, not a SIGPIPE.
    static_cast<void>(::signal(SIGPIPE, SIG_IGN));
    NessoToolHost host{nesso, command.privacy};
    McpServer server{host, std::string{VERSION_TEXT}};
    return Serve(std::cin, std::cout, std::cerr, server);
}

} // namespace nesso::cli

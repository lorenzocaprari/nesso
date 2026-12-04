// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include "nesso/field_filter.hpp"
#include "nesso/nesso.hpp"
#include "nesso/overview.hpp"
#include <cli/cli.hpp>
#include <cli/mcp_protocol.hpp>
#include <cli/mcp_tools.hpp>
#include <cli/render_json.hpp>
#include <cli/render_text.hpp>
#include <cli/value_display.hpp>

#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nesso::cli
{

// Arguments are only read. Plain json: an ordered one copies a deeply nested value when a key follows it.
using Json = nlohmann::json;

template <typename Value> using Parsed = std::expected<Value, std::string>;

constexpr std::string_view FILES_SCHEMA =
    R"("files":{"type":"array","items":{"type":"string"},"minItems":1,)"
    R"("description":"Log files, directories, or tar/zip bundles to read. Relative paths resolve against the server's working directory. - (stdin) is not accepted."})";
constexpr std::string_view JSON_FIELD_SCHEMA =
    R"("json_field":{"type":"string","default":"message","description":"JSON object field to read from JSON Lines input."})";
constexpr std::string_view QUERY_SCHEMA =
    R"("query":{"type":"string","description":"Natural-language query, or an identifier such as a UUID or request id."})";
constexpr std::string_view TOP_K_SCHEMA =
    R"("top_k":{"type":"integer","minimum":1,"maximum":1000,"default":5,"description":"Maximum number of matches, or of groups with group. Not with trace."})";
constexpr std::string_view MODE_SCHEMA =
    R"("mode":{"type":"string","enum":["auto","hybrid","dense","lexical"],"default":"auto","description":"Ranking mode."})";
constexpr std::string_view GROUP_SCHEMA =
    R"("group":{"type":"boolean","default":false,"description":"One row per masked dedup group, with its occurrence count. Not with trace."})";
constexpr std::string_view TRACE_SCHEMA =
    R"("trace":{"type":"integer","minimum":1,"maximum":1000,"description":"Return every line that shares a trace_id with the top N hits, instead of the matches. Not with top_k or group."})";

constexpr std::string_view HOST_SCHEMA =
    R"("host":{"oneOf":[{"type":"string","minLength":1},{"type":"array","items":{"type":"string","minLength":1},"minItems":1}],)"
    R"("description":"Experimental. Only lines whose host is exactly this string, or one of these strings. Reads the host of a JSON, OpenTelemetry, or journald record, or of a plain line's header. A line without a host is left out."})";
constexpr std::string_view LEVEL_SCHEMA =
    R"("level":{"oneOf":[{"type":"string","minLength":1},{"type":"array","items":{"type":"string","minLength":1},"minItems":1}],)"
    R"("description":"Experimental. Only lines whose level is this string, or one of these strings, ignoring ASCII case. No aliases: WARN does not match WARNING. A line without a level is left out."})";
constexpr std::string_view SERVICE_SCHEMA =
    R"("service":{"oneOf":[{"type":"string","minLength":1},{"type":"array","items":{"type":"string","minLength":1},"minItems":1}],)"
    R"("description":"Experimental. Only lines whose service is exactly this string, or one of these strings (OpenTelemetry service.name, journald unit or identifier). Plain lines have none. A line without a service is left out."})";

constexpr std::string_view REVEAL_VALUES_SCHEMA =
    R"("reveal_values":{"type":"boolean","default":false,"description":"With privacy, return the variable values and ids after all. An error when privacy is false."})";

// The server's default goes into the schema, so a client reads the one it gets.
static auto PrivacySchema(bool privacy_default) -> std::string
{
    return std::string{R"("privacy":{"type":"boolean","default":)"} + (privacy_default ? "true" : "false") +
           R"(,"description":"Return masked templates, with <*> in place of variable values such as IP addresses, )"
           R"(ids, host names, and email addresses, and leave out trace_id and span_id. Counts, ranks, and scores )"
           R"(stay. Letter-only names that are not part of an email address are not masked."})";
}

static auto Object(std::initializer_list<std::string_view> parts, std::string_view required) -> std::string
{
    std::string schema = R"({"type":"object","properties":{)";
    bool first = true;
    for (const std::string_view part : parts)
    {
        if (!first)
        {
            schema.push_back(',');
        }
        first = false;
        schema.append(part);
    }
    schema.append(R"(},"required":)");
    schema.append(required);
    schema.append(R"(,"additionalProperties":false})");
    return schema;
}

static auto MakeTools(bool privacy_default) -> std::vector<McpToolSpec>
{
    const std::string privacy = PrivacySchema(privacy_default);
    std::vector<McpToolSpec> tools;
    tools.push_back(
        {.name = "overview",
         .title = "List event types",
         .description = "List the distinct event types of log files, rarest first or latest first, with a count and "
                        "the masked template of each (with privacy false, its first line). Numbers, ids, and "
                        "timestamps are masked when grouping. No model is loaded. Start here to see what a log "
                        "contains. The result is one JSON object (schema_version 2, record overview): by, lines, "
                        "types, rows, omitted, and truncated. Each row has rank, count, first_seen, last_seen, "
                        "source, kind, line, and text; first_seen and last_seen are 1-based positions among the "
                        "counted lines, not timestamps. The object is at most max_bytes long: the last row's text "
                        "may be cut, or rows left out, and truncated says so. The experimental host, level, and "
                        "service arguments count only the lines that match them.",
         .input_schema = Object(
             {FILES_SCHEMA,
              R"("top_k":{"type":"integer","minimum":1,"maximum":1000,"default":10,"description":"Maximum number of event types."})",
              R"("by":{"type":"string","enum":["rare","new"],"default":"rare","description":"rare: fewest lines first. new: latest first appearance first. Pass files oldest first."})",
              R"("max_bytes":{"type":"integer","minimum":512,"maximum":65536,"default":8192,"description":"Maximum size of the result object in UTF-8 bytes."})",
              JSON_FIELD_SCHEMA, HOST_SCHEMA, LEVEL_SCHEMA, SERVICE_SCHEMA, privacy, REVEAL_VALUES_SCHEMA},
             R"(["files"])")});
    tools.push_back(
        {.name = "grep",
         .title = "Search files by meaning",
         .description = "Rank the lines of log files against a natural-language query, by meaning and by words. Embeds "
                        "the files on every call (the local model loads once, on the first call), so use search on "
                        "a corpus for repeated queries. Each result block is one JSON row (schema_version 2: rank, "
                        "source, kind, line, "
                        "score, text, occurrences, mode, dense, lexical, and trace_id and span_id when the line has "
                        "them and values are shown). With privacy, text is the masked template. With trace the rows "
                        "are trace_line records. The experimental host, level, and service arguments rank only the "
                        "lines that match them.",
         .input_schema =
             Object({QUERY_SCHEMA, FILES_SCHEMA, TOP_K_SCHEMA, MODE_SCHEMA, GROUP_SCHEMA, JSON_FIELD_SCHEMA,
                     TRACE_SCHEMA, HOST_SCHEMA, LEVEL_SCHEMA, SERVICE_SCHEMA, privacy, REVEAL_VALUES_SCHEMA},
                    R"(["query","files"])")});
    tools.push_back(
        {.name = "search",
         .title = "Search a corpus by meaning",
         .description = "Rank the lines of a corpus file that nesso index wrote, by meaning and by words. The server "
                        "never writes a corpus: run nesso index -o corpus.nesso FILES first. Each result block is "
                        "one JSON row, as for grep. With host, level, or service the sources are read again, and a "
                        "line from stdin, an archive member, or a changed or missing file is never kept.",
         .input_schema = Object(
             {QUERY_SCHEMA,
              R"("index":{"type":"string","description":"Corpus file written by nesso index. A relative path resolves against the server's working directory."})",
              TOP_K_SCHEMA, MODE_SCHEMA, GROUP_SCHEMA, TRACE_SCHEMA, HOST_SCHEMA, LEVEL_SCHEMA, SERVICE_SCHEMA, privacy,
              REVEAL_VALUES_SCHEMA},
             R"(["query","index"])")});
    return tools;
}

static auto Failure(std::string message) -> McpToolOutcome
{
    return McpToolOutcome{.rows = {std::move(message)}, .is_error = true};
}

// No match is not a failure of the tool: the reason is the one row.
static auto Empty(std::string reason) -> McpToolOutcome
{
    return McpToolOutcome{.rows = {std::move(reason)}, .is_error = false};
}

auto detail::OutcomeFromError(const Error &error) -> McpToolOutcome
{
    std::string text = FormatErrorMessage(error, "json_field");
    // Nothing ranked is a result. No kept line to rank is a failure, with its reason.
    if (error.kind == ErrorKind::NoMatches)
    {
        const std::string filter = FormatFilterSummary(error.filter);
        if (text.empty())
        {
            text = filter.empty() ? "No matches." : "No matches. " + filter;
        }
        return Empty(std::move(text));
    }
    if (error.kind == ErrorKind::EmptyInput)
    {
        return Failure(text.empty() ? "No line was kept from the input." : std::move(text));
    }
    return Failure(text.empty() ? "Error: the request failed" : std::move(text));
}

static auto CheckKeys(const Json &arguments, std::initializer_list<std::string_view> allowed) -> Parsed<bool>
{
    for (const auto &member : arguments.items())
    {
        if (std::ranges::find(allowed, std::string_view{member.key()}) == allowed.end())
        {
            return std::unexpected("unknown argument: " + member.key());
        }
    }
    return true;
}

static auto RequireString(const Json &arguments, std::string_view key) -> Parsed<std::string>
{
    const auto member = arguments.find(key);
    if (member == arguments.end() || !member->is_string())
    {
        return std::unexpected(std::string{key} + " is required and must be a string");
    }
    return member->get<std::string>();
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the key names the argument, the fallback is its default.
static auto OptionalString(const Json &arguments, std::string_view key, std::string_view fallback)
    -> Parsed<std::string>
{
    const auto member = arguments.find(key);
    if (member == arguments.end())
    {
        return std::string{fallback};
    }
    if (!member->is_string() || member->get_ref<const std::string &>().empty())
    {
        return std::unexpected(std::string{key} + " must be a non-empty string");
    }
    return member->get<std::string>();
}

static auto OptionalBool(const Json &arguments, std::string_view key) -> Parsed<bool>
{
    const auto member = arguments.find(key);
    if (member == arguments.end())
    {
        return false;
    }
    if (!member->is_boolean())
    {
        return std::unexpected(std::string{key} + " must be true or false");
    }
    return member->get<bool>();
}

namespace
{
// The integers an argument accepts, from `minimum` to `maximum`, and its value when absent.
struct CountRange
{
    std::size_t fallback = 0;
    std::size_t minimum = 1;
    std::size_t maximum = 0;
};
} // namespace

// An integer in `range`. Absent is `range.fallback`.
static auto OptionalRange(const Json &arguments, std::string_view key, const CountRange &range) -> Parsed<std::size_t>
{
    const auto member = arguments.find(key);
    if (member == arguments.end())
    {
        return range.fallback;
    }
    if (!member->is_number_unsigned() || member->get<std::uint64_t>() < range.minimum ||
        member->get<std::uint64_t>() > range.maximum)
    {
        return std::unexpected(std::string{key} + " must be an integer from " + std::to_string(range.minimum) + " to " +
                               std::to_string(range.maximum));
    }
    return member->get<std::size_t>();
}

// An integer from 1 to `maximum`. Absent is `fallback`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a default and an upper bound, both counts.
static auto OptionalCount(const Json &arguments, std::string_view key, std::size_t fallback, std::size_t maximum)
    -> Parsed<std::size_t>
{
    return OptionalRange(arguments, key, {.fallback = fallback, .minimum = 1, .maximum = maximum});
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the key names the argument, the fallback is its default.
static auto OptionalChoice(const Json &arguments, std::string_view key, std::string_view fallback,
                           std::initializer_list<std::string_view> choices) -> Parsed<std::string>
{
    auto value = OptionalString(arguments, key, fallback);
    if (value && std::ranges::find(choices, std::string_view{*value}) == choices.end())
    {
        std::string names;
        for (const std::string_view choice : choices)
        {
            names += names.empty() ? "" : ", ";
            names += choice;
        }
        return std::unexpected(std::string{key} + " must be one of: " + names);
    }
    return value;
}

// `privacy` (absent: the server default) and `reveal_values` (absent: false).
static auto ParseValues(const Json &arguments, bool privacy_default) -> Parsed<ValueDisplay>
{
    bool privacy = privacy_default;
    if (const auto member = arguments.find("privacy"); member != arguments.end())
    {
        if (!member->is_boolean())
        {
            return std::unexpected("privacy must be true or false");
        }
        privacy = member->get<bool>();
    }
    const auto reveal_values = OptionalBool(arguments, "reveal_values");
    if (!reveal_values)
    {
        return std::unexpected(reveal_values.error());
    }
    if (*reveal_values && !privacy)
    {
        return std::unexpected("reveal_values requires privacy");
    }
    return ValueDisplayFor(privacy, *reveal_values);
}

static auto ToSearchMode(std::string_view mode) -> SearchMode
{
    if (mode == "hybrid")
    {
        return SearchMode::Hybrid;
    }
    if (mode == "dense")
    {
        return SearchMode::Dense;
    }
    if (mode == "lexical")
    {
        return SearchMode::Lexical;
    }
    return SearchMode::Auto;
}

static auto ExistingInput(const std::string &path) -> bool
{
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) || std::filesystem::is_directory(path, error);
}

static auto ParseFiles(const Json &arguments) -> Parsed<std::vector<std::filesystem::path>>
{
    const auto member = arguments.find("files");
    if (member == arguments.end() || !member->is_array() || member->empty())
    {
        return std::unexpected("files is required and must be a non-empty array of paths");
    }
    std::vector<std::filesystem::path> files;
    for (const Json &item : *member)
    {
        if (!item.is_string() || item.get_ref<const std::string &>().empty())
        {
            return std::unexpected("files must hold non-empty path strings");
        }
        const auto &path = item.get_ref<const std::string &>();
        if (path == "-")
        {
            return std::unexpected("files cannot be - : stdin carries the MCP messages");
        }
        if (!ExistingInput(path))
        {
            return std::unexpected("file does not exist: " + path);
        }
        files.emplace_back(path);
    }
    return files;
}

// A non-empty string, or a non-empty array of them. Absent is no value.
static auto OptionalStrings(const Json &arguments, std::string_view key) -> Parsed<std::vector<std::string>>
{
    const auto member = arguments.find(key);
    if (member == arguments.end())
    {
        return std::vector<std::string>{};
    }
    const std::string problem = std::string{key} + " must be a non-empty string or a non-empty array of them";
    if (member->is_string())
    {
        if (member->get_ref<const std::string &>().empty())
        {
            return std::unexpected(problem);
        }
        return std::vector<std::string>{member->get<std::string>()};
    }
    if (!member->is_array() || member->empty())
    {
        return std::unexpected(problem);
    }
    std::vector<std::string> values;
    for (const Json &item : *member)
    {
        if (!item.is_string() || item.get_ref<const std::string &>().empty())
        {
            return std::unexpected(problem);
        }
        values.push_back(item.get<std::string>());
    }
    return values;
}

// The experimental `host`, `level`, and `service` arguments.
static auto ParseFilter(const Json &arguments) -> Parsed<FieldFilter>
{
    auto host = OptionalStrings(arguments, "host");
    auto level = OptionalStrings(arguments, "level");
    auto service = OptionalStrings(arguments, "service");
    for (const std::string *problem :
         {host ? nullptr : &host.error(), level ? nullptr : &level.error(), service ? nullptr : &service.error()})
    {
        if (problem != nullptr)
        {
            return std::unexpected(*problem);
        }
    }
    return FieldFilter{.host = std::move(*host), .level = std::move(*level), .service = std::move(*service)};
}

namespace
{
// The arguments grep and search share.
struct RankArguments
{
    std::string query;
    std::size_t top_k = DEFAULT_TEXT_TOP_K;
    SearchMode mode = SearchMode::Auto;
    bool group = false;
    std::size_t trace = 0;
    FieldFilter filter;
};
} // namespace

static auto ParseRank(const Json &arguments) -> Parsed<RankArguments>
{
    auto query = RequireString(arguments, "query");
    if (!query)
    {
        return std::unexpected(query.error());
    }
    auto top_k = OptionalCount(arguments, "top_k", DEFAULT_TEXT_TOP_K, MAX_TOOL_TOP_K);
    if (!top_k)
    {
        return std::unexpected(top_k.error());
    }
    auto mode = OptionalChoice(arguments, "mode", "auto", {"auto", "hybrid", "dense", "lexical"});
    if (!mode)
    {
        return std::unexpected(mode.error());
    }
    auto group = OptionalBool(arguments, "group");
    if (!group)
    {
        return std::unexpected(group.error());
    }
    auto trace = OptionalCount(arguments, "trace", 0, MAX_TRACE_HITS);
    if (!trace)
    {
        return std::unexpected(trace.error());
    }
    if (arguments.contains("trace") && (arguments.contains("top_k") || *group))
    {
        return std::unexpected("trace cannot be combined with top_k or group");
    }
    auto filter = ParseFilter(arguments);
    if (!filter)
    {
        return std::unexpected(filter.error());
    }
    return RankArguments{.query = std::move(*query),
                         .top_k = *top_k,
                         .mode = ToSearchMode(*mode),
                         .group = *group,
                         .trace = *trace,
                         .filter = std::move(*filter)};
}

auto detail::OutcomeFromResults(const TextResults &results, ValueDisplay values) -> McpToolOutcome
{
    McpToolOutcome outcome;
    if (results.trace)
    {
        const std::vector<FollowedTrace> &traces = results.trace->traces;
        for (std::size_t index = 0; index < traces.size(); ++index)
        {
            for (std::size_t position = 0; position < traces[index].rows.size(); ++position)
            {
                outcome.rows.push_back(RenderTraceLineJson(traces[index], index + 1, position + 1, values));
            }
        }
        return outcome.rows.empty() ? Empty("No hit has a trace_id to follow.") : outcome;
    }
    for (std::size_t index = 0; index < results.matches.size(); ++index)
    {
        outcome.rows.push_back(RenderMatchJson(results.matches[index], index + 1, values));
    }
    return outcome.rows.empty() ? Empty("No matches.") : outcome;
}

static auto RunOverview(const Json &arguments, bool privacy_default) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"files", "top_k", "by", "max_bytes", "json_field", "host", "level",
                                                "service", "privacy", "reveal_values"});
        !keys)
    {
        return Failure(keys.error());
    }
    auto files = ParseFiles(arguments);
    auto top_k = OptionalCount(arguments, "top_k", DEFAULT_TOOL_OVERVIEW_TOP_K, MAX_TOOL_TOP_K);
    auto order = OptionalChoice(arguments, "by", "rare", {"rare", "new"});
    auto max_bytes = OptionalRange(
        arguments, "max_bytes",
        {.fallback = DEFAULT_OVERVIEW_MAX_BYTES, .minimum = MIN_OVERVIEW_MAX_BYTES, .maximum = MAX_OVERVIEW_MAX_BYTES});
    auto json_field = OptionalString(arguments, "json_field", "message");
    auto filter = ParseFilter(arguments);
    auto values = ParseValues(arguments, privacy_default);
    for (const std::string *problem :
         {files ? nullptr : &files.error(), top_k ? nullptr : &top_k.error(), order ? nullptr : &order.error(),
          max_bytes ? nullptr : &max_bytes.error(), json_field ? nullptr : &json_field.error(),
          filter ? nullptr : &filter.error(), values ? nullptr : &values.error()})
    {
        if (problem != nullptr)
        {
            return Failure(*problem);
        }
    }
    const EventOrder event_order = *order == "new" ? EventOrder::New : EventOrder::Rare;
    const auto results = Overview(OverviewRequest{.files = std::move(*files),
                                                  .top_k = *top_k,
                                                  .json_field = std::move(*json_field),
                                                  .order = event_order,
                                                  .archive_limits = {},
                                                  .max_types = DEFAULT_MAX_EVENT_TYPES,
                                                  .filter = std::move(*filter)});
    if (!results)
    {
        return detail::OutcomeFromError(results.error());
    }
    return McpToolOutcome{.rows = {RenderOverviewJson(*results, event_order, *values, *max_bytes)}, .is_error = false};
}

static auto RunGrep(const Nesso &nesso, const Json &arguments, bool privacy_default) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"query", "files", "top_k", "mode", "group", "json_field", "trace",
                                                "host", "level", "service", "privacy", "reveal_values"});
        !keys)
    {
        return Failure(keys.error());
    }
    auto rank = ParseRank(arguments);
    auto files = ParseFiles(arguments);
    auto json_field = OptionalString(arguments, "json_field", "message");
    auto values = ParseValues(arguments, privacy_default);
    for (const std::string *problem : {rank ? nullptr : &rank.error(), files ? nullptr : &files.error(),
                                       json_field ? nullptr : &json_field.error(), values ? nullptr : &values.error()})
    {
        if (problem != nullptr)
        {
            return Failure(*problem);
        }
    }
    // No progress and no observer: nothing but the response reaches stdout.
    const auto results = nesso.Grep(GrepRequest{.query = std::move(rank->query),
                                                .files = std::move(*files),
                                                .top_k = rank->top_k,
                                                .json_field = std::move(*json_field),
                                                .progress = false,
                                                .json = true,
                                                .mode = rank->mode,
                                                .group = rank->group,
                                                .trace = rank->trace,
                                                .archive_limits = {},
                                                .observer = nullptr,
                                                .filter = std::move(rank->filter)});
    return results ? detail::OutcomeFromResults(*results, *values) : detail::OutcomeFromError(results.error());
}

static auto RunSearch(const Nesso &nesso, const Json &arguments, bool privacy_default) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"query", "index", "top_k", "mode", "group", "trace", "host", "level",
                                                "service", "privacy", "reveal_values"});
        !keys)
    {
        return Failure(keys.error());
    }
    auto rank = ParseRank(arguments);
    auto index = RequireString(arguments, "index");
    auto values = ParseValues(arguments, privacy_default);
    for (const std::string *problem :
         {rank ? nullptr : &rank.error(), index ? nullptr : &index.error(), values ? nullptr : &values.error()})
    {
        if (problem != nullptr)
        {
            return Failure(*problem);
        }
    }
    std::error_code status;
    if (!std::filesystem::is_regular_file(*index, status))
    {
        return Failure("index does not exist: " + *index);
    }
    const auto results = nesso.Search(SearchRequest{.query = std::move(rank->query),
                                                    .index = std::move(*index),
                                                    .top_k = rank->top_k,
                                                    .json = true,
                                                    .mode = rank->mode,
                                                    .group = rank->group,
                                                    .trace = rank->trace,
                                                    .filter = std::move(rank->filter)});
    return results ? detail::OutcomeFromResults(*results, *values) : detail::OutcomeFromError(results.error());
}

NessoToolHost::NessoToolHost(const Nesso &nesso, bool privacy_default)
    : nesso_(&nesso), tools_(MakeTools(privacy_default)), privacy_default_(privacy_default)
{
}

auto NessoToolHost::Tools() const -> const std::vector<McpToolSpec> & { return tools_; }

auto NessoToolHost::Call(std::string_view name, const Json &arguments) -> McpToolOutcome
{
    if (name == "overview")
    {
        return RunOverview(arguments, privacy_default_);
    }
    if (name == "grep")
    {
        return RunGrep(*nesso_, arguments, privacy_default_);
    }
    if (name == "search")
    {
        return RunSearch(*nesso_, arguments, privacy_default_);
    }
    return Failure("unknown tool: " + std::string{name});
}

} // namespace nesso::cli

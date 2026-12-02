// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include "nesso/nesso.hpp"
#include "nesso/overview.hpp"
#include <cli/cli.hpp>
#include <cli/mcp_protocol.hpp>
#include <cli/mcp_tools.hpp>
#include <cli/render_json.hpp>
#include <cli/render_text.hpp>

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
    R"("top_k":{"type":"integer","minimum":1,"default":5,"description":"Maximum number of matches, or of groups with group. Not with trace."})";
constexpr std::string_view MODE_SCHEMA =
    R"("mode":{"type":"string","enum":["auto","hybrid","dense","lexical"],"default":"auto","description":"Ranking mode."})";
constexpr std::string_view GROUP_SCHEMA =
    R"("group":{"type":"boolean","default":false,"description":"One row per masked dedup group, with its occurrence count. Not with trace."})";
constexpr std::string_view TRACE_SCHEMA =
    R"("trace":{"type":"integer","minimum":1,"maximum":1000,"description":"Return every line that shares a trace_id with the top N hits, instead of the matches. Not with top_k or group."})";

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

static auto MakeTools() -> std::vector<McpToolSpec>
{
    std::vector<McpToolSpec> tools;
    tools.push_back(
        {.name = "overview",
         .title = "List event types",
         .description = "List the distinct event types of log files, rarest first or latest first, with a count and "
                        "the first line of each. Numbers, ids, and timestamps are masked when grouping. No model is "
                        "loaded. Start here to see what a log contains. Each result block is one JSON row "
                        "(schema_version 2, record event_type).",
         .input_schema = Object(
             {FILES_SCHEMA,
              R"("top_k":{"type":"integer","minimum":1,"default":20,"description":"Maximum number of event types."})",
              R"("by":{"type":"string","enum":["rare","new"],"default":"rare","description":"rare: fewest lines first. new: latest first appearance first. Pass files oldest first."})",
              JSON_FIELD_SCHEMA},
             R"(["files"])")});
    tools.push_back(
        {.name = "grep",
         .title = "Search files by meaning",
         .description = "Rank the lines of log files against a natural-language query, by meaning and by words. Embeds "
                        "the files on every call (the local model loads once, on the first call), so use search on "
                        "a corpus for repeated queries. Each result block is one JSON row (schema_version 2: rank, "
                        "source, kind, line, "
                        "score, text, occurrences, mode, dense, lexical, and trace_id and span_id when the line has "
                        "them). With trace the rows are trace_line records.",
         .input_schema = Object(
             {QUERY_SCHEMA, FILES_SCHEMA, TOP_K_SCHEMA, MODE_SCHEMA, GROUP_SCHEMA, JSON_FIELD_SCHEMA, TRACE_SCHEMA},
             R"(["query","files"])")});
    tools.push_back(
        {.name = "search",
         .title = "Search a corpus by meaning",
         .description = "Rank the lines of a corpus file that nesso index wrote, by meaning and by words. The server "
                        "never writes a corpus: run nesso index -o corpus.nesso FILES first. Each result block is "
                        "one JSON row, as for grep.",
         .input_schema = Object(
             {QUERY_SCHEMA,
              R"("index":{"type":"string","description":"Corpus file written by nesso index. A relative path resolves against the server's working directory."})",
              TOP_K_SCHEMA, MODE_SCHEMA, GROUP_SCHEMA, TRACE_SCHEMA},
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
    std::string text = FormatErrorMessage(error);
    // Nothing ranked is a result. No kept line to rank is a failure, with its reason.
    if (error.kind == ErrorKind::NoMatches)
    {
        return Empty(text.empty() ? "No matches." : std::move(text));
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

// An integer from 1 to `maximum`. Absent is `fallback`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a default and an upper bound, both counts.
static auto OptionalCount(const Json &arguments, std::string_view key, std::size_t fallback, std::size_t maximum)
    -> Parsed<std::size_t>
{
    const auto member = arguments.find(key);
    if (member == arguments.end())
    {
        return fallback;
    }
    if (!member->is_number_unsigned() || member->get<std::uint64_t>() == 0 || member->get<std::uint64_t>() > maximum)
    {
        return std::unexpected(std::string{key} + (maximum == SIZE_MAX
                                                       ? " must be a positive integer"
                                                       : " must be an integer from 1 to " + std::to_string(maximum)));
    }
    return member->get<std::size_t>();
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
};
} // namespace

static auto ParseRank(const Json &arguments) -> Parsed<RankArguments>
{
    auto query = RequireString(arguments, "query");
    if (!query)
    {
        return std::unexpected(query.error());
    }
    auto top_k = OptionalCount(arguments, "top_k", DEFAULT_TEXT_TOP_K, SIZE_MAX);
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
    return RankArguments{
        .query = std::move(*query), .top_k = *top_k, .mode = ToSearchMode(*mode), .group = *group, .trace = *trace};
}

auto detail::OutcomeFromResults(const TextResults &results) -> McpToolOutcome
{
    McpToolOutcome outcome;
    if (results.trace)
    {
        const std::vector<FollowedTrace> &traces = results.trace->traces;
        for (std::size_t index = 0; index < traces.size(); ++index)
        {
            for (std::size_t position = 0; position < traces[index].rows.size(); ++position)
            {
                outcome.rows.push_back(RenderTraceLineJson(traces[index], index + 1, position + 1));
            }
        }
        return outcome.rows.empty() ? Empty("No hit has a trace_id to follow.") : outcome;
    }
    for (std::size_t index = 0; index < results.matches.size(); ++index)
    {
        outcome.rows.push_back(RenderMatchJson(results.matches[index], index + 1));
    }
    return outcome.rows.empty() ? Empty("No matches.") : outcome;
}

static auto RunOverview(const Json &arguments) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"files", "top_k", "by", "json_field"}); !keys)
    {
        return Failure(keys.error());
    }
    auto files = ParseFiles(arguments);
    auto top_k = OptionalCount(arguments, "top_k", DEFAULT_OVERVIEW_TOP_K, SIZE_MAX);
    auto order = OptionalChoice(arguments, "by", "rare", {"rare", "new"});
    auto json_field = OptionalString(arguments, "json_field", "message");
    for (const std::string *problem : {files ? nullptr : &files.error(), top_k ? nullptr : &top_k.error(),
                                       order ? nullptr : &order.error(), json_field ? nullptr : &json_field.error()})
    {
        if (problem != nullptr)
        {
            return Failure(*problem);
        }
    }
    const auto results = Overview(OverviewRequest{.files = std::move(*files),
                                                  .top_k = *top_k,
                                                  .json_field = std::move(*json_field),
                                                  .order = *order == "new" ? EventOrder::New : EventOrder::Rare,
                                                  .archive_limits = {},
                                                  .max_types = DEFAULT_MAX_EVENT_TYPES});
    if (!results)
    {
        return detail::OutcomeFromError(results.error());
    }
    McpToolOutcome outcome;
    for (std::size_t index = 0; index < results->rows.size(); ++index)
    {
        outcome.rows.push_back(RenderEventTypeJson(*results, results->rows[index], index + 1));
    }
    return outcome;
}

static auto RunGrep(const Nesso &nesso, const Json &arguments) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"query", "files", "top_k", "mode", "group", "json_field", "trace"});
        !keys)
    {
        return Failure(keys.error());
    }
    auto rank = ParseRank(arguments);
    auto files = ParseFiles(arguments);
    auto json_field = OptionalString(arguments, "json_field", "message");
    for (const std::string *problem :
         {rank ? nullptr : &rank.error(), files ? nullptr : &files.error(), json_field ? nullptr : &json_field.error()})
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
                                                .observer = nullptr});
    return results ? detail::OutcomeFromResults(*results) : detail::OutcomeFromError(results.error());
}

static auto RunSearch(const Nesso &nesso, const Json &arguments) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"query", "index", "top_k", "mode", "group", "trace"}); !keys)
    {
        return Failure(keys.error());
    }
    auto rank = ParseRank(arguments);
    auto index = RequireString(arguments, "index");
    for (const std::string *problem : {rank ? nullptr : &rank.error(), index ? nullptr : &index.error()})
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
                                                    .trace = rank->trace});
    return results ? detail::OutcomeFromResults(*results) : detail::OutcomeFromError(results.error());
}

NessoToolHost::NessoToolHost(const Nesso &nesso) : nesso_(&nesso), tools_(MakeTools()) {}

auto NessoToolHost::Tools() const -> const std::vector<McpToolSpec> & { return tools_; }

auto NessoToolHost::Call(std::string_view name, const Json &arguments) -> McpToolOutcome
{
    if (name == "overview")
    {
        return RunOverview(arguments);
    }
    if (name == "grep")
    {
        return RunGrep(*nesso_, arguments);
    }
    if (name == "search")
    {
        return RunSearch(*nesso_, arguments);
    }
    return Failure("unknown tool: " + std::string{name});
}

} // namespace nesso::cli

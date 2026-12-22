// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include "nesso/field_filter.hpp"
#include "nesso/nesso.hpp"
#include "nesso/overview.hpp"
#include <cli/grep_session.hpp>
#include <cli/mcp_protocol.hpp>
#include <cli/mcp_render.hpp>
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

// The schemas name each argument and its default. The server checks ranges and
// lengths and names them in its error result, so the schemas leave them out:
// the tool list is sent with every request a client makes.
constexpr std::string_view FILES_SCHEMA =
    R"("files":{"type":"array","items":{"type":"string"},"description":"Log paths."})";
constexpr std::string_view JSON_FIELD_SCHEMA =
    R"("json_field":{"type":"string","description":"JSON field. Default message."})";
constexpr std::string_view QUERY_SCHEMA = R"("query":{"type":"string","description":"Query or id."})";
constexpr std::string_view TOP_K_SCHEMA = R"("top_k":{"type":"integer","default":5,"description":"Maximum matches."})";
constexpr std::string_view MODE_SCHEMA = R"("mode":{"type":"string","enum":["auto","hybrid","dense","lexical"]})";
constexpr std::string_view GROUP_SCHEMA = R"("group":{"type":"boolean","description":"Collapse templates."})";
constexpr std::string_view FORMAT_SCHEMA =
    R"("format":{"type":"string","enum":["text","json"],"description":"text or json."})";
constexpr std::string_view TRACE_SCHEMA = R"("trace":{"type":"string","description":"Trace id."})";
constexpr std::string_view SERVICE_SCHEMA = R"("service":{"type":"string","description":"Service."})";
constexpr std::string_view LEVEL_SCHEMA = R"("level":{"type":"string","description":"Level."})";

// The server's default goes into the schema, so a client reads the one it gets.
static auto PrivacySchema(bool privacy_default) -> std::string
{
    return std::string{R"("privacy":{"type":"boolean","default":)"} + (privacy_default ? "true" : "false") +
           R"(,"description":"Mask variable values."})";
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
    schema.push_back('}');
    return schema;
}

static auto MakeTools(bool privacy_default) -> std::vector<McpToolSpec>
{
    const std::string privacy = PrivacySchema(privacy_default);
    std::vector<McpToolSpec> tools;
    tools.push_back(
        {.name = "overview",
         .description = "List the event types of log files, rarest or newest first, with count, first and last "
                        "position, and an example line. One JSON object of at most max_bytes. No model.",
         .input_schema =
             Object({FILES_SCHEMA, R"("top_k":{"type":"integer","default":10,"description":"Maximum event types."})",
                     R"("by":{"type":"string","enum":["rare","new"]})",
                     R"("max_bytes":{"type":"integer","default":8192,"description":"Size cap, 512 to 65536."})",
                     JSON_FIELD_SCHEMA, privacy},
                    R"(["files"])")});
    tools.push_back(
        {.name = "grep",
         .description = "Rank log lines by meaning and words. For an id or exact string, raise top_k or pass trace. "
                        "group collapses repeats. Use search to repeat.",
         .input_schema = Object({QUERY_SCHEMA, FILES_SCHEMA, TOP_K_SCHEMA, MODE_SCHEMA, GROUP_SCHEMA, TRACE_SCHEMA,
                                 SERVICE_SCHEMA, LEVEL_SCHEMA, JSON_FIELD_SCHEMA, privacy, FORMAT_SCHEMA},
                                R"(["query","files"])")});
    tools.push_back(
        {.name = "search",
         .description = "Rank indexed lines by meaning and words. For an id or exact string, raise top_k or pass "
                        "trace. group collapses repeats. Identical text is one row.",
         .input_schema =
             Object({QUERY_SCHEMA, R"("index":{"type":"string","description":"Index file."})", TOP_K_SCHEMA,
                     MODE_SCHEMA, GROUP_SCHEMA, TRACE_SCHEMA, SERVICE_SCHEMA, LEVEL_SCHEMA, privacy, FORMAT_SCHEMA},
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

// One `FormatStaleSource` line per source `search` could not read again, each
// on one line, joined by '\n'. Empty when every source was read.
static auto StaleSourceLines(const std::vector<StaleSource> &sources) -> std::string
{
    std::string lines;
    for (const StaleSource &source : sources)
    {
        lines.append(lines.empty() ? "" : "\n");
        lines.append(OneLine(FormatStaleSource(source)));
    }
    return lines;
}

// `block`, then the stale source lines on lines of their own.
static auto WithStaleSources(std::string block, const std::vector<StaleSource> &sources) -> std::string
{
    if (const std::string lines = StaleSourceLines(sources); !lines.empty())
    {
        block.push_back('\n');
        block.append(lines);
    }
    return block;
}

auto detail::OutcomeFromError(const Error &error) -> McpToolOutcome
{
    std::string text = FormatErrorMessage(error, "json_field");
    // Nothing ranked is a result. No kept line to rank is a failure, with its reason.
    if (error.kind == ErrorKind::NoMatches)
    {
        return Empty(WithStaleSources(text.empty() ? "No matches." : std::move(text), error.stale_sources));
    }
    if (error.kind == ErrorKind::EmptyInput)
    {
        return Failure(
            WithStaleSources(text.empty() ? "No line was kept from the input." : std::move(text), error.stale_sources));
    }
    return Failure(WithStaleSources(text.empty() ? "Error: the request failed" : std::move(text), error.stale_sources));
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

// `privacy`. Absent is the server default.
static auto ParsePrivacy(const Json &arguments, bool privacy_default) -> Parsed<ValueDisplay>
{
    const auto member = arguments.find("privacy");
    if (member == arguments.end())
    {
        return ValueDisplayFor(privacy_default, false);
    }
    if (!member->is_boolean())
    {
        return std::unexpected("privacy must be true or false");
    }
    return ValueDisplayFor(member->get<bool>(), false);
}

static auto OneFilter(const Json &arguments, std::string_view key, std::vector<std::string> &into) -> Parsed<bool>
{
    auto value = OptionalString(arguments, key, "");
    if (!value)
    {
        return std::unexpected(value.error());
    }
    if (!value->empty())
    {
        into.push_back(std::move(*value));
    }
    return true;
}

static auto ParseFilters(const Json &arguments) -> Parsed<FieldFilter>
{
    FieldFilter filter;
    auto trace = OneFilter(arguments, "trace", filter.trace);
    auto service = OneFilter(arguments, "service", filter.service);
    auto level = OneFilter(arguments, "level", filter.level);
    for (const Parsed<bool> *parsed : {&trace, &service, &level})
    {
        if (!*parsed)
        {
            return std::unexpected(parsed->error());
        }
    }
    return filter;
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
    ResultFormat format = ResultFormat::Text;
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
    auto format = OptionalChoice(arguments, "format", "text", {"text", "json"});
    if (!format)
    {
        return std::unexpected(format.error());
    }
    return RankArguments{.query = std::move(*query),
                         .top_k = *top_k,
                         .mode = ToSearchMode(*mode),
                         .group = *group,
                         .format = *format == "json" ? ResultFormat::Json : ResultFormat::Text};
}

auto detail::OutcomeFromResults(const TextResults &results, ResultFormat format, bool group, ValueDisplay values)
    -> McpToolOutcome
{
    if (results.matches.empty())
    {
        return Empty(WithStaleSources("No matches.", results.stale_sources));
    }
    if (format == ResultFormat::Text)
    {
        return McpToolOutcome{
            .rows = {WithStaleSources(RenderCompactRows(results, group, values), results.stale_sources)},
            .is_error = false};
    }
    McpToolOutcome outcome;
    for (std::size_t index = 0; index < results.matches.size(); ++index)
    {
        outcome.rows.push_back(RenderMatchJson(results.matches[index], index + 1, values));
    }
    // Not a JSON row: its own block, after them.
    if (std::string lines = StaleSourceLines(results.stale_sources); !lines.empty())
    {
        outcome.rows.push_back(std::move(lines));
    }
    return outcome;
}

static auto RunOverview(const Json &arguments, bool privacy_default) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"files", "top_k", "by", "max_bytes", "json_field", "privacy"}); !keys)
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
    auto values = ParsePrivacy(arguments, privacy_default);
    for (const std::string *problem : {files ? nullptr : &files.error(), top_k ? nullptr : &top_k.error(),
                                       order ? nullptr : &order.error(), max_bytes ? nullptr : &max_bytes.error(),
                                       json_field ? nullptr : &json_field.error(), values ? nullptr : &values.error()})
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
                                                  .json_field_explicit = arguments.contains("json_field"),
                                                  .order = event_order,
                                                  .archive_limits = {},
                                                  .max_types = DEFAULT_MAX_EVENT_TYPES});
    if (!results)
    {
        return detail::OutcomeFromError(results.error());
    }
    return McpToolOutcome{.rows = {RenderOverviewJson(*results, event_order, *values, *max_bytes)}, .is_error = false};
}

static auto RunGrep(GrepSession &session, const Json &arguments, bool privacy_default) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(arguments, {"query", "files", "top_k", "mode", "group", "trace", "service", "level",
                                                "json_field", "privacy", "format"});
        !keys)
    {
        return Failure(keys.error());
    }
    auto rank = ParseRank(arguments);
    auto files = ParseFiles(arguments);
    auto filters = ParseFilters(arguments);
    auto json_field = OptionalString(arguments, "json_field", "message");
    auto values = ParsePrivacy(arguments, privacy_default);
    for (const std::string *problem :
         {rank ? nullptr : &rank.error(), files ? nullptr : &files.error(), filters ? nullptr : &filters.error(),
          json_field ? nullptr : &json_field.error(), values ? nullptr : &values.error()})
    {
        if (problem != nullptr)
        {
            return Failure(*problem);
        }
    }
    // No progress and no observer: nothing but the response reaches stdout.
    const auto results = session.Grep(GrepRequest{.query = std::move(rank->query),
                                                  .files = std::move(*files),
                                                  .top_k = rank->top_k,
                                                  .json_field = std::move(*json_field),
                                                  .json_field_explicit = arguments.contains("json_field"),
                                                  .progress = false,
                                                  .json = true,
                                                  .mode = rank->mode,
                                                  .group = rank->group,
                                                  .collapse = !rank->group,
                                                  .trace = 0,
                                                  .archive_limits = {},
                                                  .observer = nullptr,
                                                  .filter = std::move(*filters)});
    return results ? detail::OutcomeFromResults(*results, rank->format, rank->group, *values)
                   : detail::OutcomeFromError(results.error());
}

static auto RunSearch(const Nesso &nesso, const Json &arguments, bool privacy_default) -> McpToolOutcome
{
    if (const auto keys = CheckKeys(
            arguments, {"query", "index", "top_k", "mode", "group", "trace", "service", "level", "privacy", "format"});
        !keys)
    {
        return Failure(keys.error());
    }
    auto rank = ParseRank(arguments);
    auto index = RequireString(arguments, "index");
    auto filters = ParseFilters(arguments);
    auto values = ParsePrivacy(arguments, privacy_default);
    for (const std::string *problem : {rank ? nullptr : &rank.error(), index ? nullptr : &index.error(),
                                       filters ? nullptr : &filters.error(), values ? nullptr : &values.error()})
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
                                                    .collapse = !rank->group,
                                                    .trace = 0,
                                                    .filter = std::move(*filters)});
    return results ? detail::OutcomeFromResults(*results, rank->format, rank->group, *values)
                   : detail::OutcomeFromError(results.error());
}

NessoToolHost::NessoToolHost(const Nesso &nesso, bool privacy_default, GrepSessionOptions session)
    : nesso_(&nesso), tools_(MakeTools(privacy_default)), privacy_default_(privacy_default), session_(nesso, session)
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
        return RunGrep(session_, arguments, privacy_default_);
    }
    if (name == "search")
    {
        return RunSearch(*nesso_, arguments, privacy_default_);
    }
    return Failure("unknown tool: " + std::string{name});
}

} // namespace nesso::cli

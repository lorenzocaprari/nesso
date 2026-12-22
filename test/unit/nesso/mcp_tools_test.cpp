// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/mcp_render.hpp>
#include <cli/mcp_tools.hpp>
#include <cli/render_json.hpp>
#include <cli/value_display.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>
#include <nesso/overview.hpp>

#include "test_embedder_identity.hpp"

#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace
{

using Json = nlohmann::json;
using nesso::cli::ValueDisplay;

class TempDir
{
  public:
    TempDir() : path_(std::filesystem::temp_directory_path() / ("nesso_mcp_tools_" + std::to_string(getpid())))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }

    TempDir(const TempDir &) = delete;
    auto operator=(const TempDir &) -> TempDir & = delete;
    TempDir(TempDir &&) = delete;
    auto operator=(TempDir &&) -> TempDir & = delete;

    ~TempDir() { std::filesystem::remove_all(path_); }

    [[nodiscard]] auto Write(std::string_view name, std::string_view text) const -> std::string
    {
        const std::filesystem::path file = path_ / name;
        std::ofstream output(file, std::ios::binary);
        output << text;
        REQUIRE(output);
        return file.string();
    }

    [[nodiscard]] auto Path(std::string_view name) const -> std::string { return (path_ / name).string(); }

  private:
    std::filesystem::path path_;
};

// Every line has the same dense score, so ranking falls to the lexical side and
// to input order.
class FlatEmbedder final : public nesso::embed::Embedder
{
  public:
    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return std::vector<float>{1.F, 0.F, 0.F, 0.F};
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        return std::vector<std::vector<float>>(texts.size(), std::vector<float>{1.F, 0.F, 0.F, 0.F});
    }
};

struct Fixture
{
    explicit Fixture(bool privacy_default = true) : host(app, privacy_default) {}

    TempDir dir;
    nesso::Nesso app{nesso::Config{}, std::make_unique<FlatEmbedder>()};
    nesso::cli::NessoToolHost host;

    auto Call(std::string_view tool, const std::string &arguments) -> nesso::cli::McpToolOutcome
    {
        return host.Call(tool, Json::parse(arguments));
    }
};

auto Quoted(const std::string &text) -> std::string { return Json(text).dump(); }

// The tools/list array of a server whose privacy default is true: name,
// description, and inputSchema of each tool. A wording change edits it on purpose.
constexpr std::string_view LISTED_TOOLS =
    R"([{"name":"overview","description":"List the event types of log files, rarest or newest first, with count, first and last position, and an example line. One JSON object of at most max_bytes. No model.","inputSchema":{"type":"object","properties":{"files":{"type":"array","items":{"type":"string"},"description":"Log paths."},"top_k":{"type":"integer","default":10,"description":"Maximum event types."},"by":{"type":"string","enum":["rare","new"]},"max_bytes":{"type":"integer","default":8192,"description":"Size cap, 512 to 65536."},"json_field":{"type":"string","description":"JSON field. Default message."},"privacy":{"type":"boolean","default":true,"description":"Mask variable values."}},"required":["files"]}},{"name":"grep","description":"Rank log lines by meaning and words. For an id or exact string, raise top_k or pass trace. group collapses repeats. Use search to repeat.","inputSchema":{"type":"object","properties":{"query":{"type":"string","description":"Query or id."},"files":{"type":"array","items":{"type":"string"},"description":"Log paths."},"top_k":{"type":"integer","default":5,"description":"Maximum matches."},"mode":{"type":"string","enum":["auto","hybrid","dense","lexical"]},"group":{"type":"boolean","description":"Collapse templates."},"trace":{"type":"string","description":"Trace id."},"service":{"type":"string","description":"Service."},"level":{"type":"string","description":"Level."},"json_field":{"type":"string","description":"JSON field. Default message."},"privacy":{"type":"boolean","default":true,"description":"Mask variable values."},"format":{"type":"string","enum":["text","json"],"description":"text or json."}},"required":["query","files"]}},{"name":"search","description":"Rank indexed lines by meaning and words. For an id or exact string, raise top_k or pass trace. group collapses repeats. Identical text is one row.","inputSchema":{"type":"object","properties":{"query":{"type":"string","description":"Query or id."},"index":{"type":"string","description":"Index file."},"top_k":{"type":"integer","default":5,"description":"Maximum matches."},"mode":{"type":"string","enum":["auto","hybrid","dense","lexical"]},"group":{"type":"boolean","description":"Collapse templates."},"trace":{"type":"string","description":"Trace id."},"service":{"type":"string","description":"Service."},"level":{"type":"string","description":"Level."},"privacy":{"type":"boolean","default":true,"description":"Mask variable values."},"format":{"type":"string","enum":["text","json"],"description":"text or json."}},"required":["query","index"]}}])";

constexpr std::string_view TOOLS_LIST_LINE =
    R"({"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"overview","description":"List the event types of log files, rarest or newest first, with count, first and last position, and an example line. One JSON object of at most max_bytes. No model.","inputSchema":{"type":"object","properties":{"files":{"type":"array","items":{"type":"string"},"description":"Log paths."},"top_k":{"type":"integer","default":10,"description":"Maximum event types."},"by":{"type":"string","enum":["rare","new"]},"max_bytes":{"type":"integer","default":8192,"description":"Size cap, 512 to 65536."},"json_field":{"type":"string","description":"JSON field. Default message."},"privacy":{"type":"boolean","default":true,"description":"Mask variable values."}},"required":["files"]},"annotations":{"readOnlyHint":true,"destructiveHint":false,"idempotentHint":true,"openWorldHint":false}},{"name":"grep","description":"Rank log lines by meaning and words. For an id or exact string, raise top_k or pass trace. group collapses repeats. Use search to repeat.","inputSchema":{"type":"object","properties":{"query":{"type":"string","description":"Query or id."},"files":{"type":"array","items":{"type":"string"},"description":"Log paths."},"top_k":{"type":"integer","default":5,"description":"Maximum matches."},"mode":{"type":"string","enum":["auto","hybrid","dense","lexical"]},"group":{"type":"boolean","description":"Collapse templates."},"trace":{"type":"string","description":"Trace id."},"service":{"type":"string","description":"Service."},"level":{"type":"string","description":"Level."},"json_field":{"type":"string","description":"JSON field. Default message."},"privacy":{"type":"boolean","default":true,"description":"Mask variable values."},"format":{"type":"string","enum":["text","json"],"description":"text or json."}},"required":["query","files"]},"annotations":{"readOnlyHint":true,"destructiveHint":false,"idempotentHint":true,"openWorldHint":false}},{"name":"search","description":"Rank indexed lines by meaning and words. For an id or exact string, raise top_k or pass trace. group collapses repeats. Identical text is one row.","inputSchema":{"type":"object","properties":{"query":{"type":"string","description":"Query or id."},"index":{"type":"string","description":"Index file."},"top_k":{"type":"integer","default":5,"description":"Maximum matches."},"mode":{"type":"string","enum":["auto","hybrid","dense","lexical"]},"group":{"type":"boolean","description":"Collapse templates."},"trace":{"type":"string","description":"Trace id."},"service":{"type":"string","description":"Service."},"level":{"type":"string","description":"Level."},"privacy":{"type":"boolean","default":true,"description":"Mask variable values."},"format":{"type":"string","enum":["text","json"],"description":"text or json."}},"required":["query","index"]},"annotations":{"readOnlyHint":true,"destructiveHint":false,"idempotentHint":true,"openWorldHint":false}}]}})";

// The same text for a server started with --no-privacy.
auto WithPrivacyOff(std::string_view text) -> std::string
{
    const std::string from = R"("privacy":{"type":"boolean","default":true,)";
    const std::string into = R"("privacy":{"type":"boolean","default":false,)";
    std::string out{text};
    for (std::size_t at = out.find(from); at != std::string::npos; at = out.find(from, at + into.size()))
    {
        out.replace(at, from.size(), into);
    }
    return out;
}

// The tools/list line a server sends after initialize.
auto ToolsListLine(nesso::cli::NessoToolHost &host) -> std::string
{
    nesso::cli::McpServer server{host, "0.0.0"};
    REQUIRE(
        server.Handle(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}})"));
    const auto line = server.Handle(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    REQUIRE(line);
    return *line;
}

// name, description, and inputSchema of each tool of a tools/list line, as compact JSON.
auto ListedTools(const std::string &line) -> std::string
{
    using Ordered = nlohmann::ordered_json;
    Ordered tools = Ordered::array();
    for (const Ordered &tool : Ordered::parse(line)["result"]["tools"])
    {
        Ordered kept = Ordered::object();
        kept["name"] = tool["name"];
        kept["description"] = tool["description"];
        kept["inputSchema"] = tool["inputSchema"];
        tools.push_back(std::move(kept));
    }
    return tools.dump();
}

// Every object key anywhere in `value`.
void CollectKeys(const Json &value, std::vector<std::string> &keys)
{
    std::vector<const Json *> pending{&value};
    while (!pending.empty())
    {
        const Json *current = pending.back();
        pending.pop_back();
        if (current->is_object())
        {
            for (const auto &member : current->items())
            {
                keys.push_back(member.key());
                pending.push_back(&member.value());
            }
        }
        else if (current->is_array())
        {
            for (const Json &item : *current)
            {
                pending.push_back(&item);
            }
        }
    }
}

// The log of privacy.feature, and the values its scenarios hide.
constexpr std::string_view PRIVACY_LOG =
    "2026-12-02T10:00:00Z dn228 sshd[4242]: accepted login for alice@example.org from 10.0.0.7 session "
    "123e4567-e89b-12d3-a456-426614174000\n"
    "2026-12-02T10:00:05Z dn229 sshd[4243]: accepted login for bob@example.org from 10.0.0.8 session "
    "223e4567-e89b-12d3-a456-426614174001\n"
    "disk sda is healthy\n";
constexpr std::array<std::string_view, 8> PRIVACY_SECRETS{"dn228",       "10.0.0.7", "123e4567", "alice",
                                                          "example.org", "bob",      "10.0.0.8", "dn229"};

// The text after `<line>:<score>:` of each row of a text block, in order. Header lines are skipped.
auto TextRows(const std::string &block) -> std::vector<std::string>
{
    std::vector<std::string> rows;
    std::size_t start = 0;
    while (start <= block.size())
    {
        const std::size_t end = std::min(block.find('\n', start), block.size());
        const std::string line = block.substr(start, end - start);
        if (!line.starts_with("== "))
        {
            rows.push_back(line.substr(line.find(':', line.find(':') + 1) + 1));
        }
        start = end + 1;
    }
    return rows;
}

} // namespace

TEST_CASE("the host offers overview, grep, and search with object schemas", "[mcp_tools]")
{
    Fixture fixture;
    const auto &tools = fixture.host.Tools();
    REQUIRE(tools.size() == 3);
    CHECK(tools[0].name == "overview");
    CHECK(tools[1].name == "grep");
    CHECK(tools[2].name == "search");
    const std::vector<std::vector<std::string>> properties{
        {"files", "top_k", "by", "max_bytes", "json_field", "privacy"},
        {"query", "files", "top_k", "mode", "group", "trace", "service", "level", "json_field", "privacy", "format"},
        {"query", "index", "top_k", "mode", "group", "trace", "service", "level", "privacy", "format"}};
    for (std::size_t tool = 0; tool < tools.size(); ++tool)
    {
        CHECK_FALSE(tools[tool].description.empty());
        const nlohmann::ordered_json schema = nlohmann::ordered_json::parse(tools[tool].input_schema);
        CHECK(schema["type"] == "object");
        std::vector<std::string> names;
        for (const auto &member : schema["properties"].items())
        {
            names.push_back(member.key());
        }
        CHECK(names == properties[tool]);
        for (const auto &required : schema["required"])
        {
            CHECK(schema["properties"].contains(required.get<std::string>()));
        }
        CHECK(schema["properties"]["privacy"]["type"] == "boolean");
        CHECK(schema["properties"]["privacy"]["default"] == true);
    }
    CHECK(Json::parse(tools[0].input_schema)["required"] == Json::parse(R"(["files"])"));
    CHECK(Json::parse(tools[1].input_schema)["required"] == Json::parse(R"(["query","files"])"));
    CHECK(Json::parse(tools[2].input_schema)["required"] == Json::parse(R"(["query","index"])"));
    CHECK(Json::parse(tools[1].input_schema)["properties"]["top_k"]["default"] == 5);
    CHECK(Json::parse(tools[2].input_schema)["properties"]["top_k"]["default"] == 5);
    const Fixture shown{false};
    for (const nesso::cli::McpToolSpec &tool : shown.host.Tools())
    {
        CHECK(Json::parse(tool.input_schema)["properties"]["privacy"]["default"] == false);
    }
}
TEST_CASE("the overview schema states its defaults and its byte budget", "[mcp_tools]")
{
    const Fixture fixture;
    const nesso::cli::McpToolSpec &overview = fixture.host.Tools().front();
    const Json properties = Json::parse(overview.input_schema)["properties"];
    CHECK(properties["top_k"]["default"] == 10);
    CHECK(properties["max_bytes"]["type"] == "integer");
    CHECK(properties["max_bytes"]["default"] == 8192);
    CHECK(properties["max_bytes"]["description"] == "Size cap, 512 to 65536.");
    CHECK(properties["by"]["enum"] == Json::parse(R"(["rare","new"])"));
    CHECK_FALSE(properties.contains("query"));
    CHECK_FALSE(properties.contains("format"));
    CHECK(overview.description.contains("first and last position"));
    CHECK(overview.description.contains("max_bytes"));
}

TEST_CASE("the tool list is at most 2,700 bytes", "[mcp_tools][budget]")
{
    constexpr std::size_t budget = 2700;
    for (const bool privacy_default : {true, false})
    {
        Fixture fixture{privacy_default};
        const std::string listed = ListedTools(ToolsListLine(fixture.host));
        CHECK(listed.size() <= budget);
    }
}

TEST_CASE("the initialize instructions are pinned and at most 400 bytes", "[mcp_tools][budget]")
{
    for (const bool privacy_default : {true, false})
    {
        Fixture fixture{privacy_default};
        nesso::cli::McpServer server{fixture.host, "0.0.0"};
        const auto line = server.Handle(
            R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}})");
        REQUIRE(line);
        const auto reply = nlohmann::json::parse(*line);
        CHECK(reply["result"]["instructions"] == nesso::cli::MCP_INSTRUCTIONS);
    }
    CHECK(nesso::cli::MCP_INSTRUCTIONS.size() <= nesso::cli::MAX_MCP_INSTRUCTIONS_BYTES);
    CHECK(nesso::cli::MAX_MCP_INSTRUCTIONS_BYTES == 400);
    CHECK(nesso::cli::MCP_INSTRUCTIONS.size() == 357);
}

TEST_CASE("the tool list is pinned", "[mcp_tools][budget]")
{
    Fixture fixture;
    const std::string line = ToolsListLine(fixture.host);
    CHECK(ListedTools(line) == LISTED_TOOLS);
    CHECK(line == TOOLS_LIST_LINE);
    CHECK(LISTED_TOOLS.size() == 2573);

    Fixture shown{false};
    const std::string shown_line = ToolsListLine(shown.host);
    CHECK(ListedTools(shown_line) == WithPrivacyOff(LISTED_TOOLS));
    CHECK(shown_line == WithPrivacyOff(TOOLS_LIST_LINE));
    CHECK(WithPrivacyOff(LISTED_TOOLS).size() == 2576);
}

TEST_CASE("grep and search say how to look up an id and that group collapses repeats", "[mcp_tools]")
{
    const Fixture fixture;
    const std::vector<nesso::cli::McpToolSpec> &tools = fixture.host.Tools();
    REQUIRE(tools.size() == 3);
    CHECK(tools[1].description.contains("raise top_k or pass trace"));
    CHECK(tools[2].description.contains("raise top_k or pass trace"));
    CHECK(tools[1].description.contains("group collapses repeats"));
    CHECK(tools[2].description.contains("group collapses repeats"));
    CHECK(tools[2].description.contains("Identical text is one row."));
    for (std::size_t index = 1; index < tools.size(); ++index)
    {
        CHECK(Json::parse(tools[index].input_schema)["properties"]["format"]["description"] == "text or json.");
        CHECK(Json::parse(tools[index].input_schema)["properties"].contains("trace"));
        CHECK(Json::parse(tools[index].input_schema)["properties"].contains("service"));
        CHECK(Json::parse(tools[index].input_schema)["properties"].contains("level"));
    }
}

TEST_CASE("the schemas have no title, additionalProperties, minimum, maximum, or minItems", "[mcp_tools][budget]")
{
    Fixture fixture;
    const std::string line = ToolsListLine(fixture.host);
    std::vector<std::string> keys;
    CollectKeys(Json::parse(line), keys);
    for (const char *dropped :
         {"title", "additionalProperties", "minimum", "maximum", "minItems", "minLength", "oneOf"})
    {
        CHECK(std::ranges::find(keys, dropped) == keys.end());
    }
}
TEST_CASE("an unlisted tool is an error outcome", "[mcp_tools]")
{
    Fixture fixture;
    const auto outcome = fixture.Call("index", "{}");
    CHECK(outcome.is_error);
    CHECK(outcome.rows == std::vector<std::string>{"unknown tool: index"});
}

TEST_CASE("overview returns one compact object, not the --json rows", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log =
        fixture.dir.Write("app.log", "kernel panic\ndisk 1 is healthy\ndisk 2 is healthy\ndisk 3 is healthy\n");

    const auto outcome = fixture.Call("overview", R"({"files":[)" + Quoted(log) + "]}");
    CHECK_FALSE(outcome.is_error);
    REQUIRE(outcome.rows.size() == 1);
    CHECK(outcome.rows[0] ==
          R"({"schema_version":2,"record":"overview","by":"rare","lines":4,"types":2,"source":)" + Quoted(log) +
              R"(,"rows":[{"rank":1,"count":1,"first_seen":1,"last_seen":1,"line":1,"text":"kernel panic"},)"
              R"({"rank":2,"count":3,"first_seen":2,"last_seen":4,"line":2,"text":"disk <*> is healthy"}],)"
              R"("omitted":0,"truncated":false})");

    const auto expected =
        nesso::Overview(nesso::OverviewRequest{.files = {log}, .top_k = nesso::cli::DEFAULT_TOOL_OVERVIEW_TOP_K});
    REQUIRE(expected);
    CHECK(outcome.rows[0] == nesso::cli::RenderOverviewJson(*expected, nesso::EventOrder::Rare, ValueDisplay::Masked,
                                                            nesso::cli::DEFAULT_OVERVIEW_MAX_BYTES));
    CHECK_FALSE(outcome.rows[0].contains("\"key\""));
    CHECK_FALSE(outcome.rows[0].contains("\"kind\""));
    CHECK_FALSE(outcome.rows[0].contains("event_type"));

    // Two files name the source on each row instead.
    const std::string other = fixture.dir.Write("other.log", "kernel oops\n");
    const auto both = fixture.Call("overview", R"({"files":[)" + Quoted(log) + "," + Quoted(other) + "]}");
    REQUIRE(both.rows.size() == 1);
    const Json object = Json::parse(both.rows[0]);
    CHECK_FALSE(object.contains("source"));
    for (const Json &row : object["rows"])
    {
        CHECK(row.contains("source"));
        CHECK_FALSE(row.contains("kind"));
    }
}

TEST_CASE("overview takes top_k, by, and json_field", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write(
        "events.jsonl", "{\"msg\":\"alpha one\"}\n{\"msg\":\"beta two\"}\n{\"msg\":\"beta three\"}\n");

    const auto outcome =
        fixture.Call("overview", R"({"files":[)" + Quoted(log) + R"(],"top_k":1,"by":"new","json_field":"msg"})");
    CHECK_FALSE(outcome.is_error);
    REQUIRE(outcome.rows.size() == 1);
    const Json object = Json::parse(outcome.rows[0]);
    CHECK(object["schema_version"] == 2);
    CHECK(object["record"] == "overview");
    CHECK(object["by"] == "new");
    CHECK(object["lines"] == 3);
    CHECK(object["types"] == 3);
    REQUIRE(object["rows"].size() == 1);
    CHECK(object["rows"][0]["rank"] == 1);
    CHECK(object["rows"][0]["line"] == 3);
    CHECK(object["omitted"] == 2);
    CHECK(object["truncated"] == false);
}

TEST_CASE("overview lists 10 types unless top_k says otherwise", "[mcp_tools]")
{
    static_assert(nesso::cli::DEFAULT_TOOL_OVERVIEW_TOP_K == 10);
    static_assert(nesso::DEFAULT_OVERVIEW_TOP_K == 20);
    Fixture fixture;
    std::string text;
    for (const char *word :
         {"alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu"})
    {
        text += word;
        text += " event\n";
    }
    const std::string log = fixture.dir.Write("app.log", text);
    const std::string files = R"("files":[)" + Quoted(log) + "]";

    const auto ten = fixture.Call("overview", "{" + files + "}");
    REQUIRE(ten.rows.size() == 1);
    const Json object = Json::parse(ten.rows[0]);
    CHECK(object["types"] == 12);
    CHECK(object["rows"].size() == 10);
    CHECK(object["omitted"] == 2);
    CHECK(object["truncated"] == false);
    // Rare lists the later of equal counts first.
    CHECK(object["rows"][0]["text"] == "mu event");

    const auto all = fixture.Call("overview", "{" + files + R"(,"top_k":12})");
    REQUIRE(all.rows.size() == 1);
    CHECK(Json::parse(all.rows[0])["omitted"] == 0);
}

TEST_CASE("overview keeps its one object within max_bytes", "[mcp_tools]")
{
    static_assert(nesso::cli::DEFAULT_OVERVIEW_MAX_BYTES == 8192);
    static_assert(nesso::cli::MIN_OVERVIEW_MAX_BYTES == 512);
    static_assert(nesso::cli::MAX_OVERVIEW_MAX_BYTES == 65536);
    Fixture fixture;
    std::string text;
    for (std::size_t index = 0; index < 12; ++index)
    {
        text += std::string(1, static_cast<char>('a' + index)) + " " + std::string(300, 'x') + "\n";
    }
    const std::string log = fixture.dir.Write("wide.log", text);
    const std::string files = R"("files":[)" + Quoted(log) + "]";

    const auto capped = fixture.Call("overview", "{" + files + R"(,"max_bytes":512})");
    CHECK_FALSE(capped.is_error);
    REQUIRE(capped.rows.size() == 1);
    CHECK(capped.rows[0].size() <= 512);
    const Json object = Json::parse(capped.rows[0]);
    CHECK(object["truncated"] == true);
    CHECK(object["types"] == 12);
    CHECK(object["omitted"].get<std::size_t>() == 12 - object["rows"].size());

    const auto roomy = fixture.Call("overview", "{" + files + R"(,"max_bytes":65536})");
    REQUIRE(roomy.rows.size() == 1);
    CHECK(Json::parse(roomy.rows[0])["truncated"] == false);
    CHECK(Json::parse(roomy.rows[0])["rows"].size() == 10);

    const auto by_default = fixture.Call("overview", "{" + files + "}");
    REQUIRE(by_default.rows.size() == 1);
    CHECK(by_default.rows == roomy.rows);
    CHECK(fixture.Call("overview", "{" + files + R"(,"max_bytes":512})").rows == capped.rows);

    for (const char *bad : {"511", "65537", "0", "-1", "1000.5", "\"4096\"", "null"})
    {
        const auto refused = fixture.Call("overview", "{" + files + R"(,"max_bytes":)" + bad + "}");
        CHECK(refused.is_error);
        CHECK(refused.rows == std::vector<std::string>{"max_bytes must be an integer from 512 to 65536"});
    }
}

TEST_CASE("overview of input with no kept line is a tool failure with a reason", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("blank.log", "\n\n");
    const auto outcome = fixture.Call("overview", R"({"files":[)" + Quoted(log) + "]}");
    CHECK(outcome.is_error);
    CHECK(outcome.rows.size() == 1);
    CHECK_FALSE(outcome.rows[0].empty());
}

TEST_CASE("bad overview arguments are error outcomes that name the problem", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "disk sda is healthy\n");
    const std::string files = R"("files":[)" + Quoted(log) + "]";

    const auto first_row = [&](const std::string &arguments) -> std::string
    {
        const auto outcome = fixture.Call("overview", arguments);
        CHECK(outcome.is_error);
        REQUIRE(outcome.rows.size() == 1);
        return outcome.rows[0];
    };
    CHECK(first_row("{}") == "files is required and must be a non-empty array of paths");
    CHECK(first_row(R"({"files":[]})") == "files is required and must be a non-empty array of paths");
    CHECK(first_row(R"({"files":"a.log"})") == "files is required and must be a non-empty array of paths");
    CHECK(first_row(R"({"files":[""]})") == "files must hold non-empty path strings");
    CHECK(first_row(R"({"files":[3]})") == "files must hold non-empty path strings");
    CHECK(first_row(R"({"files":["-"]})") == "files cannot be - : stdin carries the MCP messages");
    CHECK(first_row(R"({"files":["/no/such/nesso/file.log"]})") == "file does not exist: /no/such/nesso/file.log");
    CHECK(first_row("{" + files + R"(,"mode":"dense"})") == "unknown argument: mode");
    CHECK(first_row("{" + files + R"(,"top_k":0})") == "top_k must be an integer from 1 to 1000");
    CHECK(first_row("{" + files + R"(,"top_k":-1})") == "top_k must be an integer from 1 to 1000");
    CHECK(first_row("{" + files + R"(,"top_k":1.5})") == "top_k must be an integer from 1 to 1000");
    CHECK(first_row("{" + files + R"(,"top_k":"3"})") == "top_k must be an integer from 1 to 1000");
    CHECK(first_row("{" + files + R"(,"by":"old"})") == "by must be one of: rare, new");
    CHECK(first_row("{" + files + R"(,"by":"level"})") == "by must be one of: rare, new");
    CHECK(first_row("{" + files + R"(,"by":3})") == "by must be a non-empty string");
    CHECK(first_row("{" + files + R"(,"query":"disk"})") == "unknown argument: query");
    CHECK(first_row("{" + files + R"(,"json_field":""})") == "json_field must be a non-empty string");
}

TEST_CASE("grep returns the match rows and honors mode, top_k, and group", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log =
        fixture.dir.Write("app.log", "payment timeout on node 1\npayment timeout on node 2\ndisk sda is healthy\n");

    const auto outcome = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                                  R"(],"mode":"lexical","top_k":2,"format":"json"})");
    CHECK_FALSE(outcome.is_error);

    const auto expected = fixture.app.Grep(nesso::GrepRequest{
        .query = "payment timeout", .files = {log}, .top_k = 2, .json = true, .mode = nesso::SearchMode::Lexical});
    REQUIRE(expected);
    REQUIRE(outcome.rows.size() == 2);
    for (std::size_t index = 0; index < outcome.rows.size(); ++index)
    {
        CHECK(outcome.rows[index] ==
              nesso::cli::RenderMatchJson(expected->matches[index], index + 1, ValueDisplay::Masked));
    }
    const Json row = Json::parse(outcome.rows[0]);
    CHECK(row["schema_version"] == 2);
    CHECK(row["rank"] == 1);
    CHECK(row["mode"] == "lexical");

    const auto grouped = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                                  R"(],"mode":"lexical","group":true,"format":"json"})");
    CHECK_FALSE(grouped.is_error);
    REQUIRE_FALSE(grouped.rows.empty());
    CHECK(Json::parse(grouped.rows[0])["occurrences"] == 2);

    const auto text = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                               R"(],"mode":"lexical","top_k":2})");
    CHECK_FALSE(text.is_error);
    CHECK(text.rows == std::vector<std::string>{nesso::cli::RenderCompactRows(*expected, false, ValueDisplay::Masked)});
    CHECK(text.rows == std::vector<std::string>{
                           "== " + log + "\n1:0.91:payment timeout on node <*>\n2:0.91:payment timeout on node <*>"});
    for (std::size_t index = 0; index < expected->matches.size(); ++index)
    {
        const std::string score = nesso::cli::FormatRowScore(Json::parse(outcome.rows[index])["score"].get<float>());
        CHECK(text.rows[0].contains("\n" + std::to_string(expected->matches[index].line) + ":" + score + ":"));
    }
    CHECK(fixture
              .Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                R"(],"mode":"lexical","top_k":2,"format":"text"})")
              .rows == text.rows);

    const auto grouped_text = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                                       R"(],"mode":"lexical","group":true})");
    REQUIRE(grouped_text.rows.size() == 1);
    CHECK(grouped_text.rows[0].starts_with("== " + log + "\n1:0.91:payment timeout on node <*> x2"));
}

TEST_CASE("repeated grep calls in one session give the same rows as the first", "[mcp_tools][session]")
{
    TempDir dir;
    const std::string log =
        dir.Write("app.log", "payment timeout on node 1\npayment timeout on node 2\ndisk sda is healthy\n");
    nesso::Nesso app{nesso::Config{}, std::make_unique<FlatEmbedder>()};
    // The file was written a moment ago, so the racy margin is off for the state to be kept.
    nesso::cli::NessoToolHost host{
        app, true,
        nesso::cli::GrepSessionOptions{.max_bytes = nesso::cli::DEFAULT_SESSION_MEMORY_BYTES, .racy_margin = {}}};
    nesso::cli::NessoToolHost cold{app, true, nesso::cli::GrepSessionOptions{.max_bytes = 0, .racy_margin = {}}};
    for (const std::string format : {"text", "json"})
    {
        for (const std::string mode : {"auto", "hybrid", "dense", "lexical"})
        {
            const Json arguments = {{"query", "payment timeout"}, {"files", {log}}, {"mode", mode}, {"format", format}};
            const auto first = host.Call("grep", arguments);
            CHECK_FALSE(first.is_error);
            for (int call = 0; call < 2; ++call)
            {
                const auto again = host.Call("grep", arguments);
                CHECK(again.rows == first.rows);
                CHECK(again.is_error == first.is_error);
            }
            CHECK(cold.Call("grep", arguments).rows == first.rows);
        }
    }
    CHECK(host.Session().KeptStates() == 1);
    CHECK(cold.Session().KeptStates() == 0);
    // The tool list does not change with the session.
    CHECK(ToolsListLine(host) == TOOLS_LIST_LINE);
}

TEST_CASE("grep text rows name each source when it changes", "[mcp_tools]")
{
    Fixture fixture;
    const std::string first = fixture.dir.Write("a.log", "payment timeout on node 1\ndisk sda is healthy\n");
    const std::string second = fixture.dir.Write("b.log", "payment timeout waiting for the bank\n");
    std::string arguments = R"({"query":"payment timeout","files":[)";
    arguments += Quoted(first);
    arguments += ',';
    arguments += Quoted(second);
    arguments += R"(],"mode":"lexical","top_k":2})";
    const auto outcome = fixture.Call("grep", arguments);
    CHECK_FALSE(outcome.is_error);
    REQUIRE(outcome.rows.size() == 1);
    std::string expected = "== ";
    expected += first;
    expected += "\n1:0.94:payment timeout on node <*>\n== ";
    expected += second;
    expected += "\n1:0.86:payment timeout waiting for the bank";
    CHECK(outcome.rows[0] == expected);
}

TEST_CASE("grep text rows print the json_field the call selects", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log =
        fixture.dir.Write("rows.jsonl", "{\"msg\":\"payment timeout\",\"message\":\"other\"}\n{\"msg\":\"disk ok\"}\n");
    const auto outcome = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                                  R"(],"mode":"lexical","top_k":1,"json_field":"msg"})");
    CHECK_FALSE(outcome.is_error);
    CHECK(outcome.rows == std::vector<std::string>{"== " + log + "\n1:1.25:payment timeout"});
}

TEST_CASE("format chooses text or json rows and nothing else", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\n");
    const std::string corpus = fixture.dir.Path("corpus.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));
    const std::vector<std::pair<std::string, std::string>> calls{
        {"grep", R"("query":"payment","mode":"lexical","files":[)" + Quoted(log) + "]"},
        {"search", R"("query":"payment","mode":"lexical","index":)" + Quoted(corpus)}};
    for (const std::pair<std::string, std::string> &call : calls)
    {
        for (const std::pair<std::string, std::string> &bad :
             {std::pair<std::string, std::string>{R"("xml")", "format must be one of: text, json"},
              {R"("")", "format must be a non-empty string"},
              {"1", "format must be a non-empty string"},
              {R"("TEXT")", "format must be one of: text, json"}})
        {
            const auto outcome = fixture.Call(call.first, "{" + call.second + R"(,"format":)" + bad.first + "}");
            CHECK(outcome.is_error);
            CHECK(outcome.rows == std::vector<std::string>{bad.second});
        }
    }
    const auto overview = fixture.Call("overview", R"({"files":[)" + Quoted(log) + R"(],"format":"json"})");
    CHECK(overview.is_error);
    CHECK(overview.rows == std::vector<std::string>{"unknown argument: format"});
}

TEST_CASE("a weak hybrid text block ends with the footer, and only then", "[mcp_tools][footer]")
{
    Fixture fixture;
    const std::string log =
        fixture.dir.Write("app.log", "disk sda is healthy\npayment timeout on node 1\npayment timeout on node 2\n");
    const std::string corpus = fixture.dir.Path("corpus.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));
    const std::string footer = "\nWeak matches: best score 0.14 is under 5.00; try other words or overview.";
    const std::vector<std::pair<std::string, std::string>> calls{
        {"grep", R"("query":"payment timeout","top_k":2,"files":[)" + Quoted(log) + "]"},
        {"search", R"("query":"payment timeout","top_k":2,"index":)" + Quoted(corpus)}};
    for (const std::pair<std::string, std::string> &call : calls)
    {
        // Every line embeds the same, so hybrid scores stay far under 5.00.
        const auto json = fixture.Call(call.first, "{" + call.second + R"(,"format":"json"})");
        REQUIRE(json.rows.size() == 2);
        CHECK(Json::parse(json.rows[0])["mode"] == "hybrid");
        CHECK(nesso::cli::FormatRowScore(Json::parse(json.rows[0])["score"].get<float>()) == "0.14");
        for (const std::string &rows : json.rows)
        {
            CHECK_FALSE(rows.contains("Weak matches"));
        }

        const auto automatic = fixture.Call(call.first, "{" + call.second + "}");
        REQUIRE(automatic.rows.size() == 1);
        std::string expected = "== ";
        expected += log;
        expected += "\n2:0.14:payment timeout on node <*>\n3:0.14:payment timeout on node <*>";
        expected += footer;
        CHECK(automatic.rows[0] == expected);
        CHECK(fixture.Call(call.first, "{" + call.second + R"(,"mode":"hybrid"})").rows == automatic.rows);
        const auto grouped = fixture.Call(call.first, "{" + call.second + R"(,"group":true})");
        REQUIRE(grouped.rows.size() == 1);
        CHECK(grouped.rows[0].contains("\n2:0.14:payment timeout on node <*> x2\n"));
        CHECK(grouped.rows[0].ends_with(footer));

        for (const char *mode : {"dense", "lexical"})
        {
            const auto other = fixture.Call(call.first, "{" + call.second + R"(,"mode":")" + mode + R"("})");
            REQUIRE(other.rows.size() == 1);
            CHECK_FALSE(other.rows[0].contains("Weak matches"));
        }
    }
}

TEST_CASE("No matches. and json rows never carry the footer", "[mcp_tools][footer]")
{
    nesso::TextResults weak;
    weak.matches.push_back(nesso::TextMatch{.source = "a.log",
                                            .line = 1,
                                            .score = 1.0F,
                                            .text = "x",
                                            .mode = "hybrid",
                                            .dense = std::nullopt,
                                            .lexical = std::nullopt});
    const auto json =
        nesso::cli::detail::OutcomeFromResults(weak, nesso::cli::ResultFormat::Json, false, ValueDisplay::Shown);
    CHECK(json.rows == std::vector<std::string>{nesso::cli::RenderMatchJson(weak.matches[0], 1, ValueDisplay::Shown)});
    const auto text =
        nesso::cli::detail::OutcomeFromResults(weak, nesso::cli::ResultFormat::Text, false, ValueDisplay::Shown);
    CHECK(text.rows ==
          std::vector<std::string>{
              "== a.log\n1:1.00:x\nWeak matches: best score 1.00 is under 5.00; try other words or overview."});
    for (const auto format : {nesso::cli::ResultFormat::Text, nesso::cli::ResultFormat::Json})
    {
        CHECK(nesso::cli::detail::OutcomeFromResults(nesso::TextResults{}, format, false, ValueDisplay::Shown).rows ==
              std::vector<std::string>{"No matches."});
    }
}

TEST_CASE("results with no match are No matches. in both formats", "[mcp_tools]")
{
    for (const auto format : {nesso::cli::ResultFormat::Text, nesso::cli::ResultFormat::Json})
    {
        const auto empty =
            nesso::cli::detail::OutcomeFromResults(nesso::TextResults{}, format, true, ValueDisplay::Masked);
        CHECK_FALSE(empty.is_error);
        CHECK(empty.rows == std::vector<std::string>{"No matches."});
    }
}

TEST_CASE("every text row is the json row's text on one line", "[mcp_tools][privacy]")
{
    nesso::TextResults results;
    results.matches.push_back(nesso::TextMatch{.source = "a.log",
                                               .line = 1,
                                               .score = 1.0F,
                                               .text = "login alice@example.org\tfrom 10.0.0.7 \x1B[2J on dn228",
                                               .array_element = false,
                                               .occurrences = 3,
                                               .mode = "lexical",
                                               .dense = std::nullopt,
                                               .lexical = 1.0F,
                                               .trace_id = "4bf92f3577b34da6a3ce929d0e0e4736",
                                               .span_id = "00f067aa0ba902b7"});
    results.matches.push_back(nesso::TextMatch{.source = "b.log",
                                               .line = 7,
                                               .score = 0.5F,
                                               .text = "bad \xFF byte\xC2\x85 for bob@example.org",
                                               .array_element = true,
                                               .occurrences = 1,
                                               .mode = "lexical",
                                               .dense = std::nullopt,
                                               .lexical = 0.5F});
    for (const ValueDisplay values : {ValueDisplay::Masked, ValueDisplay::Shown})
    {
        const auto json = nesso::cli::detail::OutcomeFromResults(results, nesso::cli::ResultFormat::Json, true, values);
        const auto text = nesso::cli::detail::OutcomeFromResults(results, nesso::cli::ResultFormat::Text, true, values);
        REQUIRE(json.rows.size() == 2);
        REQUIRE(text.rows.size() == 1);
        const std::vector<std::string> rows = TextRows(text.rows[0]);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0] == nesso::cli::OneLine(Json::parse(json.rows[0])["text"].get<std::string>()) + " x3");
        CHECK(rows[1] == nesso::cli::OneLine(Json::parse(json.rows[1])["text"].get<std::string>()));
        CHECK(text.rows[0].contains("\n1:1.00:"));
        CHECK(text.rows[0].contains("\n7:0.50:"));
        for (std::size_t index = 0; index < json.rows.size(); ++index)
        {
            CHECK(json.rows[index] == nesso::cli::RenderMatchJson(results.matches[index], index + 1, values));
        }
        CHECK_FALSE(text.rows[0].contains("4bf92f3577b34da6a3ce929d0e0e4736"));
        CHECK_FALSE(text.rows[0].contains("00f067aa0ba902b7"));
    }
}

TEST_CASE("text rows hide the values of the privacy log unless privacy is false", "[mcp_tools][privacy]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", PRIVACY_LOG);
    const std::string corpus = fixture.dir.Path("corpus.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));
    const std::vector<std::pair<std::string, std::string>> calls{
        {"grep", R"("query":"accepted login","mode":"lexical","top_k":3,"files":[)" + Quoted(log) + "]"},
        {"search", R"("query":"accepted login","mode":"lexical","top_k":3,"index":)" + Quoted(corpus)}};
    for (const std::pair<std::string, std::string> &call : calls)
    {
        const auto masked = fixture.Call(call.first, "{" + call.second + "}");
        CHECK_FALSE(masked.is_error);
        REQUIRE(masked.rows.size() == 1);
        CHECK(masked.rows[0].contains("accepted login for <*> from <*> session <*>"));
        const auto shown = fixture.Call(call.first, "{" + call.second + R"(,"privacy":false})");
        REQUIRE(shown.rows.size() == 1);
        for (const std::string_view secret : PRIVACY_SECRETS)
        {
            CHECK_FALSE(masked.rows[0].contains(secret));
            CHECK(shown.rows[0].contains(secret));
        }
    }
}

TEST_CASE("bad grep arguments are error outcomes that name the problem", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\n");
    const std::string base = R"("query":"payment","files":[)" + Quoted(log) + "]";

    const auto first_row = [&](const std::string &arguments) -> std::string
    {
        const auto outcome = fixture.Call("grep", arguments);
        CHECK(outcome.is_error);
        REQUIRE(outcome.rows.size() == 1);
        return outcome.rows[0];
    };
    CHECK(first_row(R"({"files":[)" + Quoted(log) + "]}") == "query is required and must be a string");
    CHECK(first_row(R"({"query":7,"files":[)" + Quoted(log) + "]}") == "query is required and must be a string");
    CHECK(first_row("{" + base + R"(,"mode":"fuzzy"})") == "mode must be one of: auto, hybrid, dense, lexical");
    CHECK(first_row("{" + base + R"(,"group":"yes"})") == "group must be true or false");
    CHECK(first_row("{" + base + R"(,"index":"x"})") == "unknown argument: index");
    CHECK(first_row("{" + base + R"(,"json_field":false})") == "json_field must be a non-empty string");
    CHECK(first_row(R"({"query":"q","files":["-"]})") == "files cannot be - : stdin carries the MCP messages");
}

TEST_CASE("grep of input with no kept line is a tool failure with a reason", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("blank.log", "\n");
    const auto outcome = fixture.Call("grep", R"({"query":"anything","files":[)" + Quoted(log) + "]}");
    CHECK(outcome.is_error);
    CHECK(outcome.rows.size() == 1);
    CHECK_FALSE(outcome.rows[0].empty());
}

TEST_CASE("search ranks a corpus that nesso index wrote", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\ndisk sda is healthy\n");
    const std::string corpus = fixture.dir.Path("corpus.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));

    const auto outcome = fixture.Call("search", R"({"query":"payment timeout","index":)" + Quoted(corpus) +
                                                    R"(,"mode":"lexical","top_k":1,"format":"json"})");
    CHECK_FALSE(outcome.is_error);

    const auto expected = fixture.app.Search(nesso::SearchRequest{
        .query = "payment timeout", .index = corpus, .top_k = 1, .json = true, .mode = nesso::SearchMode::Lexical});
    REQUIRE(expected);
    REQUIRE(outcome.rows.size() == 1);
    CHECK(outcome.rows[0] == nesso::cli::RenderMatchJson(expected->matches[0], 1, ValueDisplay::Masked));
    CHECK(Json::parse(outcome.rows[0])["text"] == "payment timeout on node <*>");

    const auto text = fixture.Call("search", R"({"query":"payment timeout","index":)" + Quoted(corpus) +
                                                 R"(,"mode":"lexical","top_k":1})");
    CHECK_FALSE(text.is_error);
    CHECK(text.rows == std::vector<std::string>{nesso::cli::RenderCompactRows(*expected, false, ValueDisplay::Masked)});
    CHECK(text.rows == std::vector<std::string>{"== " + log + "\n1:1.32:payment timeout on node <*>"});
    // The row prints the score of the same row in json, at two decimals.
    CHECK(
        text.rows[0].ends_with("\n1:" + nesso::cli::FormatRowScore(Json::parse(outcome.rows[0])["score"].get<float>()) +
                               ":payment timeout on node <*>"));
}

TEST_CASE("search names a missing source and never prints another line's values", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write(
        "gone.log", "login from 10.0.0.1 port 22\nlogin from 10.0.0.2 port 23\nlogin from 10.0.0.3 port 24\n");
    const std::string corpus = fixture.dir.Path("gone.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));
    REQUIRE(std::filesystem::remove(log));
    const std::string warning = "Warning: source '" + log + "' is missing.";

    const auto text = fixture.Call("search", R"({"query":"login","index":)" + Quoted(corpus) +
                                                 R"(,"mode":"lexical","top_k":3,"privacy":false})");
    CHECK_FALSE(text.is_error);
    REQUIRE(text.rows.size() == 1);
    REQUIRE(text.rows[0].ends_with("\n" + warning));
    // The corpus holds line 1's text. Lines 2 and 3 can only show the same template, so they are one row.
    const std::string rows = text.rows[0].substr(0, text.rows[0].size() - warning.size() - 1);
    CHECK(TextRows(rows) ==
          std::vector<std::string>{"login from 10.0.0.1 port 22", "login from <*> port <*> x2 also 3"});

    const auto json = fixture.Call("search", R"({"query":"login","index":)" + Quoted(corpus) +
                                                 R"(,"mode":"lexical","top_k":3,"privacy":false,"format":"json"})");
    CHECK_FALSE(json.is_error);
    REQUIRE(json.rows.size() == 3);
    CHECK(json.rows.back() == warning);
    CHECK(Json::parse(json.rows[0])["text"] == "login from 10.0.0.1 port 22");
    const Json templated = Json::parse(json.rows[1]);
    CHECK(templated["text"] == "login from <*> port <*>");
    CHECK(templated["repeats"] == 2);
    CHECK(templated["also_lines"] == Json::parse("[3]"));
}

TEST_CASE("a source search could not read again ends the result in both formats", "[mcp_tools]")
{
    nesso::Error none;
    none.kind = nesso::ErrorKind::NoMatches;
    none.stale_sources.push_back({.path = "a.log", .missing = false, .unreadable = true});
    none.stale_sources.push_back({.path = "b.log"});
    CHECK(nesso::cli::detail::OutcomeFromError(none).rows ==
          std::vector<std::string>{"No matches.\nWarning: source 'a.log' could not be read.\n"
                                   "Warning: source 'b.log' changed since indexing."});

    nesso::TextResults empty;
    empty.stale_sources.push_back({.path = "b.log"});
    CHECK(nesso::cli::detail::OutcomeFromResults(empty, nesso::cli::ResultFormat::Json, false, ValueDisplay::Shown)
              .rows == std::vector<std::string>{"No matches.\nWarning: source 'b.log' changed since indexing."});

    nesso::TextResults stale;
    stale.matches.push_back(nesso::TextMatch{.source = "c.log",
                                             .line = 2,
                                             .score = 7.0F,
                                             .text = "x",
                                             .mode = "lexical",
                                             .dense = std::nullopt,
                                             .lexical = 7.0F});
    stale.stale_sources.push_back({.path = "c\nlog", .missing = true});
    CHECK(nesso::cli::detail::OutcomeFromResults(stale, nesso::cli::ResultFormat::Text, false, ValueDisplay::Shown)
              .rows == std::vector<std::string>{"== c.log\n2:7.00:x\nWarning: source 'c log' is missing."});
    const auto json =
        nesso::cli::detail::OutcomeFromResults(stale, nesso::cli::ResultFormat::Json, false, ValueDisplay::Shown);
    CHECK(json.rows == std::vector<std::string>{nesso::cli::RenderMatchJson(stale.matches[0], 1, ValueDisplay::Shown),
                                                "Warning: source 'c log' is missing."});
}

TEST_CASE("search needs an existing corpus and valid arguments", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\n");

    const auto first_row = [&](const std::string &arguments) -> std::string
    {
        const auto outcome = fixture.Call("search", arguments);
        CHECK(outcome.is_error);
        REQUIRE(outcome.rows.size() == 1);
        return outcome.rows[0];
    };
    CHECK(first_row(R"({"query":"q"})") == "index is required and must be a string");
    CHECK(first_row(R"({"index":"c.nesso"})") == "query is required and must be a string");
    CHECK(first_row(R"({"query":"q","index":"/no/such/corpus.nesso"})") ==
          "index does not exist: /no/such/corpus.nesso");
    CHECK(first_row(R"({"query":"q","index":"c.nesso","files":["a"]})") == "unknown argument: files");

    // A file that is not a corpus fails inside nesso, as a tool failure.
    const auto corrupt = fixture.Call("search", R"({"query":"q","index":)" + Quoted(log) + "}");
    CHECK(corrupt.is_error);
    CHECK_FALSE(corrupt.rows.empty());
}

TEST_CASE("dropped arguments are unknown on every tool", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda\n");
    const std::string corpus = fixture.dir.Path("corpus.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));
    const std::vector<std::pair<std::string, std::string>> calls{
        {"overview", R"("files":[)" + Quoted(log) + "]"},
        {"grep", R"("query":"disk","mode":"lexical","files":[)" + Quoted(log) + "]"},
        {"search", R"("query":"disk","mode":"lexical","index":)" + Quoted(corpus)}};
    const std::vector<std::pair<std::string, std::string>> dropped{{"reveal_values", "true"}, {"host", R"("node1")"}};
    for (const std::pair<std::string, std::string> &call : calls)
    {
        for (const std::pair<std::string, std::string> &argument : dropped)
        {
            const auto outcome =
                fixture.Call(call.first, "{" + call.second + ",\"" + argument.first + "\":" + argument.second + "}");
            CHECK(outcome.is_error);
            CHECK(outcome.rows == std::vector<std::string>{"unknown argument: " + argument.first});
            CHECK_FALSE(outcome.rows.front().contains("Filters kept"));
        }
    }
    for (const char *argument : {"trace", "level", "service"})
    {
        const auto outcome = fixture.Call("overview", R"({"files":[)" + Quoted(log) + "],\"" + argument + "\":\"x\"}");
        CHECK(outcome.is_error);
        CHECK(outcome.rows == std::vector<std::string>{std::string{"unknown argument: "} + argument});
    }
    CHECK(fixture.Call("grep", R"({"query":"disk","files":[)" + Quoted(log) + R"(],"trace":1})").rows ==
          std::vector<std::string>{"trace must be a non-empty string"});
    CHECK(fixture.Call("search", R"({"query":"disk","index":)" + Quoted(corpus) + R"(,"level":["error"]})").rows ==
          std::vector<std::string>{"level must be a non-empty string"});
}

static auto ErrorOf(nesso::ErrorKind kind, nesso::ErrorCause cause = nesso::ErrorCause::None) -> nesso::Error
{
    nesso::Error error;
    error.kind = kind;
    error.cause = cause;
    return error;
}

TEST_CASE("no match is a result with its reason, and no kept line is a failure", "[mcp_tools]")
{
    const auto no_matches = nesso::cli::detail::OutcomeFromError(ErrorOf(nesso::ErrorKind::NoMatches));
    CHECK_FALSE(no_matches.is_error);
    CHECK(no_matches.rows == std::vector<std::string>{"No matches."});

    const auto no_input =
        nesso::cli::detail::OutcomeFromError(ErrorOf(nesso::ErrorKind::EmptyInput, nesso::ErrorCause::EmptyFile));
    CHECK(no_input.is_error);
    CHECK(no_input.rows.size() == 1);
    CHECK_FALSE(no_input.rows[0].empty());

    nesso::Error missing_field = ErrorOf(nesso::ErrorKind::EmptyInput, nesso::ErrorCause::NothingIndexable);
    missing_field.path = "rows.jsonl";
    missing_field.missing_field_lines = 4;
    const auto hinted = nesso::cli::detail::OutcomeFromError(missing_field);
    CHECK(hinted.is_error);
    CHECK(hinted.rows == std::vector<std::string>{"nothing to search in 'rows.jsonl': no indexable lines; 4 lines "
                                                  "have no \"message\" field (set json_field)"});

    const auto bare_input = nesso::cli::detail::OutcomeFromError(ErrorOf(nesso::ErrorKind::EmptyInput));
    CHECK(bare_input.is_error);
    CHECK(bare_input.rows.size() == 1);
    CHECK_FALSE(bare_input.rows[0].empty());

    const auto corrupt =
        nesso::cli::detail::OutcomeFromError(ErrorOf(nesso::ErrorKind::CorpusLoad, nesso::ErrorCause::CorruptFile));
    CHECK(corrupt.is_error);
    CHECK(corrupt.rows.size() == 1);

    const auto bare = nesso::cli::detail::OutcomeFromError(ErrorOf(nesso::ErrorKind::Search));
    CHECK(bare.is_error);
    CHECK(bare.rows.size() == 1);
}

TEST_CASE("a no-match result is No matches. with no filter summary", "[mcp_tools]")
{
    nesso::Error filtered = ErrorOf(nesso::ErrorKind::NoMatches);
    filtered.filter = nesso::FilterCounts{.active = true, .total = 3, .kept = 0, .unverified = 0};
    const auto outcome = nesso::cli::detail::OutcomeFromError(filtered);
    CHECK_FALSE(outcome.is_error);
    CHECK(outcome.rows == std::vector<std::string>{"No matches."});
}

TEST_CASE("results with no match give one reason block and no error", "[mcp_tools]")
{
    nesso::TextResults none;
    const auto empty =
        nesso::cli::detail::OutcomeFromResults(none, nesso::cli::ResultFormat::Json, false, ValueDisplay::Shown);
    CHECK_FALSE(empty.is_error);
    CHECK(empty.rows == std::vector<std::string>{"No matches."});

    nesso::TextResults ranked;
    nesso::TextMatch match;
    match.source = "app.log";
    match.line = 1;
    match.score = 0.5F;
    match.text = "x";
    ranked.matches.push_back(match);
    const auto rows =
        nesso::cli::detail::OutcomeFromResults(ranked, nesso::cli::ResultFormat::Json, false, ValueDisplay::Shown);
    CHECK_FALSE(rows.is_error);
    CHECK(rows.rows == std::vector<std::string>{nesso::cli::RenderMatchJson(ranked.matches[0], 1)});
    const auto text =
        nesso::cli::detail::OutcomeFromResults(ranked, nesso::cli::ResultFormat::Text, false, ValueDisplay::Shown);
    CHECK(text.rows == std::vector<std::string>{"== app.log\n1:0.50:x"});
}

TEST_CASE("a deeply nested argument is an argument error, not a crash", "[mcp_tools]")
{
    constexpr std::size_t depth = 100'000;
    Fixture fixture;
    const auto outcome =
        fixture.host.Call("grep", Json::parse(R"({"query":)" + std::string(depth, '[') + std::string(depth, ']') +
                                              R"(,"files":["x"],"top_k":1})"));
    CHECK(outcome.is_error);
    REQUIRE(outcome.rows.size() == 1);
    CHECK(outcome.rows[0] == "query is required and must be a string");
}

TEST_CASE("top_k over the cap is an error result that names the range", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\ndisk sda is healthy\n");
    const std::string files = R"("files":[)" + Quoted(log) + "]";
    static_assert(nesso::cli::MAX_TOOL_TOP_K == 1000);

    const auto at_cap = fixture.Call("overview", "{" + files + R"(,"top_k":1000})");
    CHECK_FALSE(at_cap.is_error);
    const auto grep_at_cap =
        fixture.Call("grep", R"({"query":"payment","mode":"lexical",)" + files + R"(,"top_k":1000})");
    CHECK_FALSE(grep_at_cap.is_error);

    for (const std::string_view tool : {"overview", "grep"})
    {
        std::string arguments = "{";
        arguments += tool == "grep" ? R"("query":"payment",)" : "";
        arguments += files;
        arguments += R"(,"top_k":1001})";
        const auto over = fixture.Call(tool, arguments);
        CHECK(over.is_error);
        CHECK(over.rows == std::vector<std::string>{"top_k must be an integer from 1 to 1000"});
    }
    const auto search = fixture.Call("search", R"({"query":"x","index":"corpus.nesso","top_k":1001})");
    CHECK(search.is_error);
    CHECK(search.rows == std::vector<std::string>{"top_k must be an integer from 1 to 1000"});
    const auto huge = fixture.Call("overview", "{" + files + R"(,"top_k":18446744073709551615})");
    CHECK(huge.is_error);
}
TEST_CASE("privacy is on by default and each call can turn it off", "[mcp_tools][privacy]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "login alice@example.org from 10.0.0.7 on dn228\n"
                                                         "login bob@example.org from 10.0.0.8 on dn229\n");
    const std::string files = R"("files":[)" + Quoted(log) + "]";

    const auto masked = fixture.Call("overview", "{" + files + "}");
    CHECK_FALSE(masked.is_error);
    REQUIRE(masked.rows.size() == 1);
    const Json masked_object = Json::parse(masked.rows[0]);
    REQUIRE(masked_object["rows"].size() == 2);
    for (const Json &row : masked_object["rows"])
    {
        CHECK(row["text"] == "login <*> from <*> on <*>");
        CHECK_FALSE(row.contains("key"));
    }
    CHECK_FALSE(masked.rows[0].contains("10.0.0.7"));
    CHECK_FALSE(masked.rows[0].contains("alice"));
    CHECK_FALSE(masked.rows[0].contains("dn228"));

    const auto expected =
        nesso::Overview(nesso::OverviewRequest{.files = {log}, .top_k = nesso::cli::DEFAULT_TOOL_OVERVIEW_TOP_K});
    REQUIRE(expected);
    REQUIRE(expected->rows.size() == 2);
    CHECK(masked.rows[0] == nesso::cli::RenderOverviewJson(*expected, nesso::EventOrder::Rare, ValueDisplay::Masked,
                                                           nesso::cli::DEFAULT_OVERVIEW_MAX_BYTES));
    const auto shown = fixture.Call("overview", "{" + files + R"(,"privacy":false})");
    CHECK_FALSE(shown.is_error);
    REQUIRE(shown.rows.size() == 1);
    CHECK(shown.rows[0] == nesso::cli::RenderOverviewJson(*expected, nesso::EventOrder::Rare, ValueDisplay::Shown,
                                                          nesso::cli::DEFAULT_OVERVIEW_MAX_BYTES));
    CHECK(shown.rows[0].contains("login alice@example.org from 10.0.0.7 on dn228"));

    const auto grep = fixture.Call("grep", R"({"query":"login",)" + files + R"(,"mode":"lexical","format":"json"})");
    CHECK_FALSE(grep.is_error);
    REQUIRE_FALSE(grep.rows.empty());
    CHECK(Json::parse(grep.rows[0])["text"] == "login <*> from <*> on <*>");
    const auto grep_shown =
        fixture.Call("grep", R"({"query":"login",)" + files + R"(,"mode":"lexical","privacy":false,"format":"json"})");
    REQUIRE_FALSE(grep_shown.rows.empty());
    CHECK(Json::parse(grep_shown.rows[0])["text"] == "login alice@example.org from 10.0.0.7 on dn228");

    const auto grep_text = fixture.Call("grep", R"({"query":"login",)" + files + R"(,"mode":"lexical","top_k":1})");
    CHECK(grep_text.rows == std::vector<std::string>{"== " + log + "\n1:0.18:login <*> from <*> on <*>"});
    const auto grep_text_shown =
        fixture.Call("grep", R"({"query":"login",)" + files + R"(,"mode":"lexical","top_k":1,"privacy":false})");
    CHECK(grep_text_shown.rows ==
          std::vector<std::string>{"== " + log + "\n1:0.18:login alice@example.org from 10.0.0.7 on dn228"});
}

TEST_CASE("a host started with --no-privacy shows values unless a call asks for privacy", "[mcp_tools][privacy]")
{
    Fixture fixture{false};
    const std::string log = fixture.dir.Write("app.log", "disk 1 is full\n");
    const std::string files = R"("files":[)" + Quoted(log) + "]";
    const auto shown = fixture.Call("overview", "{" + files + "}");
    REQUIRE(shown.rows.size() == 1);
    CHECK(Json::parse(shown.rows[0])["rows"][0]["text"] == "disk 1 is full");
    const auto masked = fixture.Call("overview", "{" + files + R"(,"privacy":true})");
    REQUIRE(masked.rows.size() == 1);
    CHECK(Json::parse(masked.rows[0])["rows"][0]["text"] == "disk <*> is full");
    const auto refused = fixture.Call("overview", "{" + files + R"(,"reveal_values":true})");
    CHECK(refused.is_error);
    CHECK(refused.rows == std::vector<std::string>{"unknown argument: reveal_values"});
}

TEST_CASE("bad privacy arguments are error outcomes on every tool", "[mcp_tools][privacy]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\n");
    const std::string corpus = fixture.dir.Path("corpus.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));
    const std::vector<std::pair<std::string, std::string>> calls{
        {"overview", R"("files":[)" + Quoted(log) + "]"},
        {"grep", R"("query":"payment","files":[)" + Quoted(log) + "]"},
        {"search", R"("query":"payment","index":)" + Quoted(corpus)}};
    for (const std::pair<std::string, std::string> &call : calls)
    {
        const std::string &base = call.second;
        const auto first_row = [&fixture, &call](const std::string &arguments) -> std::string
        {
            const auto outcome = fixture.Call(call.first, arguments);
            CHECK(outcome.is_error);
            REQUIRE(outcome.rows.size() == 1);
            return outcome.rows[0];
        };
        CHECK(first_row("{" + base + R"(,"privacy":false,"reveal_values":true})") == "unknown argument: reveal_values");
        CHECK(first_row("{" + base + R"(,"privacy":"no"})") == "privacy must be true or false");
        CHECK(first_row("{" + base + R"(,"reveal_values":1})") == "unknown argument: reveal_values");
        CHECK(first_row("{" + base + R"(,"reveal":true})") == "unknown argument: reveal");
    }
}

TEST_CASE("masked results leave out ids and mask the text", "[mcp_tools][privacy]")
{
    nesso::TextResults ranked;
    ranked.matches.push_back(nesso::TextMatch{.source = "a.log",
                                              .line = 1,
                                              .score = 1.0F,
                                              .text = "user 42 at 10.0.0.1",
                                              .array_element = false,
                                              .occurrences = 1,
                                              .mode = "dense",
                                              .dense = std::nullopt,
                                              .lexical = std::nullopt,
                                              .trace_id = "4bf92f3577b34da6a3ce929d0e0e4736",
                                              .span_id = "00f067aa0ba902b7"});
    const auto rows =
        nesso::cli::detail::OutcomeFromResults(ranked, nesso::cli::ResultFormat::Json, false, ValueDisplay::Masked);
    REQUIRE(rows.rows.size() == 1);
    const Json row = Json::parse(rows.rows[0]);
    CHECK(row["text"] == "user <*> at <*>");
    CHECK_FALSE(row.contains("trace_id"));
    CHECK_FALSE(row.contains("span_id"));
    const auto text =
        nesso::cli::detail::OutcomeFromResults(ranked, nesso::cli::ResultFormat::Text, false, ValueDisplay::Masked);
    CHECK(text.rows == std::vector<std::string>{"== a.log\n1:1.00:user <*> at <*>"});
}

// Flat JSON lines: the message is `body` and the trace id is a sibling field.
constexpr std::string_view FLAT_OTLP =
    "{\"body\":\"payment timeout waiting for the bank\",\"trace_id\":\"4bf92f3577b34da6a3ce929d0e0e4736\","
    "\"span_id\":\"00f067aa0ba902b7\",\"severity\":\"ERROR\",\"service\":\"checkout\"}\n"
    "{\"body\":\"payment timeout waiting for the bank\",\"trace_id\":\"4bf92f3577b34da6a3ce929d0e0e4736\","
    "\"severity\":\"ERROR\",\"service\":\"checkout\"}\n"
    "{\"body\":\"payment timeout waiting for the bank\",\"trace_id\":\"4bf92f3577b34da6a3ce929d0e0e4736\","
    "\"severity\":\"ERROR\",\"service\":\"checkout\"}\n"
    "{\"body\":\"payment retry scheduled\",\"trace_id\":\"4bf92f3577b34da6a3ce929d0e0e4736\","
    "\"severity\":\"WARN\",\"service\":\"checkout\"}\n"
    "{\"body\":\"inventory reserved\",\"traceId\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
    "\"severity\":\"INFO\",\"service\":\"inventory\"}\n"
    "{\"body\":\"nested charge failed\",\"attributes\":[{\"key\":\"trace_id\",\"value\":{\"stringValue\":"
    "\"cccccccccccccccccccccccccccccccc\"}}],\"severity\":\"ERROR\",\"service\":\"payments\"}\n";

TEST_CASE("search collapses identical text so top_k counts distinct messages", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("otel.jsonl", FLAT_OTLP);
    const std::string corpus = fixture.dir.Path("otel.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus, .json_field = "body"}));

    const auto collapsed = fixture.Call(
        "search", R"({"query":"payment","mode":"lexical","top_k":2,"privacy":false,"index":)" + Quoted(corpus) + "}");
    CHECK_FALSE(collapsed.is_error);
    REQUIRE(collapsed.rows.size() == 1);
    CHECK(collapsed.rows[0].contains("payment timeout waiting for the bank x3 also "));
    CHECK(collapsed.rows[0].contains("payment retry scheduled"));
    CHECK_FALSE(collapsed.rows[0].contains("inventory"));
    CHECK_FALSE(collapsed.rows[0].contains("nested"));

    const auto json = fixture.Call(
        "search", R"({"query":"payment","mode":"lexical","top_k":2,"privacy":false,"format":"json","index":)" +
                      Quoted(corpus) + "}");
    REQUIRE(json.rows.size() == 2);
    const Json timeout = Json::parse(json.rows[0])["text"] == "payment timeout waiting for the bank"
                             ? Json::parse(json.rows[0])
                             : Json::parse(json.rows[1]);
    const Json other = Json::parse(json.rows[0])["text"] == "payment timeout waiting for the bank"
                           ? Json::parse(json.rows[1])
                           : Json::parse(json.rows[0]);
    CHECK(timeout["text"] == "payment timeout waiting for the bank");
    CHECK(timeout["repeats"] == 3);
    CHECK(timeout["also_lines"].size() == 2);
    CHECK(other["text"] == "payment retry scheduled");
    CHECK_FALSE(other.contains("repeats"));

    const auto grouped = fixture.Call(
        "search", R"({"query":"payment","mode":"lexical","top_k":2,"privacy":false,"group":true,"index":)" +
                      Quoted(corpus) + "}");
    CHECK_FALSE(grouped.is_error);
    CHECK(grouped.rows[0].contains(" x3"));
    CHECK_FALSE(grouped.rows[0].contains(" also "));
}

TEST_CASE("search and grep filter by trace, service, and level on flat JSON", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("otel.jsonl", FLAT_OTLP);
    const std::string corpus = fixture.dir.Path("otel.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus, .json_field = "body"}));

    const auto by_trace = fixture.Call(
        "search",
        R"({"query":"severity","mode":"lexical","top_k":5,"privacy":false,"trace":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","index":)" +
            Quoted(corpus) + "}");
    CHECK_FALSE(by_trace.is_error);
    REQUIRE(by_trace.rows.size() == 1);
    CHECK(by_trace.rows[0].contains("inventory reserved"));
    CHECK_FALSE(by_trace.rows[0].contains("payment"));
    CHECK_FALSE(by_trace.rows[0].contains("nested"));

    const auto inventory = fixture.Call(
        "search", R"({"query":"reserved","mode":"lexical","privacy":false,"service":"inventory","index":)" +
                      Quoted(corpus) + "}");
    CHECK_FALSE(inventory.is_error);
    CHECK(inventory.rows[0].contains("inventory reserved"));
    CHECK_FALSE(inventory.rows[0].contains("payment"));

    const auto errors = fixture.Call(
        "grep", R"({"query":"payment","files":[)" + Quoted(log) +
                    R"(],"mode":"lexical","json_field":"body","privacy":false,"level":"error","top_k":5})");
    CHECK_FALSE(errors.is_error);
    CHECK(errors.rows[0].contains("payment timeout"));
    CHECK_FALSE(errors.rows[0].contains("payment retry"));
    CHECK_FALSE(errors.rows[0].contains("inventory"));

    const auto followed = fixture.app.Search(nesso::SearchRequest{
        .query = "payment timeout", .index = corpus, .top_k = 1, .mode = nesso::SearchMode::Lexical, .trace = 1});
    REQUIRE(followed);
    REQUIRE(followed->trace);
    REQUIRE(followed->trace->traces.size() == 1);
    CHECK(followed->trace->traces[0].trace_id == "4bf92f3577b34da6a3ce929d0e0e4736");
    CHECK(followed->trace->unfollowed.empty());
    CHECK(followed->trace->traces[0].rows.size() == 4);
    CHECK(followed->trace->traces[0].rows.front().text == "payment timeout waiting for the bank");

    const auto camel = fixture.app.Search(nesso::SearchRequest{
        .query = "inventory", .index = corpus, .top_k = 1, .mode = nesso::SearchMode::Lexical, .trace = 1});
    REQUIRE(camel);
    REQUIRE(camel->trace);
    REQUIRE(camel->trace->traces.size() == 1);
    CHECK(camel->trace->traces[0].trace_id == "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");

    const auto nested = fixture.app.Search(nesso::SearchRequest{
        .query = "nested charge", .index = corpus, .top_k = 1, .mode = nesso::SearchMode::Lexical, .trace = 1});
    REQUIRE(nested);
    REQUIRE(nested->trace);
    REQUIRE(nested->trace->traces.size() == 1);
    CHECK(nested->trace->traces[0].trace_id == "cccccccccccccccccccccccccccccccc");

    const auto mcp_trace = fixture.Call(
        "search",
        R"({"query":"charge","mode":"lexical","privacy":false,"trace":"cccccccccccccccccccccccccccccccc","index":)" +
            Quoted(corpus) + "}");
    CHECK_FALSE(mcp_trace.is_error);
    CHECK(mcp_trace.rows[0].contains("nested charge failed"));
    CHECK_FALSE(mcp_trace.rows[0].contains("inventory"));
}

TEST_CASE("a set json_field that is missing names the string fields and does not say to set it", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("otel.jsonl", FLAT_OTLP);
    const auto wrong = fixture.Call("grep", R"({"query":"payment","files":[)" + Quoted(log) +
                                                R"(],"mode":"lexical","json_field":"message"})");
    CHECK(wrong.is_error);
    REQUIRE(wrong.rows.size() == 1);
    CHECK(wrong.rows[0].contains("no \"message\" field"));
    CHECK(wrong.rows[0].contains("top-level string fields: "));
    CHECK(wrong.rows[0].contains("body"));
    CHECK(wrong.rows[0].contains("trace_id"));
    CHECK_FALSE(wrong.rows[0].contains("set json_field"));

    const auto unset = fixture.Call("grep", R"({"query":"payment","files":[)" + Quoted(log) + R"(],"mode":"lexical"})");
    CHECK(unset.is_error);
    CHECK(unset.rows[0].contains("set json_field"));
    CHECK(unset.rows[0].contains("body"));

    const auto object_body = fixture.dir.Write(
        "wrapped.jsonl",
        "{\"body\":{\"stringValue\":\"payment timeout\"},\"trace_id\":\"4bf92f3577b34da6a3ce929d0e0e4736\"}\n");
    const auto not_string = fixture.Call("grep", R"({"query":"payment","files":[)" + Quoted(object_body) +
                                                     R"(],"mode":"lexical","json_field":"body"})");
    CHECK(not_string.is_error);
    CHECK(not_string.rows[0].contains("\"body\" is present but not a string"));
    CHECK(not_string.rows[0].contains("trace_id"));
    CHECK_FALSE(not_string.rows[0].contains("set json_field"));
}

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/mcp_tools.hpp>
#include <cli/render_json.hpp>
#include <cli/value_display.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>
#include <nesso/overview.hpp>

#include "test_embedder_identity.hpp"

#include <nlohmann/json.hpp>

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

constexpr std::string_view OTEL_A =
    R"({"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"100","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"checkout started"}},{"timeUnixNano":"300","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"payment timeout waiting for the bank"}},{"timeUnixNano":"400","body":{"stringValue":"heartbeat ok"}}]}]}]}
)";
constexpr std::string_view OTEL_B =
    R"({"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"gateway"}}]},"scopeLogs":[{"logRecords":[{"timeUnixNano":"200","traceId":"4bf92f3577b34da6a3ce929d0e0e4736","spanId":"00f067aa0ba902b7","body":{"stringValue":"gateway received charge"}},{"timeUnixNano":"500","traceId":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","spanId":"00f067aa0ba902b7","body":{"stringValue":"inventory reserved"}}]}]}]}
)";

} // namespace

TEST_CASE("the host offers overview, grep, and search with object schemas", "[mcp_tools]")
{
    Fixture fixture;
    const auto &tools = fixture.host.Tools();
    REQUIRE(tools.size() == 3);
    CHECK(tools[0].name == "overview");
    CHECK(tools[1].name == "grep");
    CHECK(tools[2].name == "search");
    for (const nesso::cli::McpToolSpec &tool : tools)
    {
        CHECK_FALSE(tool.title.empty());
        CHECK_FALSE(tool.description.empty());
        const Json schema = Json::parse(tool.input_schema);
        CHECK(schema["type"] == "object");
        CHECK(schema["additionalProperties"] == false);
        for (const Json &required : schema["required"])
        {
            CHECK(schema["properties"].contains(required.get<std::string>()));
        }
    }
    CHECK(Json::parse(tools[0].input_schema)["required"] == Json::parse(R"(["files"])"));
    CHECK(Json::parse(tools[1].input_schema)["required"] == Json::parse(R"(["query","files"])"));
    CHECK(Json::parse(tools[2].input_schema)["required"] == Json::parse(R"(["query","index"])"));
    for (const nesso::cli::McpToolSpec &tool : tools)
    {
        const Json properties = Json::parse(tool.input_schema)["properties"];
        CHECK(properties["privacy"]["type"] == "boolean");
        CHECK(properties["privacy"]["default"] == true);
        CHECK(properties["reveal_values"]["type"] == "boolean");
        CHECK(properties["reveal_values"]["default"] == false);
    }
    const Fixture shown{false};
    for (const nesso::cli::McpToolSpec &tool : shown.host.Tools())
    {
        CHECK(Json::parse(tool.input_schema)["properties"]["privacy"]["default"] == false);
    }
}

TEST_CASE("an unlisted tool is an error outcome", "[mcp_tools]")
{
    Fixture fixture;
    const auto outcome = fixture.Call("index", "{}");
    CHECK(outcome.is_error);
    CHECK(outcome.rows == std::vector<std::string>{"unknown tool: index"});
}

TEST_CASE("overview returns the rows the command prints with --json", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log =
        fixture.dir.Write("app.log", "kernel panic\ndisk 1 is healthy\ndisk 2 is healthy\ndisk 3 is healthy\n");

    const auto outcome = fixture.Call("overview", R"({"files":[)" + Quoted(log) + "]}");
    CHECK_FALSE(outcome.is_error);

    const auto expected =
        nesso::Overview(nesso::OverviewRequest{.files = {log}, .top_k = nesso::DEFAULT_OVERVIEW_TOP_K});
    REQUIRE(expected);
    REQUIRE(outcome.rows.size() == expected->rows.size());
    REQUIRE(outcome.rows.size() == 2);
    for (std::size_t index = 0; index < outcome.rows.size(); ++index)
    {
        CHECK(outcome.rows[index] ==
              nesso::cli::RenderEventTypeJson(*expected, expected->rows[index], index + 1, ValueDisplay::Masked));
    }
    CHECK(outcome.rows[0].starts_with(R"({"schema_version":2,"record":"event_type","rank":1,"count":1,)"));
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
    const Json row = Json::parse(outcome.rows[0]);
    CHECK(row["schema_version"] == 2);
    CHECK(row["lines"] == 3);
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
    CHECK(first_row("{" + files + R"(,"by":3})") == "by must be a non-empty string");
    CHECK(first_row("{" + files + R"(,"json_field":""})") == "json_field must be a non-empty string");
}

TEST_CASE("grep returns the match rows and honors mode, top_k, and group", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log =
        fixture.dir.Write("app.log", "payment timeout on node 1\npayment timeout on node 2\ndisk sda is healthy\n");

    const auto outcome = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                                  R"(],"mode":"lexical","top_k":2})");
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
                                                  R"(],"mode":"lexical","group":true})");
    CHECK_FALSE(grouped.is_error);
    REQUIRE_FALSE(grouped.rows.empty());
    CHECK(Json::parse(grouped.rows[0])["occurrences"] == 2);
}

TEST_CASE("grep with trace returns trace_line rows", "[mcp_tools]")
{
    Fixture fixture;
    const std::string first = fixture.dir.Write("svc-a.jsonl", OTEL_A);
    const std::string second = fixture.dir.Write("svc-b.jsonl", OTEL_B);

    const auto outcome = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(first) + "," +
                                                  Quoted(second) + R"(],"mode":"lexical","trace":1})");
    CHECK_FALSE(outcome.is_error);
    REQUIRE(outcome.rows.size() == 3);
    const std::vector<std::string> texts{"checkout started", "gateway received charge",
                                         "payment timeout waiting for the bank"};
    for (std::size_t index = 0; index < outcome.rows.size(); ++index)
    {
        const Json row = Json::parse(outcome.rows[index]);
        CHECK(row["schema_version"] == 2);
        CHECK(row["record"] == "trace_line");
        CHECK(row["trace"] == 1);
        CHECK(row["position"] == index + 1);
        CHECK(row["text"] == texts[index]);
        CHECK_FALSE(row.contains("trace_id"));
        CHECK_FALSE(row.contains("span_id"));
    }

    const auto revealed =
        fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(first) + "," + Quoted(second) +
                                 R"(],"mode":"lexical","trace":1,"reveal_values":true})");
    CHECK_FALSE(revealed.is_error);
    REQUIRE(revealed.rows.size() == 3);
    for (const std::string &text : revealed.rows)
    {
        const Json row = Json::parse(text);
        CHECK(row["trace_id"] == "4bf92f3577b34da6a3ce929d0e0e4736");
        CHECK(row["span_id"] == "00f067aa0ba902b7");
    }
}

TEST_CASE("grep with trace and no trace id says so without failing", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\n");
    const auto outcome = fixture.Call("grep", R"({"query":"payment timeout","files":[)" + Quoted(log) +
                                                  R"(],"mode":"lexical","trace":2})");
    CHECK_FALSE(outcome.is_error);
    CHECK(outcome.rows == std::vector<std::string>{"No hit has a trace_id to follow."});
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
    CHECK(first_row("{" + base + R"(,"trace":0})") == "trace must be an integer from 1 to 1000");
    CHECK(first_row("{" + base + R"(,"trace":1001})") == "trace must be an integer from 1 to 1000");
    CHECK(first_row("{" + base + R"(,"trace":1,"top_k":3})") == "trace cannot be combined with top_k or group");
    CHECK(first_row("{" + base + R"(,"trace":1,"group":true})") == "trace cannot be combined with top_k or group");
    CHECK(first_row("{" + base + R"(,"index":"x"})") == "unknown argument: index");
    CHECK(first_row("{" + base + R"(,"json_field":false})") == "json_field must be a non-empty string");
    CHECK(first_row(R"({"query":"q","files":["-"]})") == "files cannot be - : stdin carries the MCP messages");

    // group:false next to trace is not a conflict.
    const auto allowed = fixture.Call("grep", "{" + base + R"(,"trace":1,"group":false,"mode":"lexical"})");
    CHECK_FALSE(allowed.is_error);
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
                                                    R"(,"mode":"lexical","top_k":1})");
    CHECK_FALSE(outcome.is_error);

    const auto expected = fixture.app.Search(nesso::SearchRequest{
        .query = "payment timeout", .index = corpus, .top_k = 1, .json = true, .mode = nesso::SearchMode::Lexical});
    REQUIRE(expected);
    REQUIRE(outcome.rows.size() == 1);
    CHECK(outcome.rows[0] == nesso::cli::RenderMatchJson(expected->matches[0], 1, ValueDisplay::Masked));
    CHECK(Json::parse(outcome.rows[0])["text"] == "payment timeout on node <*>");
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
    CHECK(first_row(R"({"query":"q","index":"c.nesso","trace":2,"top_k":2})") ==
          "trace cannot be combined with top_k or group");

    // A file that is not a corpus fails inside nesso, as a tool failure.
    const auto corrupt = fixture.Call("search", R"({"query":"q","index":)" + Quoted(log) + "}");
    CHECK(corrupt.is_error);
    CHECK_FALSE(corrupt.rows.empty());
}

TEST_CASE("grep and search list host, level, and service, and overview does not", "[mcp_tools]")
{
    Fixture fixture;
    const auto &tools = fixture.host.Tools();
    REQUIRE(tools.size() == 3);
    const Json overview = Json::parse(tools[0].input_schema)["properties"];
    for (const char *name : {"host", "level", "service"})
    {
        CHECK_FALSE(overview.contains(name));
        for (const std::size_t tool : {std::size_t{1}, std::size_t{2}})
        {
            const Json properties = Json::parse(tools[tool].input_schema)["properties"];
            REQUIRE(properties.contains(name));
            const Json &schema = properties[name];
            CHECK(schema["oneOf"][0]["type"] == "string");
            CHECK(schema["oneOf"][0]["minLength"] == 1);
            CHECK(schema["oneOf"][1]["type"] == "array");
            CHECK(schema["oneOf"][1]["minItems"] == 1);
            CHECK(schema["oneOf"][1]["items"]["minLength"] == 1);
            CHECK(schema["description"].get<std::string>().starts_with("Experimental."));
        }
    }
}

TEST_CASE("grep filters by host, level, and service", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda\n"
                                                         "2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb\n"
                                                         "2026-11-23T10:00:02Z node1 4413 INFO disk ok on sdc\n");
    const std::string base = R"("query":"disk","mode":"lexical","privacy":false,"files":[)" + Quoted(log) + "]";

    const auto one = fixture.Call("grep", "{" + base + R"(,"level":"error"})");
    CHECK_FALSE(one.is_error);
    REQUIRE(one.rows.size() == 1);
    CHECK(Json::parse(one.rows[0])["line"] == 1);

    const auto many = fixture.Call("grep", "{" + base + R"(,"level":["Error","warn"],"host":["node1","node2"]})");
    CHECK_FALSE(many.is_error);
    CHECK(many.rows.size() == 2);

    const auto both = fixture.Call("grep", "{" + base + R"(,"host":"node1","level":"warn"})");
    CHECK_FALSE(both.is_error);
    CHECK(both.rows == std::vector<std::string>{"No matches. Filters kept 0 of 3 lines."});

    const auto no_service = fixture.Call("grep", "{" + base + R"(,"service":["checkout"]})");
    CHECK_FALSE(no_service.is_error);
    CHECK(no_service.rows == std::vector<std::string>{"No matches. Filters kept 0 of 3 lines."});
}

TEST_CASE("search filters a corpus by level", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda\n"
                                                         "2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb\n");
    const std::string corpus = fixture.dir.Path("corpus.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));

    const auto outcome = fixture.Call("search", R"({"query":"disk","index":)" + Quoted(corpus) +
                                                    R"(,"mode":"lexical","privacy":false,"level":"warn"})");
    CHECK_FALSE(outcome.is_error);
    REQUIRE(outcome.rows.size() == 1);
    CHECK(Json::parse(outcome.rows[0])["line"] == 2);
}

TEST_CASE("a filter argument must be a non-empty string or a non-empty array of them", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\n");
    const std::string base = R"("query":"q","files":[)" + Quoted(log) + "]";
    const auto first_row = [&](const std::string &tool, const std::string &arguments) -> std::string
    {
        const auto outcome = fixture.Call(tool, arguments);
        CHECK(outcome.is_error);
        REQUIRE(outcome.rows.size() == 1);
        return outcome.rows[0];
    };
    const std::vector<std::string> bad_values{R"("")",   "7",          "true",       "null",      "[]",
                                              R"([""])", R"(["a",3])", R"([["a"]])", R"({"a":1})"};
    for (const char *name : {"host", "level", "service"})
    {
        std::string expected{name};
        expected += " must be a non-empty string or a non-empty array of them";
        for (const std::string &bad : bad_values)
        {
            std::string arguments = "{";
            arguments += base;
            arguments += ",\"";
            arguments += name;
            arguments += "\":";
            arguments += bad;
            arguments += "}";
            CHECK(first_row("grep", arguments) == expected);
        }
    }
    CHECK(first_row("search", R"({"query":"q","index":"c.nesso","level":""})") ==
          "level must be a non-empty string or a non-empty array of them");
    std::string overview_arguments = R"({"files":[)";
    overview_arguments += Quoted(log);
    overview_arguments += R"(],"level":"error"})";
    CHECK(first_row("overview", overview_arguments) == "unknown argument: level");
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

TEST_CASE("results with no match or no trace give one reason block and no error", "[mcp_tools]")
{
    nesso::TextResults none;
    const auto empty = nesso::cli::detail::OutcomeFromResults(none);
    CHECK_FALSE(empty.is_error);
    CHECK(empty.rows == std::vector<std::string>{"No matches."});

    nesso::TextResults untraced;
    untraced.trace = nesso::TraceResults{};
    const auto no_trace = nesso::cli::detail::OutcomeFromResults(untraced);
    CHECK_FALSE(no_trace.is_error);
    CHECK(no_trace.rows == std::vector<std::string>{"No hit has a trace_id to follow."});

    nesso::TextResults ranked;
    nesso::TextMatch match;
    match.source = "app.log";
    match.line = 1;
    match.score = 0.5F;
    match.text = "x";
    ranked.matches.push_back(match);
    const auto rows = nesso::cli::detail::OutcomeFromResults(ranked);
    CHECK_FALSE(rows.is_error);
    CHECK(rows.rows == std::vector<std::string>{nesso::cli::RenderMatchJson(ranked.matches[0], 1)});
}

TEST_CASE("search with trace follows the trace of a corpus that has trace ids", "[mcp_tools]")
{
    Fixture fixture;
    const std::string first = fixture.dir.Write("svc-a.jsonl", OTEL_A);
    const std::string second = fixture.dir.Write("svc-b.jsonl", OTEL_B);
    const std::string corpus = fixture.dir.Path("traces.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {first, second}, .output = corpus}));

    const auto outcome = fixture.Call("search", R"({"query":"payment timeout","index":)" + Quoted(corpus) +
                                                    R"(,"mode":"lexical","trace":1})");
    CHECK_FALSE(outcome.is_error);
    REQUIRE(outcome.rows.size() == 3);
    CHECK(Json::parse(outcome.rows[0])["record"] == "trace_line");
}

TEST_CASE("search with trace and no trace id says so without failing", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\ndisk sda is healthy\n");
    const std::string corpus = fixture.dir.Path("plain.nesso");
    REQUIRE(fixture.app.Index(nesso::IndexRequest{.files = {log}, .output = corpus}));

    const auto outcome = fixture.Call("search", R"({"query":"payment timeout","index":)" + Quoted(corpus) +
                                                    R"(,"mode":"lexical","trace":2})");
    CHECK_FALSE(outcome.is_error);
    CHECK(outcome.rows == std::vector<std::string>{"No hit has a trace_id to follow."});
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

TEST_CASE("top_k is capped, and the schemas say so", "[mcp_tools]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "payment timeout on node 1\ndisk sda is healthy\n");
    const std::string files = R"("files":[)" + Quoted(log) + "]";
    static_assert(nesso::cli::MAX_TOOL_TOP_K == 1000);

    for (const nesso::cli::McpToolSpec &tool : fixture.host.Tools())
    {
        const Json properties = Json::parse(tool.input_schema)["properties"];
        CHECK(properties["top_k"]["maximum"] == nesso::cli::MAX_TOOL_TOP_K);
    }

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

TEST_CASE("privacy is on by default and each call can turn it off or reveal values", "[mcp_tools][privacy]")
{
    Fixture fixture;
    const std::string log = fixture.dir.Write("app.log", "login alice@example.org from 10.0.0.7 on dn228\n"
                                                         "login bob@example.org from 10.0.0.8 on dn229\n");
    const std::string files = R"("files":[)" + Quoted(log) + "]";

    const auto masked = fixture.Call("overview", "{" + files + "}");
    CHECK_FALSE(masked.is_error);
    REQUIRE(masked.rows.size() == 2);
    for (const std::string &row : masked.rows)
    {
        CHECK(Json::parse(row)["text"] == "login <*> from <*> on <*>");
        CHECK(Json::parse(row)["key"] == "login <*> from <*> on <*>");
        CHECK_FALSE(row.contains("10.0.0.7"));
        CHECK_FALSE(row.contains("alice"));
        CHECK_FALSE(row.contains("dn228"));
    }

    const auto expected =
        nesso::Overview(nesso::OverviewRequest{.files = {log}, .top_k = nesso::DEFAULT_OVERVIEW_TOP_K});
    REQUIRE(expected);
    REQUIRE(expected->rows.size() == 2);
    for (const std::string &arguments :
         {"{" + files + R"(,"privacy":false})", "{" + files + R"(,"privacy":true,"reveal_values":true})",
          "{" + files + R"(,"reveal_values":true})"})
    {
        const auto shown = fixture.Call("overview", arguments);
        CHECK_FALSE(shown.is_error);
        REQUIRE(shown.rows.size() == 2);
        for (std::size_t index = 0; index < shown.rows.size(); ++index)
        {
            CHECK(shown.rows[index] == nesso::cli::RenderEventTypeJson(*expected, expected->rows[index], index + 1));
        }
    }

    const auto grep = fixture.Call("grep", R"({"query":"login",)" + files + R"(,"mode":"lexical"})");
    CHECK_FALSE(grep.is_error);
    REQUIRE_FALSE(grep.rows.empty());
    CHECK(Json::parse(grep.rows[0])["text"] == "login <*> from <*> on <*>");
    const auto grep_shown =
        fixture.Call("grep", R"({"query":"login",)" + files + R"(,"mode":"lexical","privacy":false})");
    REQUIRE_FALSE(grep_shown.rows.empty());
    CHECK(Json::parse(grep_shown.rows[0])["text"] == "login alice@example.org from 10.0.0.7 on dn228");
}

TEST_CASE("a host started with --no-privacy shows values unless a call asks for privacy", "[mcp_tools][privacy]")
{
    Fixture fixture{false};
    const std::string log = fixture.dir.Write("app.log", "disk 1 is full\n");
    const std::string files = R"("files":[)" + Quoted(log) + "]";
    const auto shown = fixture.Call("overview", "{" + files + "}");
    REQUIRE(shown.rows.size() == 1);
    CHECK(Json::parse(shown.rows[0])["text"] == "disk 1 is full");
    const auto masked = fixture.Call("overview", "{" + files + R"(,"privacy":true})");
    REQUIRE(masked.rows.size() == 1);
    CHECK(Json::parse(masked.rows[0])["text"] == "disk <*> is full");
    const auto refused = fixture.Call("overview", "{" + files + R"(,"reveal_values":true})");
    CHECK(refused.is_error);
    CHECK(refused.rows == std::vector<std::string>{"reveal_values requires privacy"});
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
        CHECK(first_row("{" + base + R"(,"privacy":false,"reveal_values":true})") == "reveal_values requires privacy");
        CHECK(first_row("{" + base + R"(,"privacy":"no"})") == "privacy must be true or false");
        CHECK(first_row("{" + base + R"(,"reveal_values":1})") == "reveal_values must be true or false");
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
    const auto rows = nesso::cli::detail::OutcomeFromResults(ranked, ValueDisplay::Masked);
    REQUIRE(rows.rows.size() == 1);
    const Json row = Json::parse(rows.rows[0]);
    CHECK(row["text"] == "user <*> at <*>");
    CHECK_FALSE(row.contains("trace_id"));
    CHECK_FALSE(row.contains("span_id"));
}

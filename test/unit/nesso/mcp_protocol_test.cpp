// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/mcp_protocol.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using Json = nlohmann::json;

class FakeHost final : public nesso::cli::McpToolHost
{
  public:
    FakeHost()
        : tools_{{.name = "echo",
                  .description = "Echo rows.",
                  .input_schema = R"({"type":"object","properties":{"fail":{"type":"boolean"}}})"}}
    {
    }

    [[nodiscard]] auto Tools() const -> const std::vector<nesso::cli::McpToolSpec> & override { return tools_; }

    [[nodiscard]] auto Call(std::string_view name, const Json &arguments) -> nesso::cli::McpToolOutcome override
    {
        last_name = std::string{name};
        // Neither copied nor dumped: both recurse, and a test nests arguments deeply.
        last_was_object = arguments.is_object();
        last_argument_count = arguments.size();
        last_a = arguments.contains("a") && arguments["a"].is_number_integer() ? arguments["a"].get<int>() : -1;
        if (arguments.contains("throw"))
        {
            throw std::runtime_error("boom");
        }
        if (arguments.contains("fail"))
        {
            return {.rows = {"it failed"}, .is_error = true};
        }
        return {.rows = {"row one", "row \"two\"\n"}, .is_error = false};
    }

    [[nodiscard]] auto Instructions() const -> std::string_view override { return instructions; }

    std::string instructions;
    std::string last_name;
    bool last_was_object = false;
    std::size_t last_argument_count = 0;
    int last_a = -1;

  private:
    std::vector<nesso::cli::McpToolSpec> tools_;
};

constexpr std::string_view INITIALIZE =
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"t","version":"1"}}})";

struct Session
{
    FakeHost host;
    nesso::cli::McpServer server{host, "1.2.3"};

    auto Send(std::string_view message) -> std::string
    {
        const std::optional<std::string> response = server.Handle(message);
        REQUIRE(response.has_value());
        CHECK_FALSE(response->contains('\n'));
        return *response;
    }

    void Initialize() { static_cast<void>(Send(INITIALIZE)); }
};

auto Parse(const std::string &line) -> Json { return Json::parse(line); }

} // namespace

TEST_CASE("initialize answers with the version, the tools capability, and the server info", "[mcp]")
{
    Session session;
    CHECK(
        session.Send(INITIALIZE) ==
        R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-11-25","capabilities":{"tools":{"listChanged":false}},"serverInfo":{"name":"nesso","version":"1.2.3"}}})");
}

TEST_CASE("initialize ends with the host's instructions when it has some", "[mcp]")
{
    Session session;
    session.host.instructions = "Use echo \"first\".";
    CHECK(
        session.Send(INITIALIZE) ==
        R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-11-25","capabilities":{"tools":{"listChanged":false}},"serverInfo":{"name":"nesso","version":"1.2.3"},"instructions":"Use echo \"first\"."}})");
}

TEST_CASE("initialize negotiates the protocol version", "[mcp]")
{
    const auto version_for = [](std::string_view requested) -> std::string
    {
        Session session;
        const Json response = Parse(session.Send(
            std::string{R"({"jsonrpc":"2.0","id":"a","method":"initialize","params":{"protocolVersion":")"} +
            std::string{requested} + R"("}})"));
        return response["result"]["protocolVersion"].get<std::string>();
    };
    CHECK(version_for("2025-11-25") == "2025-11-25");
    CHECK(version_for("2025-06-18") == "2025-06-18");
    CHECK(version_for("2025-03-26") == "2025-11-25");
    CHECK(version_for("2024-11-05") == "2025-11-25");
    CHECK(version_for("2099-01-01") == "2025-11-25");
    CHECK(version_for("") == "2025-11-25");
}

TEST_CASE("initialize needs a protocol version and happens once", "[mcp]")
{
    Session session;
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":1,"method":"initialize"})") ==
          R"({"jsonrpc":"2.0","id":1,"error":{"code":-32602,"message":"initialize needs params.protocolVersion"}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":7}})") ==
          R"({"jsonrpc":"2.0","id":1,"error":{"code":-32602,"message":"initialize needs params.protocolVersion"}})");
    session.Initialize();
    CHECK(session.Send(INITIALIZE) ==
          R"({"jsonrpc":"2.0","id":1,"error":{"code":-32600,"message":"already initialized"}})");
}

TEST_CASE("notifications and client responses get no reply", "[mcp]")
{
    Session session;
    session.Initialize();
    CHECK_FALSE(session.server.Handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"));
    CHECK_FALSE(session.server.Handle(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{}})"));
    CHECK_FALSE(session.server.Handle(R"({"jsonrpc":"2.0","method":"no/such/notification"})"));
    CHECK_FALSE(session.server.Handle(R"({"jsonrpc":"2.0","method":"tools/list"})"));
    CHECK_FALSE(session.server.Handle(R"({"jsonrpc":"2.0","id":9,"result":{}})"));
    CHECK_FALSE(session.server.Handle(R"({"jsonrpc":"2.0","id":9,"error":{"code":-1,"message":"x"}})"));
}

TEST_CASE("ping works before and after initialize", "[mcp]")
{
    Session session;
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":4,"method":"ping"})") == R"({"jsonrpc":"2.0","id":4,"result":{}})");
    session.Initialize();
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":"p","method":"ping"})") == R"({"jsonrpc":"2.0","id":"p","result":{}})");
}

TEST_CASE("tools need initialize first", "[mcp]")
{
    Session session;
    const std::string expected =
        R"({"jsonrpc":"2.0","id":2,"error":{"code":-32600,"message":"server not initialized"}})";
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})") == expected);
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"echo"}})") == expected);
    CHECK(session.host.last_name.empty());
}

TEST_CASE("tools/list names each tool with its schema and read-only annotations", "[mcp]")
{
    Session session;
    session.Initialize();
    CHECK(
        session.Send(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})") ==
        R"({"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"echo","description":"Echo rows.","inputSchema":{"type":"object","properties":{"fail":{"type":"boolean"}}},"annotations":{"readOnlyHint":true,"destructiveHint":false,"idempotentHint":true,"openWorldHint":false}}]}})");
}

TEST_CASE("tools/call returns one text block per row", "[mcp]")
{
    Session session;
    session.Initialize();
    CHECK(
        session.Send(
            R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo","arguments":{"a":1}}})") ==
        R"({"jsonrpc":"2.0","id":3,"result":{"content":[{"type":"text","text":"row one"},{"type":"text","text":"row \"two\"\n"}],"isError":false}})");
    CHECK(session.host.last_name == "echo");
    CHECK(session.host.last_argument_count == 1);
    CHECK(session.host.last_a == 1);
}

TEST_CASE("tools/call without arguments passes an empty object", "[mcp]")
{
    Session session;
    session.Initialize();
    static_cast<void>(session.Send(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo"}})"));
    CHECK(session.host.last_argument_count == 0);
}

TEST_CASE("a failing tool is a result with isError, not a protocol error", "[mcp]")
{
    Session session;
    session.Initialize();
    CHECK(session.Send(
              R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"echo","arguments":{"fail":true}}})") ==
          R"({"jsonrpc":"2.0","id":5,"result":{"content":[{"type":"text","text":"it failed"}],"isError":true}})");
}

TEST_CASE("a tool that throws is a result with isError", "[mcp]")
{
    Session session;
    session.Initialize();
    CHECK(
        session.Send(
            R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"echo","arguments":{"throw":true}}})") ==
        R"({"jsonrpc":"2.0","id":5,"result":{"content":[{"type":"text","text":"Error: boom"}],"isError":true}})");
}

TEST_CASE("an unknown tool or bad params are protocol errors", "[mcp]")
{
    Session session;
    session.Initialize();
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"nope"}})") ==
          R"({"jsonrpc":"2.0","id":6,"error":{"code":-32602,"message":"unknown tool: nope"}})");
    const std::string needs_name =
        R"({"jsonrpc":"2.0","id":6,"error":{"code":-32602,"message":"tools/call needs params.name"}})";
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":6,"method":"tools/call"})") == needs_name);
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":[]})") == needs_name);
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":3}})") == needs_name);
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"echo","arguments":[1]}})") ==
          R"({"jsonrpc":"2.0","id":6,"error":{"code":-32602,"message":"params.arguments must be an object"}})");
    CHECK(session.host.last_name.empty());
}

TEST_CASE("an unknown method is method not found", "[mcp]")
{
    Session session;
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":7,"method":"resources/list"})") ==
          R"({"jsonrpc":"2.0","id":7,"error":{"code":-32601,"message":"method not found: resources/list"}})");
    session.Initialize();
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":"x","method":"prompts/list","params":{}})") ==
          R"({"jsonrpc":"2.0","id":"x","error":{"code":-32601,"message":"method not found: prompts/list"}})");
}

TEST_CASE("bad JSON is a parse error with a null id", "[mcp]")
{
    Session session;
    const std::string expected = R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"parse error"}})";
    for (const std::string_view message :
         {"{", "{\"jsonrpc\":\"2.0\",", "not json", "{} {}", "{\"a\":1}x", "\xFF\xFE", "{'a':1}", "nul", "{\"id\":1,}"})
    {
        CHECK(session.Send(message) == expected);
    }
}

TEST_CASE("a message cut at a newline is two parse errors", "[mcp]")
{
    Session session;
    const std::string expected = R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"parse error"}})";
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":1,)") == expected);
    CHECK(session.Send(R"("method":"ping"})") == expected);
}

TEST_CASE("a message that is not one object is an invalid request", "[mcp]")
{
    Session session;
    const std::string expected =
        R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"a message must be one JSON object"}})";
    for (const std::string_view message :
         {"[]", "[1,2]", "1", "\"x\"", "null", "true", R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])"})
    {
        CHECK(session.Send(message) == expected);
    }
}

TEST_CASE("a request needs a valid id, jsonrpc, and method", "[mcp]")
{
    Session session;
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":1.5,"method":"ping"})") ==
          R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"id must be a string or an integer"}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":null,"method":"ping"})") ==
          R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"id must be a string or an integer"}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":[1],"method":"ping"})") ==
          R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"id must be a string or an integer"}})");
    CHECK(session.Send(R"({"id":1,"method":"ping"})") ==
          R"({"jsonrpc":"2.0","id":1,"error":{"code":-32600,"message":"jsonrpc must be \"2.0\""}})");
    CHECK(session.Send(R"({"jsonrpc":"1.0","id":1,"method":"ping"})") ==
          R"({"jsonrpc":"2.0","id":1,"error":{"code":-32600,"message":"jsonrpc must be \"2.0\""}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":1})") ==
          R"({"jsonrpc":"2.0","id":1,"error":{"code":-32600,"message":"method must be a string"}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":1,"method":4})") ==
          R"({"jsonrpc":"2.0","id":1,"error":{"code":-32600,"message":"method must be a string"}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0"})") ==
          R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"method must be a string"}})");
}

TEST_CASE("ids come back as sent", "[mcp]")
{
    Session session;
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":-12,"method":"ping"})") == R"({"jsonrpc":"2.0","id":-12,"result":{}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":18446744073709551615,"method":"ping"})") ==
          R"({"jsonrpc":"2.0","id":18446744073709551615,"result":{}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":"café\n","method":"ping"})") ==
          "{\"jsonrpc\":\"2.0\",\"id\":\"caf\xC3\xA9\\n\",\"result\":{}}");
}

TEST_CASE("an error line is one line with a null id", "[mcp]")
{
    CHECK(nesso::cli::McpErrorLine(-32600, "too long\nnewline") ==
          R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"too long\nnewline"}})");
}

TEST_CASE("the same messages give the same bytes", "[mcp]")
{
    const auto run = [] -> std::string
    {
        Session session;
        std::string out;
        for (const std::string_view message :
             {INITIALIZE, std::string_view{R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})"},
              std::string_view{R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo"}})"}})
        {
            out += session.Send(message);
            out += '\n';
        }
        return out;
    };
    CHECK(run() == run());
}

TEST_CASE("tools/call accepts null arguments as an empty object", "[mcp]")
{
    Session session;
    session.Initialize();
    static_cast<void>(
        session.Send(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo","arguments":null}})"));
    CHECK(session.host.last_was_object);
    CHECK(session.host.last_argument_count == 0);
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"echo","arguments":3}})") ==
          R"({"jsonrpc":"2.0","id":4,"error":{"code":-32602,"message":"params.arguments must be an object"}})");
}

TEST_CASE("deeply nested arguments are passed on without a copy and do not end the session", "[mcp]")
{
    constexpr std::size_t depth = 200'000;
    Session session;
    session.Initialize();
    const std::string deep = std::string(depth, '[') + std::string(depth, ']');
    // Keys follow the deep value at every level: an ordered object copies it when one is added.
    const std::string call = R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"arguments":{"d":)" + deep +
                             R"(,"e":1},"name":"echo"},"extra":1})";
    CHECK(
        session.Send(call) ==
        R"({"jsonrpc":"2.0","id":5,"result":{"content":[{"type":"text","text":"row one"},{"type":"text","text":"row \"two\"\n"}],"isError":false}})");
    CHECK(session.host.last_was_object);
    CHECK(session.host.last_argument_count == 2);
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":6,"method":"ping"})") == R"({"jsonrpc":"2.0","id":6,"result":{}})");
}

TEST_CASE("a deeply nested value anywhere in a message does not end the session", "[mcp]")
{
    constexpr std::size_t depth = 200'000;
    Session session;
    const std::string deep = std::string(depth, '[') + std::string(depth, ']');
    CHECK(session.Send(R"({"params":{"x":)" + deep + R"(,"y":1},"jsonrpc":"2.0","id":1,"method":"ping"})") ==
          R"({"jsonrpc":"2.0","id":1,"result":{}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":2,"method":"nope","params":)" + deep + R"(,"z":1})") ==
          R"({"jsonrpc":"2.0","id":2,"error":{"code":-32601,"message":"method not found: nope"}})");
    CHECK(session.Send(R"({"jsonrpc":"2.0","id":3,"method":"ping"})") == R"({"jsonrpc":"2.0","id":3,"result":{}})");
}

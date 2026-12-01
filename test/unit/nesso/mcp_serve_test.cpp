// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/mcp_protocol.hpp>
#include <cli/mcp_serve.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <istream>
#include <ostream>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <vector>

namespace
{

class NoTools final : public nesso::cli::McpToolHost
{
  public:
    [[nodiscard]] auto Tools() const -> const std::vector<nesso::cli::McpToolSpec> & override { return tools_; }

    [[nodiscard]] auto Call(std::string_view /*name*/, const nlohmann::ordered_json & /*arguments*/)
        -> nesso::cli::McpToolOutcome override
    {
        return {};
    }

  private:
    std::vector<nesso::cli::McpToolSpec> tools_;
};

// A stream buffer whose reads fail, as a closed or broken pipe does.
class FailingBuffer final : public std::streambuf
{
  protected:
    auto underflow() -> int_type override { throw std::ios_base::failure("read failed"); }
};

// A stream buffer that refuses every write.
class RefusingBuffer final : public std::streambuf
{
  protected:
    auto overflow(int_type /*character*/) -> int_type override { return traits_type::eof(); }
    auto xsputn(const char * /*data*/, std::streamsize /*count*/) -> std::streamsize override { return 0; }
};

struct Run
{
    int code = -1;
    std::string out;
    std::string err;
};

auto Serve(const std::string &input, std::size_t max_line_bytes = nesso::cli::MCP_MAX_LINE_BYTES) -> Run
{
    NoTools host;
    nesso::cli::McpServer server{host, "1.2.3"};
    std::istringstream in{input};
    std::ostringstream out;
    std::ostringstream err;
    Run run;
    run.code = nesso::cli::Serve(in, out, err, server, max_line_bytes);
    run.out = out.str();
    run.err = err.str();
    return run;
}

auto Lines(const std::string &text) -> std::vector<std::string>
{
    std::vector<std::string> lines;
    std::istringstream stream{text};
    for (std::string line; std::getline(stream, line);)
    {
        lines.push_back(line);
    }
    return lines;
}

constexpr std::string_view INITIALIZE =
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}})";
constexpr std::string_view PING = R"({"jsonrpc":"2.0","id":2,"method":"ping"})";

} // namespace

TEST_CASE("serve answers one line per request and exits 0 at the end of input", "[mcp]")
{
    const Run run = Serve(std::string{INITIALIZE} + "\n" + std::string{PING} + "\n");
    CHECK(run.code == 0);
    CHECK(run.err.empty());
    const std::vector<std::string> lines = Lines(run.out);
    REQUIRE(lines.size() == 2);
    CHECK(nlohmann::json::parse(lines[0])["id"] == 1);
    CHECK(lines[1] == R"({"jsonrpc":"2.0","id":2,"result":{}})");
}

TEST_CASE("serve prints nothing for empty input, blank lines, and notifications", "[mcp]")
{
    CHECK(Serve("").out.empty());
    CHECK(Serve("\n\n\r\n  \n").out == Serve("  \n").out);
    const Run run = Serve("\n\r\n" + std::string{R"({"jsonrpc":"2.0","method":"notifications/initialized"})"} + "\n");
    CHECK(run.code == 0);
    CHECK(run.out.empty());
}

TEST_CASE("serve strips a carriage return and answers a last line without a newline", "[mcp]")
{
    const Run run = Serve(std::string{PING} + "\r\n" + std::string{PING});
    CHECK(run.code == 0);
    CHECK(Lines(run.out) == std::vector<std::string>(2, R"({"jsonrpc":"2.0","id":2,"result":{}})"));
}

TEST_CASE("serve keeps going after a parse error", "[mcp]")
{
    const Run run = Serve("{\n" + std::string{PING} + "\n");
    CHECK(run.code == 0);
    CHECK(Lines(run.out) ==
          std::vector<std::string>{R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"parse error"}})",
                                   R"({"jsonrpc":"2.0","id":2,"result":{}})"});
}

TEST_CASE("serve treats a message with an embedded newline as two lines", "[mcp]")
{
    const Run run = Serve("{\"jsonrpc\":\"2.0\",\n\"id\":2,\"method\":\"ping\"}\n");
    CHECK(run.code == 0);
    CHECK(Lines(run.out).size() == 2);
    for (const std::string &line : Lines(run.out))
    {
        CHECK(nlohmann::json::parse(line)["error"]["code"] == -32700);
    }
}

TEST_CASE("serve answers concatenated messages on one line with one parse error", "[mcp]")
{
    const Run run = Serve(std::string{PING} + std::string{PING} + "\n");
    CHECK(run.code == 0);
    CHECK(Lines(run.out) ==
          std::vector<std::string>{R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"parse error"}})"});
}

TEST_CASE("serve answers a line over the limit once and skips it", "[mcp]")
{
    const std::string huge(100, 'x');
    const Run run = Serve(huge + "\n" + std::string{PING} + "\n" + huge, 64);
    CHECK(run.code == 0);
    CHECK(Lines(run.out) ==
          std::vector<std::string>{
              R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"message line is too long"}})",
              R"({"jsonrpc":"2.0","id":2,"result":{}})",
              R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"message line is too long"}})"});
}

TEST_CASE("serve accepts a line of exactly the limit", "[mcp]")
{
    const Run run = Serve(std::string{PING} + "\n", PING.size());
    CHECK(run.code == 0);
    CHECK(run.out == std::string{R"({"jsonrpc":"2.0","id":2,"result":{}})"} + "\n");
}

TEST_CASE("serve never writes a raw newline inside a response", "[mcp]")
{
    const Run run = Serve("{\"jsonrpc\":\"2.0\",\"id\":\"a\\nb\",\"method\":\"nope\\n\"}\n");
    CHECK(run.code == 0);
    REQUIRE(Lines(run.out).size() == 1);
    CHECK(run.out.back() == '\n');
    CHECK_FALSE(Lines(run.out).front().contains('\r'));
}

TEST_CASE("serve exits 2 when stdout refuses a response", "[mcp]")
{
    NoTools host;
    nesso::cli::McpServer server{host, "1.2.3"};
    std::istringstream in{std::string{PING} + "\n" + std::string{PING} + "\n"};
    RefusingBuffer buffer;
    std::ostream out{&buffer};
    std::ostringstream err;
    CHECK(nesso::cli::Serve(in, out, err, server) == 2);
    CHECK(err.str() == "Error: failed to write to stdout\n");
}

TEST_CASE("serve exits 2 when stdout refuses the answer to a last line without a newline", "[mcp]")
{
    NoTools host;
    nesso::cli::McpServer server{host, "1.2.3"};
    std::istringstream in{std::string{PING}};
    RefusingBuffer buffer;
    std::ostream out{&buffer};
    std::ostringstream err;
    CHECK(nesso::cli::Serve(in, out, err, server) == 2);
    CHECK(err.str() == "Error: failed to write to stdout\n");
}

TEST_CASE("serve exits 2 when stdout refuses the too-long-line error", "[mcp]")
{
    NoTools host;
    nesso::cli::McpServer server{host, "1.2.3"};
    std::istringstream in{std::string(100, 'x') + "\n"};
    RefusingBuffer buffer;
    std::ostream out{&buffer};
    std::ostringstream err;
    CHECK(nesso::cli::Serve(in, out, err, server, 64) == 2);
    CHECK(err.str() == "Error: failed to write to stdout\n");
}

TEST_CASE("serve exits 2 when stdin cannot be read", "[mcp]")
{
    NoTools host;
    nesso::cli::McpServer server{host, "1.2.3"};
    FailingBuffer buffer;
    std::istream in{&buffer};
    std::ostringstream out;
    std::ostringstream err;
    CHECK(nesso::cli::Serve(in, out, err, server) == 2);
    CHECK(out.str().empty());
    CHECK(err.str() == "Error: failed to read from stdin\n");
}

TEST_CASE("two sessions over the same input write the same bytes", "[mcp]")
{
    const std::string input = std::string{INITIALIZE} + "\n{\n" + std::string{PING} + "\n";
    CHECK(Serve(input).out == Serve(input).out);
}

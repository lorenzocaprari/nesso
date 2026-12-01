// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0
// Licensed under the Apache License, Version 2.0. See LICENSE for details.

#include <cli/mcp_protocol.hpp>
#include <cli/mcp_serve.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{

// Small enough that the fuzzer reaches the line cap with a short input.
constexpr std::size_t MAX_LINE_BYTES = 256;

constexpr std::string_view INITIALIZE =
    "{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-11-25\"}}\n";

// Two tools and no model: the harness covers the protocol layer, not the
// commands behind it.
class StubHost final : public nesso::cli::McpToolHost
{
  public:
    StubHost()
        : tools_{{.name = "echo", .title = "Echo", .description = "Echo.", .input_schema = "{\"type\":\"object\"}"},
                 {.name = "bad", .title = "Bad", .description = "Bad schema.", .input_schema = "{"}}
    {
    }

    [[nodiscard]] auto Tools() const -> const std::vector<nesso::cli::McpToolSpec> & override { return tools_; }

    [[nodiscard]] auto Call(std::string_view name, const nlohmann::ordered_json &arguments)
        -> nesso::cli::McpToolOutcome override
    {
        if (!arguments.is_object())
        {
            std::abort();
        }
        const std::string text = arguments.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
        if (name == "bad")
        {
            return {.rows = {text, "line\nbreak \xFF"}, .is_error = true};
        }
        return {.rows = {text}, .is_error = false};
    }

  private:
    std::vector<nesso::cli::McpToolSpec> tools_;
};

auto Session(std::string_view input) -> std::string
{
    StubHost host;
    nesso::cli::McpServer server{host, "fuzz"};
    std::istringstream in{std::string{input}};
    std::ostringstream out;
    std::ostringstream err;
    if (nesso::cli::Serve(in, out, err, server, MAX_LINE_BYTES) != 0 || !err.str().empty())
    {
        std::abort();
    }
    return out.str();
}

// Aborts unless `output` is whole JSON-RPC response lines: one object each, an
// id that is null, a string, or an integer, and one of result or error.
void CheckResponses(const std::string &output)
{
    if (!output.empty() && output.back() != '\n')
    {
        std::abort();
    }
    std::istringstream lines{output};
    for (std::string line; std::getline(lines, line);)
    {
        const nlohmann::json response = nlohmann::json::parse(line, nullptr, false);
        if (!response.is_object() || response.value("jsonrpc", "") != "2.0" || !response.contains("id"))
        {
            std::abort();
        }
        const nlohmann::json &id = response["id"];
        if (!id.is_null() && !id.is_string() && !id.is_number_integer())
        {
            std::abort();
        }
        if (response.contains("result") == response.contains("error"))
        {
            std::abort();
        }
        if (response.contains("error") && !response["error"]["code"].is_number_integer())
        {
            std::abort();
        }
    }
}

} // namespace

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) -> int
{
    std::string_view bytes{reinterpret_cast<const char *>(data), size};
    // A leading '1' starts the session with a valid initialize, so tools/list
    // and tools/call are reachable. The byte is not part of the input.
    std::string input;
    if (!bytes.empty() && bytes.front() == '1')
    {
        input = std::string{INITIALIZE};
    }
    if (!bytes.empty())
    {
        bytes.remove_prefix(1);
    }
    input.append(bytes);

    const std::string first = Session(input);
    CheckResponses(first);
    if (Session(input) != first)
    {
        std::abort();
    }
    return 0;
}

// libFuzzer supplies main. The AFL++ CI job keeps this file-input entry point.
#ifndef NESSO_LIBFUZZER
auto main(int argc, char *argv[]) -> int
{
    if (argc < 2)
    {
        return 1;
    }

    try
    {
        std::ifstream in(argv[1], std::ios::binary);
        if (!in)
        {
            return 0;
        }
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
    }
    catch (const std::exception &)
    {
        return 1;
    }
}
#endif

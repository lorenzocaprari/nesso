// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_MCP_PROTOCOL_HPP
#define NESSO_MCP_PROTOCOL_HPP

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nesso::cli
{

/// Newest MCP revision the server speaks, and the one it answers with when a
/// client asks for a revision it does not know.
inline constexpr std::string_view MCP_LATEST_PROTOCOL = "2025-11-25";

/// JSON-RPC error codes the server sends.
inline constexpr int JSONRPC_PARSE_ERROR = -32700;
inline constexpr int JSONRPC_INVALID_REQUEST = -32600;
inline constexpr int JSONRPC_METHOD_NOT_FOUND = -32601;
inline constexpr int JSONRPC_INVALID_PARAMS = -32602;

/// One tool the host offers. `input_schema` is the JSON text of its
/// `inputSchema`, written in the key order `tools/list` repeats.
struct McpToolSpec
{
    std::string name;
    std::string description;
    std::string input_schema;
};

/// What a tool call returns. Each row is one text block of the result.
/// `is_error` marks a failure of the tool itself, not of the protocol.
struct McpToolOutcome
{
    std::vector<std::string> rows;
    bool is_error = false;
};

/// The tools behind `tools/list` and `tools/call`. The protocol layer does not
/// know what they do, so it can be tested and fuzzed without a model.
class McpToolHost
{
  public:
    McpToolHost(const McpToolHost &) = delete;
    auto operator=(const McpToolHost &) -> McpToolHost & = delete;
    McpToolHost(McpToolHost &&) = delete;
    auto operator=(McpToolHost &&) -> McpToolHost & = delete;
    virtual ~McpToolHost() = default;

    /// The tools in the order `tools/list` returns them.
    [[nodiscard]] virtual auto Tools() const -> const std::vector<McpToolSpec> & = 0;

    /// Runs the tool `name`, which `Tools()` lists, with `arguments`, always a
    /// JSON object. The client's value can be nested very deeply: read it, and
    /// never copy or dump it, which recurse. Bad arguments are an outcome with `is_error`, not a throw.
    [[nodiscard]] virtual auto Call(std::string_view name, const nlohmann::json &arguments) -> McpToolOutcome = 0;

    /// The `instructions` of the `initialize` result: when to use these tools.
    /// Empty leaves the field out.
    [[nodiscard]] virtual auto Instructions() const -> std::string_view { return {}; }

  protected:
    McpToolHost() = default;
};

/// One MCP session over stdio: JSON-RPC 2.0 lines in, JSON-RPC lines out.
/// Spec revision 2025-11-25 with 2025-06-18 as the older revision. Only tools.
class McpServer
{
  public:
    /// `version` is the `serverInfo.version`. `host` must outlive the server.
    McpServer(McpToolHost &host, std::string version);

    /// Handles one message, with no trailing newline. Returns the line to send
    /// back, or nothing for a notification or a client response. The line has
    /// no raw newline in it.
    [[nodiscard]] auto Handle(std::string_view message) -> std::optional<std::string>;

  private:
    McpToolHost *host_;
    std::string version_;
    bool initialized_ = false;
};

/// A JSON-RPC error response line with a null id.
[[nodiscard]] auto McpErrorLine(int code, std::string_view message) -> std::string;

} // namespace nesso::cli

#endif // NESSO_MCP_PROTOCOL_HPP

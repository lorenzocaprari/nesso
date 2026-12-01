// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/mcp_protocol.hpp>

#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <array>
#include <exception>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::cli
{

using Json = nlohmann::ordered_json;

constexpr std::array<std::string_view, 2> SUPPORTED_PROTOCOLS = {"2025-11-25", "2025-06-18"};

// Invalid UTF-8 becomes U+FFFD. dump() with no indent never writes a raw
// newline, so a message stays one line.
static auto Dump(const Json &value) -> std::string
{
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
}

static auto ErrorResponse(const Json &request_id, int code, std::string_view message) -> std::string
{
    Json error = Json::object();
    error["code"] = code;
    error["message"] = std::string{message};
    Json response = Json::object();
    response["jsonrpc"] = "2.0";
    response["id"] = request_id;
    response["error"] = std::move(error);
    return Dump(response);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the id is read-only and the result is moved in.
static auto ResultResponse(const Json &request_id, Json result) -> std::string
{
    Json response = Json::object();
    response["jsonrpc"] = "2.0";
    response["id"] = request_id;
    response["result"] = std::move(result);
    return Dump(response);
}

static auto NegotiatedProtocol(std::string_view requested) -> std::string_view
{
    for (const std::string_view supported : SUPPORTED_PROTOCOLS)
    {
        if (requested == supported)
        {
            return supported;
        }
    }
    return MCP_LATEST_PROTOCOL;
}

static auto InitializeResult(std::string_view protocol, const std::string &version) -> Json
{
    Json tools = Json::object();
    tools["listChanged"] = false;
    Json capabilities = Json::object();
    capabilities["tools"] = std::move(tools);
    Json server = Json::object();
    server["name"] = "nesso";
    server["version"] = version;
    Json result = Json::object();
    result["protocolVersion"] = std::string{protocol};
    result["capabilities"] = std::move(capabilities);
    result["serverInfo"] = std::move(server);
    return result;
}

static auto ToolJson(const McpToolSpec &spec) -> Json
{
    Json schema = Json::parse(spec.input_schema, nullptr, false);
    if (schema.is_discarded())
    {
        schema = Json::object();
    }
    // Every tool reads local files and changes nothing.
    Json annotations = Json::object();
    annotations["readOnlyHint"] = true;
    annotations["destructiveHint"] = false;
    annotations["idempotentHint"] = true;
    annotations["openWorldHint"] = false;
    Json tool = Json::object();
    tool["name"] = spec.name;
    tool["title"] = spec.title;
    tool["description"] = spec.description;
    tool["inputSchema"] = std::move(schema);
    tool["annotations"] = std::move(annotations);
    return tool;
}

static auto CallResult(const McpToolOutcome &outcome) -> Json
{
    Json content = Json::array();
    for (const std::string &row : outcome.rows)
    {
        Json block = Json::object();
        block["type"] = "text";
        block["text"] = row;
        content.push_back(std::move(block));
    }
    Json result = Json::object();
    result["content"] = std::move(content);
    result["isError"] = outcome.is_error;
    return result;
}

static auto StringMember(const Json &object, std::string_view key) -> const std::string *
{
    if (!object.is_object())
    {
        return nullptr;
    }
    const auto member = object.find(key);
    if (member == object.end() || !member->is_string())
    {
        return nullptr;
    }
    return member->get_ptr<const std::string *>();
}

namespace
{
// A message that passed the envelope checks. `params` points into the message
// or at an empty object.
struct Request
{
    Json id;
    bool notification = false;
    const std::string *method = nullptr;
    const Json *params = nullptr;
};
} // namespace

// The line to send back for a message that is not a usable request. Nothing
// to send, as for a response from the client, is an empty optional.
using Rejection = std::optional<std::string>;

static auto ReadRequest(const Json &message) -> std::expected<Request, Rejection>
{
    if (message.is_discarded())
    {
        return std::unexpected(McpErrorLine(JSONRPC_PARSE_ERROR, "parse error"));
    }
    if (!message.is_object())
    {
        return std::unexpected(McpErrorLine(JSONRPC_INVALID_REQUEST, "a message must be one JSON object"));
    }
    Request request;
    const auto id_member = message.find("id");
    request.notification = id_member == message.end();
    if (!request.notification)
    {
        if (!id_member->is_string() && !id_member->is_number_integer())
        {
            return std::unexpected(McpErrorLine(JSONRPC_INVALID_REQUEST, "id must be a string or an integer"));
        }
        request.id = *id_member;
    }
    const std::string *jsonrpc = StringMember(message, "jsonrpc");
    if (jsonrpc == nullptr || *jsonrpc != "2.0")
    {
        return std::unexpected(ErrorResponse(request.id, JSONRPC_INVALID_REQUEST, "jsonrpc must be \"2.0\""));
    }
    request.method = StringMember(message, "method");
    if (request.method == nullptr)
    {
        // A response to a request the server never sends.
        if (message.contains("result") || message.contains("error"))
        {
            return std::unexpected(std::nullopt);
        }
        return std::unexpected(ErrorResponse(request.id, JSONRPC_INVALID_REQUEST, "method must be a string"));
    }
    static const Json NO_PARAMS = Json::object();
    const auto params = message.find("params");
    request.params = params == message.end() ? &NO_PARAMS : &*params;
    return request;
}

static auto InitializeReply(const Request &request, const std::string &version, bool &initialized) -> std::string
{
    if (initialized)
    {
        return ErrorResponse(request.id, JSONRPC_INVALID_REQUEST, "already initialized");
    }
    const std::string *requested = StringMember(*request.params, "protocolVersion");
    if (requested == nullptr)
    {
        return ErrorResponse(request.id, JSONRPC_INVALID_PARAMS, "initialize needs params.protocolVersion");
    }
    initialized = true;
    return ResultResponse(request.id, InitializeResult(NegotiatedProtocol(*requested), version));
}

static auto ToolsListReply(const Request &request, const McpToolHost &host) -> std::string
{
    Json tools = Json::array();
    for (const McpToolSpec &spec : host.Tools())
    {
        tools.push_back(ToolJson(spec));
    }
    Json result = Json::object();
    result["tools"] = std::move(tools);
    return ResultResponse(request.id, std::move(result));
}

static auto ToolsCallReply(const Request &request, McpToolHost &host) -> std::string
{
    const std::string *name = StringMember(*request.params, "name");
    if (name == nullptr)
    {
        return ErrorResponse(request.id, JSONRPC_INVALID_PARAMS, "tools/call needs params.name");
    }
    const auto arguments_member = request.params->find("arguments");
    Json arguments = Json::object();
    if (arguments_member != request.params->end())
    {
        if (!arguments_member->is_object())
        {
            return ErrorResponse(request.id, JSONRPC_INVALID_PARAMS, "params.arguments must be an object");
        }
        arguments = *arguments_member;
    }
    const std::vector<McpToolSpec> &tools = host.Tools();
    if (std::ranges::none_of(tools, [name](const McpToolSpec &spec) -> bool { return spec.name == *name; }))
    {
        return ErrorResponse(request.id, JSONRPC_INVALID_PARAMS, "unknown tool: " + *name);
    }
    McpToolOutcome outcome;
    try
    {
        outcome = host.Call(*name, arguments);
    }
    catch (const std::exception &error)
    {
        outcome = McpToolOutcome{.rows = {std::string{"Error: "} + error.what()}, .is_error = true};
    }
    return ResultResponse(request.id, CallResult(outcome));
}

McpServer::McpServer(McpToolHost &host, std::string version) : host_(&host), version_(std::move(version)) {}

auto McpErrorLine(int code, std::string_view message) -> std::string
{
    return ErrorResponse(Json(nullptr), code, message);
}

auto McpServer::Handle(std::string_view message) -> std::optional<std::string>
{
    // The request points into the parsed message, which must outlive it.
    const Json parsed = Json::parse(message, nullptr, false);
    const auto request = ReadRequest(parsed);
    if (!request)
    {
        return request.error();
    }
    // Notifications, notifications/initialized among them, get no reply.
    if (request->notification)
    {
        return std::nullopt;
    }

    const std::string &method = *request->method;
    if (method == "ping")
    {
        return ResultResponse(request->id, Json::object());
    }
    if (method == "initialize")
    {
        return InitializeReply(*request, version_, initialized_);
    }
    if (method != "tools/list" && method != "tools/call")
    {
        return ErrorResponse(request->id, JSONRPC_METHOD_NOT_FOUND, "method not found: " + method);
    }
    if (!initialized_)
    {
        return ErrorResponse(request->id, JSONRPC_INVALID_REQUEST, "server not initialized");
    }
    return method == "tools/list" ? ToolsListReply(*request, *host_) : ToolsCallReply(*request, *host_);
}

} // namespace nesso::cli

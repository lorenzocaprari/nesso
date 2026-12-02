// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/mcp_protocol.hpp>
#include <cli/mcp_serve.hpp>

#include <cstddef>
#include <istream>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

namespace nesso::cli
{

// Writes one response line. False when the stream failed.
static auto Send(std::ostream &out, std::string_view line) -> bool
{
    out << line << '\n';
    out.flush();
    return static_cast<bool>(out);
}

// Answers one message line. False when the answer could not be written.
static auto Answer(std::string &line, std::ostream &out, McpServer &server) -> bool
{
    if (!line.empty() && line.back() == '\r')
    {
        line.pop_back();
    }
    if (line.empty())
    {
        return true;
    }
    const std::optional<std::string> response = server.Handle(line);
    return !response || Send(out, *response);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the streams are told apart by direction, in the header.
auto Serve(std::istream &input, std::ostream &output, std::ostream &errors, McpServer &server,
           std::size_t max_line_bytes) -> int
{
    std::string line;
    bool skipping = false;
    char byte = 0;
    while (input.get(byte))
    {
        if (byte == '\n')
        {
            const bool written = skipping || Answer(line, output, server);
            line.clear();
            skipping = false;
            if (!written)
            {
                errors << "Error: failed to write to stdout\n";
                return 2;
            }
            continue;
        }
        if (skipping)
        {
            continue;
        }
        if (line.size() >= max_line_bytes)
        {
            line.clear();
            skipping = true;
            if (!Send(output, McpErrorLine(JSONRPC_INVALID_REQUEST, "message line is too long")))
            {
                errors << "Error: failed to write to stdout\n";
                return 2;
            }
            continue;
        }
        line.push_back(byte);
    }
    if (input.bad())
    {
        errors << "Error: failed to read from stdin\n";
        return 2;
    }
    // The last message may lack its newline.
    if (!skipping && !Answer(line, output, server))
    {
        errors << "Error: failed to write to stdout\n";
        return 2;
    }
    return 0;
}

} // namespace nesso::cli

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_MCP_SERVE_HPP
#define NESSO_MCP_SERVE_HPP

#include <cli/mcp_protocol.hpp>

#include <cstddef>
#include <iosfwd>

namespace nesso::cli
{

/// Longest message line the server reads. A longer line gets one error
/// response and is skipped up to its newline.
inline constexpr std::size_t MCP_MAX_LINE_BYTES = std::size_t{8} * 1024 * 1024;

/// Serves `server` until `input` ends: one message per `\n`-terminated line in, one
/// response line out, flushed at once. A trailing `\r` and blank lines are
/// ignored. Diagnostics go to `errors`, never to `output`.
///
/// Returns 0 when `input` ends cleanly. Returns 2 when reading `input` or writing
/// `output` fails.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the streams are told apart by direction.
[[nodiscard]] auto Serve(std::istream &input, std::ostream &output, std::ostream &errors, McpServer &server,
                         std::size_t max_line_bytes = MCP_MAX_LINE_BYTES) -> int;

} // namespace nesso::cli

#endif // NESSO_MCP_SERVE_HPP

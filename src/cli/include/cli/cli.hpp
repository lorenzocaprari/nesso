// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_CLI_HPP
#define NESSO_CLI_HPP

#include <cli/grep_session.hpp>
#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>
#include <nesso/overview.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace nesso::cli
{

/// Most hits `--trace` follows.
inline constexpr std::size_t MAX_TRACE_HITS = 1000;

/// A `grep` request and the CLI choice of provisional output.
struct GrepCommand
{
    GrepRequest request;
    /// `--provisional` (true), `--no-provisional` (false), or neither.
    std::optional<bool> provisional;
    /// `Masked` with `--privacy` and no `--reveal-values`.
    ValueDisplay values = ValueDisplay::Shown;
};

/// A `search` request and how its rows print values.
struct SearchCommand
{
    SearchRequest request;
    /// `Masked` with `--privacy` and no `--reveal-values`.
    ValueDisplay values = ValueDisplay::Shown;
};

/// An `overview` request and the CLI choice of JSON Lines output.
struct OverviewCommand
{
    OverviewRequest request;
    bool json = false;
    /// `Masked` with `--privacy` and no `--reveal-values`.
    ValueDisplay values = ValueDisplay::Shown;
};

/// `mcp`: serve MCP over stdin and stdout. Takes no input files and no query.
struct McpCommand
{
    /// The `privacy` of a tool call that does not pass it. `--no-privacy` makes it false.
    bool privacy = true;
    /// `--session-memory`: the bound on what `grep` keeps between calls. 0 keeps nothing.
    std::uint64_t session_memory = DEFAULT_SESSION_MEMORY_BYTES;
};

/// Runs one request through the facade and renders the outcome. Returns the
/// process exit code.
[[nodiscard]] auto Execute(const Nesso &nesso, const GrepCommand &command) -> int;
[[nodiscard]] auto Execute(const Nesso &nesso, const IndexRequest &request) -> int;
[[nodiscard]] auto Execute(const Nesso &nesso, const SearchCommand &command) -> int;
/// Does not use `nesso`, so no model is loaded.
[[nodiscard]] auto Execute(const Nesso &nesso, const OverviewCommand &command) -> int;
/// Reads JSON-RPC lines from stdin until it ends and writes only JSON-RPC lines
/// to stdout. Returns 0 when stdin ends, 2 on a read or write failure. The model
/// loads on the first tool call that needs it.
[[nodiscard]] auto Execute(const Nesso &nesso, const McpCommand &command) -> int;

} // namespace nesso::cli

#endif // NESSO_CLI_HPP

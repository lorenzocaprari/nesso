// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_MCP_TOOLS_HPP
#define NESSO_MCP_TOOLS_HPP

#include <cli/grep_session.hpp>
#include <cli/mcp_protocol.hpp>
#include <cli/mcp_render.hpp>
#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <string_view>
#include <vector>

namespace nesso::cli
{

/// Most rows `top_k` can ask a tool call for. The schemas say the same number.
inline constexpr std::size_t MAX_TOOL_TOP_K = 1000;

/// `top_k` of an `overview` call that does not pass it. The command's `-k`
/// default stays `DEFAULT_OVERVIEW_TOP_K`.
inline constexpr std::size_t DEFAULT_TOOL_OVERVIEW_TOP_K = 10;

/// The `instructions` of the `initialize` result (ADR 0027): when an agent
/// should use these tools and when its own file tools are the better choice.
/// A client may resend it with every request, so a test keeps it at most
/// `MAX_MCP_INSTRUCTIONS_BYTES`.
inline constexpr std::string_view MCP_INSTRUCTIONS =
    "Use grep first when looking for log lines by meaning, an error description, or an id across large logs; it "
    "ranks lines and returns few bytes. Use search to repeat questions on the same files. Use overview to see what "
    "kinds of lines a log holds. Built-in tools are better for an exact count, a regular expression, or reading "
    "lines around a known line number.";
inline constexpr std::size_t MAX_MCP_INSTRUCTIONS_BYTES = 400;

/// `max_bytes` of an `overview` call: the default and the accepted range.
inline constexpr std::size_t DEFAULT_OVERVIEW_MAX_BYTES = 8192;
inline constexpr std::size_t MIN_OVERVIEW_MAX_BYTES = 512;
inline constexpr std::size_t MAX_OVERVIEW_MAX_BYTES = 65536;

/// The tools `overview`, `grep`, and `search`, in that order. Each wraps the
/// command of the same name. `grep` and `search` return one text block of
/// `RenderCompactRows`, or with `format: json` the command's `--json` rows,
/// one text block per row. `overview` returns one text block, the
/// compact object of `RenderOverviewJson` (record `overview`), capped at
/// `max_bytes`. They read local files and write nothing: there is no `index`
/// tool, so a corpus for `search` comes from `nesso index`.
///
/// Argument names are the flag names with `_` for `-`. A bad argument is an
/// error outcome, not a throw, and so is any key a tool does not list, such as
/// `host` or `reveal_values`, which only the commands take. `grep` and `search`
/// take `trace`, `service`, and `level` as one value each, the same slots as
/// the command filters. Identical message text is one row unless `group` is
/// set. The `-` input of the commands is refused, because stdin
/// carries the protocol.
///
/// Each tool also takes `privacy` (default: the host's `privacy_default`).
/// With privacy on, rows print as `ValueDisplay::Masked`.
class NessoToolHost final : public McpToolHost
{
  public:
    /// `nesso` must outlive the host. `privacy_default` is the `privacy` of a
    /// call that does not pass it (false with `nesso mcp --no-privacy`).
    /// `session` bounds what `grep` keeps between calls (ADR 0026).
    explicit NessoToolHost(const Nesso &nesso, bool privacy_default = true, GrepSessionOptions session = {});

    [[nodiscard]] auto Tools() const -> const std::vector<McpToolSpec> & override;
    [[nodiscard]] auto Call(std::string_view name, const nlohmann::json &arguments) -> McpToolOutcome override;
    [[nodiscard]] auto Instructions() const -> std::string_view override { return MCP_INSTRUCTIONS; }

    /// The `grep` session, for tests.
    [[nodiscard]] auto Session() const noexcept -> const GrepSession & { return session_; }

  private:
    const Nesso *nesso_;
    std::vector<McpToolSpec> tools_;
    bool privacy_default_;
    GrepSession session_;
};

// Exposed for tests, not part of the API.
namespace detail
{
/// The outcome of a failed command. No match is a result with its reason, input with no kept line is a failure
/// with its reason, and any other error is a failure.
/// A `FormatStaleSource` line for each source in `error.stale_sources` follows the reason.
[[nodiscard]] auto OutcomeFromError(const Error &error) -> McpToolOutcome;

/// `Text`: one block, `RenderCompactRows(results, group, values)`. `Json`: one block per `--json` row of
/// `results`. With no match, the one block is the reason. Not an error. A `FormatStaleSource` line for each
/// source in `results.stale_sources` ends the text block or the reason, or with `Json` is one more block after
/// the rows, so a caller sees that those rows show indexed text.
[[nodiscard]] auto OutcomeFromResults(const TextResults &results, ResultFormat format, bool group, ValueDisplay values)
    -> McpToolOutcome;
} // namespace detail

} // namespace nesso::cli

#endif // NESSO_MCP_TOOLS_HPP

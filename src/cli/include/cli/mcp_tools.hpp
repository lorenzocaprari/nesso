// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_MCP_TOOLS_HPP
#define NESSO_MCP_TOOLS_HPP

#include <cli/mcp_protocol.hpp>
#include <nesso/nesso.hpp>

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <string_view>
#include <vector>

namespace nesso::cli
{

/// Most rows `top_k` can ask a tool call for. The schemas say the same number.
inline constexpr std::size_t MAX_TOOL_TOP_K = 1000;

/// The tools `overview`, `grep`, and `search`, in that order. Each wraps the
/// command of the same name and returns its `--json` rows, one text block per
/// row. They read local files and write nothing: there is no `index` tool, so
/// a corpus for `search` comes from `nesso index`.
///
/// Argument names are the flag names with `_` for `-`. A bad argument is an
/// error outcome, not a throw. The `-` input of the commands is refused,
/// because stdin carries the protocol.
class NessoToolHost final : public McpToolHost
{
  public:
    /// `nesso` must outlive the host.
    explicit NessoToolHost(const Nesso &nesso);

    [[nodiscard]] auto Tools() const -> const std::vector<McpToolSpec> & override;
    [[nodiscard]] auto Call(std::string_view name, const nlohmann::json &arguments) -> McpToolOutcome override;

  private:
    const Nesso *nesso_;
    std::vector<McpToolSpec> tools_;
};

// Exposed for tests, not part of the API.
namespace detail
{
/// The outcome of a failed command. No match is a result with its reason, input with no kept line is a failure
/// with its reason, and any other error is a failure.
[[nodiscard]] auto OutcomeFromError(const Error &error) -> McpToolOutcome;

/// One text block per `--json` row of `results`, or the reason when there is none. Not an error.
[[nodiscard]] auto OutcomeFromResults(const TextResults &results) -> McpToolOutcome;
} // namespace detail

} // namespace nesso::cli

#endif // NESSO_MCP_TOOLS_HPP

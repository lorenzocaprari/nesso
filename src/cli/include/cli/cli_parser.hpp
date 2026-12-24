// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_CLI_PARSER_HPP
#define NESSO_CLI_PARSER_HPP

#include <cli/cli.hpp>
#include <nesso/nesso.hpp>

#include <expected>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nesso::cli
{

using Request = std::variant<GrepCommand, IndexRequest, SearchCommand, OverviewCommand, McpCommand>;

struct ParsedCommand
{
    Config config;
    Request request;
};

/// Parses argv into one request. The error is the process exit code when no
/// command should run: help and version yield 0, and a usage error yields 2
/// after printing CLI11's diagnostic.
[[nodiscard]] auto ParseCommandLine(int argc, char **argv) -> std::expected<ParsedCommand, int>;

/// `ParseCommandLine` with the terminal test given: `stdin_is_terminal` says
/// whether stdin is a terminal. `grep` and `index` with no input file read
/// stdin (`-`) when it is not one, and exit 2 when it is (ADR 0009, implicit
/// stdin). The two-argument form asks `isatty` on stdin.
[[nodiscard]] auto ParseCommandLine(int argc, char **argv, bool stdin_is_terminal) -> std::expected<ParsedCommand, int>;

/// Every option `grep` or `index` accepts: the long name, or the name of a
/// positional. `--help` is left out. Empty for any other subcommand.
[[nodiscard]] auto SubcommandOptionNames(std::string_view subcommand) -> std::vector<std::string>;

} // namespace nesso::cli

#endif // NESSO_CLI_PARSER_HPP

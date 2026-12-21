// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_CLI_MESSAGES_HPP
#define NESSO_CLI_MESSAGES_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nesso::cli
{

/// Why a FILE argument of `grep`, `index` or `search` cannot be read.
enum class InputProblem : std::uint8_t
{
    None,       ///< `-`, a readable regular file, or a directory.
    Missing,    ///< Nothing exists at the path.
    NotRegular, ///< Something exists that is neither a regular file nor a directory, such as a FIFO.
    Unreadable, ///< A regular file this process may not read.
};

/// Classifies one FILE argument. Follows symbolic links.
[[nodiscard]] auto ClassifyInput(const std::string &path) -> InputProblem;

/// `<path>: <reason>` for a problem other than `InputProblem::None`.
[[nodiscard]] auto InputProblemMessage(std::string_view path, InputProblem problem) -> std::string;

/// True when an argument after the rejected one names an input that exists: the usual sign of a query
/// of several words typed without quotes, such as `nesso grep disk is full app.log`.
[[nodiscard]] auto ShouldHintQuoting(std::span<const InputProblem> later) -> bool;

/// The line printed when `ShouldHintQuoting` holds.
inline constexpr std::string_view QUOTE_HINT =
    R"(If the query has several words, quote it: nesso grep "disk is full" app.log)";

/// The line printed when an unknown command word is followed by an input that exists, as in
/// `nesso "disk is full" app.log`. Nesso does not run such a call as `grep`.
inline constexpr std::string_view COMMAND_FIRST_HINT =
    R"(To search files, put the command first: nesso grep "disk is full" app.log)";

/// The first argument after the program name that is not an option, which is where a command must be.
/// Every option `nesso` takes before its command is a flag, so no option consumes the next argument.
/// `-` alone is not an option. Empty when there is no such argument, and when `--` comes first: the
/// parser never reads an argument after `--` as a command.
[[nodiscard]] auto CommandWord(std::span<char *const> args) -> std::optional<std::string>;

/// Optimal string alignment distance between two words, ignoring ASCII case: the number of inserted,
/// deleted or substituted characters and swapped neighbours that turn one into the other.
[[nodiscard]] auto CommandDistance(std::string_view typed, std::string_view command) -> std::size_t;

/// The commands closest to `typed`, in the order of `commands`, when they are close enough to be a
/// typing mistake: a distance of at most a third of the longer word, and at least 1. Several commands
/// at the same distance are all returned. Empty when none is close enough.
[[nodiscard]] auto ClosestCommands(std::string_view typed, std::span<const std::string> commands)
    -> std::vector<std::string>;

/// The lines printed, without the closing "Run with --help" line, when `typed` is not a command.
/// `names_input` says that a later argument names an input that exists; it adds `COMMAND_FIRST_HINT`
/// when no command is close to `typed`.
[[nodiscard]] auto UnknownCommandMessage(std::string_view typed, std::span<const std::string> commands,
                                         bool names_input) -> std::string;

/// The line printed, without the closing "Run with --help" line, when no command is given.
[[nodiscard]] auto MissingCommandMessage(std::span<const std::string> commands) -> std::string;

} // namespace nesso::cli

#endif // NESSO_CLI_MESSAGES_HPP

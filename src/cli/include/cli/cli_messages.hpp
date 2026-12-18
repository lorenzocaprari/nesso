// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_CLI_MESSAGES_HPP
#define NESSO_CLI_MESSAGES_HPP

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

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

} // namespace nesso::cli

#endif // NESSO_CLI_MESSAGES_HPP

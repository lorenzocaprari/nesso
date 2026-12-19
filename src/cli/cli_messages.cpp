// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/cli_messages.hpp>

#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nesso::cli
{

auto ClassifyInput(const std::string &path) -> InputProblem
{
    if (path == "-")
    {
        return InputProblem::None;
    }
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(path, error);
    if (!std::filesystem::exists(status))
    {
        return InputProblem::Missing;
    }
    if (std::filesystem::is_directory(status))
    {
        return InputProblem::None;
    }
    if (!std::filesystem::is_regular_file(status))
    {
        return InputProblem::NotRegular;
    }
    return ::access(path.c_str(), R_OK) == 0 ? InputProblem::None : InputProblem::Unreadable;
}

auto InputProblemMessage(std::string_view path, InputProblem problem) -> std::string
{
    std::string message{path};
    switch (problem)
    {
    case InputProblem::Missing:
        message += ": no such file or directory";
        break;
    case InputProblem::NotRegular:
        message += ": not a regular file or a directory";
        break;
    case InputProblem::Unreadable:
        message += ": permission denied";
        break;
    case InputProblem::None:
        break;
    }
    return message;
}

auto ShouldHintQuoting(std::span<const InputProblem> later) -> bool
{
    return std::ranges::any_of(later, [](InputProblem problem) -> bool { return problem == InputProblem::None; });
}

auto CommandWord(std::span<char *const> args) -> std::optional<std::string>
{
    for (const char *arg : args.subspan(std::min<std::size_t>(1, args.size())))
    {
        const std::string_view text{arg};
        if (text == "--")
        {
            return std::nullopt;
        }
        if (text == "-" || !text.starts_with('-'))
        {
            return std::string{text};
        }
    }
    return std::nullopt;
}

static auto LowerAscii(char letter) -> char
{
    return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
}

auto CommandDistance(std::string_view typed, std::string_view command) -> std::size_t
{
    // Three rows of the optimal string alignment table: two rows back, the previous row and this row.
    const std::size_t width = command.size() + 1;
    std::vector<std::size_t> before(width);
    std::vector<std::size_t> previous(width);
    std::vector<std::size_t> current(width);
    for (std::size_t col = 0; col < width; ++col)
    {
        previous[col] = col;
    }
    for (std::size_t row = 1; row <= typed.size(); ++row)
    {
        current[0] = row;
        const char letter = LowerAscii(typed[row - 1]);
        for (std::size_t col = 1; col < width; ++col)
        {
            const char other = LowerAscii(command[col - 1]);
            const std::size_t cost = letter == other ? 0 : 1;
            std::size_t best = std::min({previous[col] + 1, current[col - 1] + 1, previous[col - 1] + cost});
            if (row > 1 && col > 1 && letter == LowerAscii(command[col - 2]) && LowerAscii(typed[row - 2]) == other)
            {
                best = std::min(best, before[col - 2] + 1);
            }
            current[col] = best;
        }
        std::swap(before, previous);
        std::swap(previous, current);
    }
    return previous[command.size()];
}

auto ClosestCommands(std::string_view typed, std::span<const std::string> commands) -> std::vector<std::string>
{
    std::vector<std::string> closest;
    std::size_t best = 0;
    for (const std::string &command : commands)
    {
        const std::size_t distance = CommandDistance(typed, command);
        const std::size_t allowed = std::max<std::size_t>(1, std::max(typed.size(), command.size()) / 3);
        if (distance > allowed || (!closest.empty() && distance > best))
        {
            continue;
        }
        if (closest.empty() || distance < best)
        {
            closest.clear();
            best = distance;
        }
        closest.push_back(command);
    }
    return closest;
}

static auto QuotedList(std::span<const std::string> words, std::string_view last_joiner) -> std::string
{
    std::string text;
    for (std::size_t at_word = 0; at_word < words.size(); ++at_word)
    {
        if (at_word > 0)
        {
            text += at_word + 1 == words.size() ? last_joiner : ", ";
        }
        text += '"' + words[at_word] + '"';
    }
    return text;
}

static auto CommandList(std::span<const std::string> commands) -> std::string
{
    std::string text;
    for (const std::string &command : commands)
    {
        text += text.empty() ? "" : ", ";
        text += command;
    }
    return text;
}

auto UnknownCommandMessage(std::string_view typed, std::span<const std::string> commands, bool names_input)
    -> std::string
{
    std::string message = "Unknown command \"" + std::string{typed} + "\".";
    const std::vector<std::string> closest = ClosestCommands(typed, commands);
    if (!closest.empty())
    {
        message += " Did you mean " + QuotedList(closest, " or ") + "?";
    }
    message += "\nCommands: " + CommandList(commands) + '\n';
    if (closest.empty() && names_input)
    {
        message += std::string{COMMAND_FIRST_HINT} + '\n';
    }
    return message;
}

auto MissingCommandMessage(std::span<const std::string> commands) -> std::string
{
    return "A command is required. Commands: " + CommandList(commands) + '\n';
}

} // namespace nesso::cli

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/cli_messages.hpp>

#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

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

} // namespace nesso::cli

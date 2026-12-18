// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/cli_messages.hpp>

#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace
{

using nesso::cli::InputProblem;

// A fresh directory under the system temp directory, removed at the end of the test.
class ScratchDir
{
  public:
    ScratchDir() : path_(std::filesystem::temp_directory_path() / ("nesso_cli_messages_" + std::to_string(::getpid())))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    ScratchDir(const ScratchDir &) = delete;
    auto operator=(const ScratchDir &) -> ScratchDir & = delete;
    ScratchDir(ScratchDir &&) = delete;
    auto operator=(ScratchDir &&) -> ScratchDir & = delete;
    ~ScratchDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] auto File(const std::string &name) const -> std::string
    {
        const std::filesystem::path file = path_ / name;
        std::ofstream{file} << "disk full\n";
        return file.string();
    }
    [[nodiscard]] auto Path(const std::string &name) const -> std::string { return (path_ / name).string(); }

  private:
    std::filesystem::path path_;
};

} // namespace

TEST_CASE("stdin, a readable file and a directory are inputs", "[cli][messages]")
{
    const ScratchDir dir;
    CHECK(nesso::cli::ClassifyInput("-") == InputProblem::None);
    CHECK(nesso::cli::ClassifyInput(dir.File("app.log")) == InputProblem::None);
    CHECK(nesso::cli::ClassifyInput(dir.Path("")) == InputProblem::None);
}

TEST_CASE("a missing path, a FIFO and an unreadable file are told apart", "[cli][messages]")
{
    const ScratchDir dir;
    CHECK(nesso::cli::ClassifyInput(dir.Path("missing.log")) == InputProblem::Missing);

    const std::string fifo = dir.Path("pipe");
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    CHECK(nesso::cli::ClassifyInput(fifo) == InputProblem::NotRegular);

    const std::string locked = dir.File("locked.log");
    std::filesystem::permissions(locked, std::filesystem::perms::none);
    if (::geteuid() == 0)
    {
        // root reads any file, so the case cannot be shown here.
        CHECK(nesso::cli::ClassifyInput(locked) == InputProblem::None);
    }
    else
    {
        CHECK(nesso::cli::ClassifyInput(locked) == InputProblem::Unreadable);
    }
}

TEST_CASE("each problem names the path and the reason", "[cli][messages]")
{
    CHECK(nesso::cli::InputProblemMessage("is", InputProblem::Missing) == "is: no such file or directory");
    CHECK(nesso::cli::InputProblemMessage("pipe", InputProblem::NotRegular) ==
          "pipe: not a regular file or a directory");
    CHECK(nesso::cli::InputProblemMessage("a.log", InputProblem::Unreadable) == "a.log: permission denied");
    CHECK(nesso::cli::InputProblemMessage("a.log", InputProblem::None) == "a.log");
}

TEST_CASE("the quoting hint needs an existing input after the rejected one", "[cli][messages]")
{
    CHECK_FALSE(nesso::cli::ShouldHintQuoting({}));
    constexpr std::array<InputProblem, 2> missing{InputProblem::Missing, InputProblem::Missing};
    CHECK_FALSE(nesso::cli::ShouldHintQuoting(missing));
    constexpr std::array<InputProblem, 2> then_file{InputProblem::Missing, InputProblem::None};
    CHECK(nesso::cli::ShouldHintQuoting(then_file));
    CHECK(nesso::cli::QUOTE_HINT.contains(R"("disk is full")"));
}

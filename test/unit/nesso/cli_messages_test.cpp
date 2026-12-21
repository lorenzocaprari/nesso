// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/cli_messages.hpp>

#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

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

namespace
{

// The commands of `nesso`, in the order its help lists them.
auto Commands() -> std::vector<std::string> { return {"grep", "index", "search", "overview", "mcp"}; }

// `CommandWord` over a command line written as words, the program name first.
auto WordOf(std::vector<std::string> words) -> std::optional<std::string>
{
    std::vector<char *> args;
    args.reserve(words.size());
    for (std::string &word : words)
    {
        args.push_back(word.data());
    }
    return nesso::cli::CommandWord(args);
}

} // namespace

TEST_CASE("the command word is the first argument that is not an option", "[cli][messages]")
{
    CHECK_FALSE(WordOf({}).has_value());
    CHECK_FALSE(WordOf({"nesso"}).has_value());
    CHECK_FALSE(WordOf({"nesso", "--verbose", "-x"}).has_value());
    CHECK(WordOf({"nesso", "serach", "q"}) == "serach");
    CHECK(WordOf({"nesso", "--verbose", "grpe", "q"}) == "grpe");
    CHECK(WordOf({"nesso", "-", "q"}) == "-");
    CHECK(WordOf({"nesso", "", "q"}) == "");
    // The parser reads nothing after `--` as a command.
    CHECK_FALSE(WordOf({"nesso", "--", "grep"}).has_value());
    CHECK(WordOf({"nesso", "disk is full", "--", "x"}) == "disk is full");
}

TEST_CASE("the distance counts edits, swapped neighbours count once and case is ignored", "[cli][messages]")
{
    using nesso::cli::CommandDistance;
    CHECK(CommandDistance("grep", "grep") == 0);
    CHECK(CommandDistance("GREP", "grep") == 0);
    CHECK(CommandDistance("", "mcp") == 3);
    CHECK(CommandDistance("mcp", "") == 3);
    CHECK(CommandDistance("serach", "search") == 1);
    CHECK(CommandDistance("mpc", "mcp") == 1);
    CHECK(CommandDistance("serch", "search") == 1);
    CHECK(CommandDistance("seearch", "search") == 1);
    CHECK(CommandDistance("sesrch", "search") == 1);
    CHECK(CommandDistance("indx", "index") == 1);
    CHECK(CommandDistance("init", "index") == 3);
    CHECK(CommandDistance("kitten", "sitting") == 3);
    // Optimal string alignment edits no substring twice, so this is 3 and not 2.
    CHECK(CommandDistance("ca", "abc") == 3);
    CHECK(CommandDistance("abc", "ca") == 3);
}

TEST_CASE("only close commands are suggested, ties in command order", "[cli][messages]")
{
    using nesso::cli::ClosestCommands;
    using Names = std::vector<std::string>;
    CHECK(ClosestCommands("serach", Commands()) == Names{"search"});
    CHECK(ClosestCommands("Grep", Commands()) == Names{"grep"});
    CHECK(ClosestCommands("ovreview", Commands()) == Names{"overview"});
    CHECK(ClosestCommands("mpc", Commands()) == Names{"mcp"});
    // One edit is always allowed, even for a short word.
    CHECK(ClosestCommands("mc", Commands()) == Names{"mcp"});
    // Two edits are too many for a four-letter command.
    CHECK(ClosestCommands("gr", Commands()).empty());
    CHECK(ClosestCommands("init", Commands()).empty());
    CHECK(ClosestCommands("store", Commands()).empty());
    CHECK(ClosestCommands("disk is full", Commands()).empty());
    CHECK(ClosestCommands("", Commands()).empty());
    // A closer command replaces farther ones found before it.
    const std::vector<std::string> spread{"abcdef", "abcxyz", "abcdez"};
    CHECK(ClosestCommands("abcdez", spread) == Names{"abcdez"});
    // Commands at the same distance are all named, in the order given.
    const std::vector<std::string> tied{"pull", "push", "pulp"};
    CHECK(ClosestCommands("pus", tied) == Names{"push"});
    CHECK(ClosestCommands("pul", tied) == Names{"pull", "pulp"});
    const std::vector<std::string> three{"abc", "abd", "abe"};
    CHECK(ClosestCommands("abx", three) == three);
}

TEST_CASE("an unknown command names the commands and the closest one", "[cli][messages]")
{
    using nesso::cli::UnknownCommandMessage;
    CHECK(UnknownCommandMessage("serach", Commands(), false) == "Unknown command \"serach\". Did you mean \"search\"?\n"
                                                                "Commands: grep, index, search, overview, mcp\n");
    CHECK(UnknownCommandMessage("init", Commands(), false) ==
          "Unknown command \"init\".\nCommands: grep, index, search, overview, mcp\n");
    // A query typed where the command goes, followed by a file that exists.
    CHECK(UnknownCommandMessage("disk is full", Commands(), true) ==
          "Unknown command \"disk is full\".\nCommands: grep, index, search, overview, mcp\n" +
              std::string{nesso::cli::COMMAND_FIRST_HINT} + '\n');
    // A suggestion wins over the hint.
    CHECK_FALSE(UnknownCommandMessage("grpe", Commands(), true).contains("put the command first"));
    const std::vector<std::string> tied{"pull", "push", "pulp"};
    const std::vector<std::string> three{"abc", "abd", "abe"};
    CHECK(UnknownCommandMessage("abx", three, false)
              .starts_with(R"(Unknown command "abx". Did you mean "abc", "abd" or "abe"?)"));
    CHECK(UnknownCommandMessage("pul", tied, false)
              .starts_with(R"(Unknown command "pul". Did you mean "pull" or "pulp"?)"));
    CHECK(nesso::cli::MissingCommandMessage(Commands()) ==
          "A command is required. Commands: grep, index, search, overview, mcp\n");
}

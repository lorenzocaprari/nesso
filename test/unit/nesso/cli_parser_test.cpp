// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/cli.hpp>
#include <cli/cli_parser.hpp>
#include <cli/grep_session.hpp>
#include <core/embedding_cache.hpp>
#include <nesso/nesso.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace
{

// Sets or clears one environment variable and restores it on scope exit.
class ScopedEnv
{
  public:
    ScopedEnv(const char *name, const char *value) : name_(name)
    {
        // NOLINTNEXTLINE(concurrency-mt-unsafe)
        if (const char *const saved = std::getenv(name); saved != nullptr)
        {
            saved_ = saved;
        }
        if (value == nullptr)
        {
            ::unsetenv(name);
        }
        else
        {
            ::setenv(name, value, 1);
        }
    }
    ScopedEnv(const ScopedEnv &) = delete;
    auto operator=(const ScopedEnv &) -> ScopedEnv & = delete;
    ScopedEnv(ScopedEnv &&) = delete;
    auto operator=(ScopedEnv &&) -> ScopedEnv & = delete;
    ~ScopedEnv()
    {
        if (saved_)
        {
            ::setenv(name_, saved_->c_str(), 1);
        }
        else
        {
            ::unsetenv(name_);
        }
    }

  private:
    const char *name_;
    std::optional<std::string> saved_;
};

auto Parse(std::initializer_list<std::string_view> arguments) -> std::expected<nesso::cli::ParsedCommand, int>
{
    std::vector<std::string> storage{"nesso"};
    storage.insert(storage.end(), arguments.begin(), arguments.end());
    std::vector<char *> argv;
    for (std::string &argument : storage)
    {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);
    return nesso::cli::ParseCommandLine(static_cast<int>(storage.size()), argv.data());
}

auto Config(std::initializer_list<std::string_view> arguments) -> nesso::Config
{
    const auto parsed = Parse(arguments);
    REQUIRE(parsed);
    return parsed->config;
}

auto Error(std::initializer_list<std::string_view> arguments) -> int
{
    const auto parsed = Parse(arguments);
    REQUIRE_FALSE(parsed);
    return parsed.error();
}

} // namespace

TEST_CASE("the cache is off unless grep or index asks for it", "[cli][cache]")
{
    const ScopedEnv cache{"NESSO_CACHE", nullptr};
    const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", nullptr};
    CHECK_FALSE(Config({"grep", "query", "-"}).cache);
    CHECK_FALSE(Config({"index", "-o", "corpus.nesso", "-"}).cache);
    CHECK(Config({"grep", "query", "-", "--cache"}).cache);
    CHECK(Config({"index", "-o", "corpus.nesso", "--cache", "-"}).cache);
    CHECK(Config({"grep", "query", "-"}).cache_max_bytes == nesso::core::DEFAULT_CACHE_MAX_BYTES);
    CHECK(Config({"grep", "query", "-"}).cache_max_bytes == 1'610'612'736ULL);
}

TEST_CASE("NESSO_CACHE=1 turns the cache on and empty leaves it off", "[cli][cache]")
{
    const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", nullptr};
    {
        const ScopedEnv cache{"NESSO_CACHE", "1"};
        CHECK(Config({"grep", "query", "-"}).cache);
        CHECK(Config({"index", "-o", "corpus.nesso", "-"}).cache);
    }
    {
        const ScopedEnv cache{"NESSO_CACHE", ""};
        CHECK_FALSE(Config({"grep", "query", "-"}).cache);
        CHECK(Config({"grep", "query", "-", "--cache"}).cache);
    }
}

TEST_CASE("a bad NESSO_CACHE value is a usage error unless --cache is given", "[cli][cache]")
{
    const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", nullptr};
    for (const char *const value : {"0", "true", "yes", "2", " 1"})
    {
        INFO(value);
        const ScopedEnv cache{"NESSO_CACHE", value};
        CHECK(Error({"grep", "query", "-"}) == 2);
        CHECK(Error({"index", "-o", "corpus.nesso", "-"}) == 2);
        CHECK(Config({"grep", "query", "-", "--cache"}).cache);
    }
}

TEST_CASE("the cache cap comes from the flag, else from NESSO_CACHE_MAX_BYTES", "[cli][cache]")
{
    const ScopedEnv cache{"NESSO_CACHE", nullptr};
    CHECK(Config({"grep", "query", "-", "--cache-max-bytes", "1000"}).cache_max_bytes == 1000);
    CHECK(Config({"index", "-o", "corpus.nesso", "--cache-max-bytes", "18446744073709551615", "-"}).cache_max_bytes ==
          UINT64_MAX);
    {
        const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", "4096"};
        CHECK(Config({"grep", "query", "-"}).cache_max_bytes == 4096);
        CHECK(Config({"grep", "query", "-", "--cache-max-bytes", "1000"}).cache_max_bytes == 1000);
    }
    {
        const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", ""};
        CHECK(Config({"grep", "query", "-"}).cache_max_bytes == nesso::core::DEFAULT_CACHE_MAX_BYTES);
    }
    for (const char *const value : {"0", "-1", "1.5", "abc", "18446744073709551616"})
    {
        INFO(value);
        const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", value};
        CHECK(Error({"grep", "query", "-"}) == 2);
        CHECK(Config({"grep", "query", "-", "--cache-max-bytes", "10"}).cache_max_bytes == 10);
    }
}

TEST_CASE("a bad --cache-max-bytes is a usage error", "[cli][cache]")
{
    const ScopedEnv cache{"NESSO_CACHE", nullptr};
    const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", nullptr};
    for (const char *const value : {"0", "-1", "1e9", "x", "18446744073709551616"})
    {
        INFO(value);
        CHECK(Error({"grep", "query", "-", "--cache-max-bytes", value}) == 2);
    }
}

TEST_CASE("search, overview, and mcp take no cache flag and ignore the cache environment", "[cli][cache]")
{
    const ScopedEnv cache{"NESSO_CACHE", "1"};
    const ScopedEnv cap{"NESSO_CACHE_MAX_BYTES", "not a number"};
    CHECK(Error({"search", "query", "-i", "/dev/null", "--cache"}) == 2);
    CHECK(Error({"overview", "-", "--cache"}) == 2);
    CHECK(Error({"mcp", "--cache"}) == 2);
    CHECK(Error({"mcp", "--cache-max-bytes", "10"}) == 2);
    const nesso::Config mcp = Config({"mcp"});
    CHECK_FALSE(mcp.cache);
    CHECK(mcp.cache_max_bytes == nesso::core::DEFAULT_CACHE_MAX_BYTES);
    CHECK_FALSE(Config({"overview", "-"}).cache);
}

TEST_CASE("grep and index list the cache flags", "[cli][cache]")
{
    for (const std::string_view subcommand : {std::string_view{"grep"}, std::string_view{"index"}})
    {
        const std::vector<std::string> names = nesso::cli::SubcommandOptionNames(subcommand);
        CHECK(std::ranges::find(names, std::string{"--cache"}) != names.end());
        CHECK(std::ranges::find(names, std::string{"--cache-max-bytes"}) != names.end());
    }
}

namespace
{

auto SessionMemory(std::initializer_list<std::string_view> arguments) -> std::uint64_t
{
    const auto parsed = Parse(arguments);
    REQUIRE(parsed);
    const auto *const mcp = std::get_if<nesso::cli::McpCommand>(&parsed->request);
    REQUIRE(mcp != nullptr);
    return mcp->session_memory;
}

} // namespace

TEST_CASE("--session-memory bounds what mcp keeps and is accepted on mcp only", "[cli][mcp]")
{
    CHECK(SessionMemory({"mcp"}) == nesso::cli::DEFAULT_SESSION_MEMORY_BYTES);
    CHECK(SessionMemory({"mcp", "--session-memory", "0"}) == 0);
    CHECK(SessionMemory({"mcp", "--session-memory", "1048576"}) == 1048576);
    CHECK(SessionMemory({"mcp", "--session-memory=18446744073709551615"}) == 18446744073709551615ULL);
    for (const char *const value : {"-1", "1e9", "x", "", "512MB", "18446744073709551616"})
    {
        INFO(value);
        CHECK(Error({"mcp", "--session-memory", value}) == 2);
    }
    CHECK(Error({"grep", "query", "-", "--session-memory", "0"}) == 2);
    CHECK(Error({"index", "-o", "corpus.nesso", "-", "--session-memory", "0"}) == 2);
    CHECK(Error({"search", "query", "-i", "/dev/null", "--session-memory", "0"}) == 2);
    CHECK(Error({"overview", "-", "--session-memory", "0"}) == 2);
}

TEST_CASE("index refuses - and a directory as its output", "[cli][index]")
{
    // The input is stdin, so only the output can be what is refused.
    CHECK(Error({"index", "-o", "-", "-"}) == 2);
    CHECK(Error({"index", "--output", "-", "-"}) == 2);
    CHECK(Error({"index", "--output=-", "-"}) == 2);
    const std::filesystem::path dir = std::filesystem::temp_directory_path();
    CHECK(Error({"index", "-o", dir.string(), "-"}) == 2);
    const auto literal = Parse({"index", "-o", "./-", "-"});
    REQUIRE(literal);
    const auto *const request = std::get_if<nesso::IndexRequest>(&literal->request);
    REQUIRE(request != nullptr);
    CHECK(request->output == "./-");
}

namespace
{

// `Parse` with the terminal test given.
auto ParseWithStdin(std::initializer_list<std::string_view> arguments, bool stdin_is_terminal)
    -> std::expected<nesso::cli::ParsedCommand, int>
{
    std::vector<std::string> storage{"nesso"};
    storage.insert(storage.end(), arguments.begin(), arguments.end());
    std::vector<char *> argv;
    for (std::string &argument : storage)
    {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);
    return nesso::cli::ParseCommandLine(static_cast<int>(storage.size()), argv.data(), stdin_is_terminal);
}

} // namespace

TEST_CASE("grep and index with no file read stdin unless it is a terminal", "[cli][stdin]")
{
    const auto grep = ParseWithStdin({"grep", "disk full"}, false);
    REQUIRE(grep);
    const auto *const grep_command = std::get_if<nesso::cli::GrepCommand>(&grep->request);
    REQUIRE(grep_command != nullptr);
    CHECK(grep_command->request.files == std::vector<std::filesystem::path>{"-"});

    const auto index = ParseWithStdin({"index", "-o", "corpus.nesso"}, false);
    REQUIRE(index);
    const auto *const index_request = std::get_if<nesso::IndexRequest>(&index->request);
    REQUIRE(index_request != nullptr);
    CHECK(index_request->files == std::vector<std::filesystem::path>{"-"});

    // A terminal has nothing to read: a usage error, as before.
    const auto on_terminal = ParseWithStdin({"grep", "disk full"}, true);
    REQUIRE_FALSE(on_terminal);
    CHECK(on_terminal.error() == 2);
    const auto index_on_terminal = ParseWithStdin({"index", "-o", "corpus.nesso"}, true);
    REQUIRE_FALSE(index_on_terminal);
    CHECK(index_on_terminal.error() == 2);

    // Named files are kept whatever stdin is.
    const auto named = ParseWithStdin({"grep", "disk full", "-"}, true);
    REQUIRE(named);
    CHECK(std::get<nesso::cli::GrepCommand>(named->request).request.files == std::vector<std::filesystem::path>{"-"});

    // index still needs -o, and grep still needs a query.
    CHECK_FALSE(ParseWithStdin({"index"}, false));
    CHECK_FALSE(ParseWithStdin({"grep"}, false));
    // overview and search are unchanged: overview needs a file, search an index.
    CHECK_FALSE(ParseWithStdin({"overview"}, false));
    CHECK_FALSE(ParseWithStdin({"search", "disk full"}, false));
}

TEST_CASE("options before the file operands do not take them", "[cli][stdin]")
{
    // The file operands are optional now, so nothing reserves them for files.
    // They must exist, so the test writes them.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "nesso-cli-parser-operands";
    std::filesystem::create_directories(dir);
    const std::string first = (dir / "a.log").string();
    const std::string second = (dir / "b.log").string();
    std::ofstream{first} << "disk full\n";
    std::ofstream{second} << "disk full\n";

    const auto level = ParseWithStdin({"grep", "disk", "--level", "error", "--level=warn", first}, true);
    REQUIRE(level);
    const auto &level_request = std::get<nesso::cli::GrepCommand>(level->request).request;
    CHECK(level_request.files == std::vector<std::filesystem::path>{first});
    CHECK(level_request.filter.level == std::vector<std::string>{"error", "warn"});

    const auto host = ParseWithStdin({"grep", "disk", "--host=node1", first, second}, true);
    REQUIRE(host);
    CHECK(std::get<nesso::cli::GrepCommand>(host->request).request.files ==
          std::vector<std::filesystem::path>{first, second});

    // --trace takes an optional hit count; a file name after it is a file.
    const auto trace = ParseWithStdin({"grep", "disk", "--mode", "lexical", "--trace", first}, true);
    REQUIRE(trace);
    const auto &trace_request = std::get<nesso::cli::GrepCommand>(trace->request).request;
    CHECK(trace_request.files == std::vector<std::filesystem::path>{first});
    CHECK(trace_request.trace == 1);
    const auto counted = ParseWithStdin({"grep", "disk", "--mode", "lexical", "--trace", "3", first}, true);
    REQUIRE(counted);
    const auto &counted_request = std::get<nesso::cli::GrepCommand>(counted->request).request;
    CHECK(counted_request.files == std::vector<std::filesystem::path>{first});
    CHECK(counted_request.trace == 3);

    std::filesystem::remove_all(dir);
}

TEST_CASE("--no-progress and --quiet are one flag", "[cli][progress]")
{
    for (const std::string_view flag : {"--no-progress", "--quiet"})
    {
        INFO(flag);
        const auto grep = ParseWithStdin({"grep", "disk", flag, "-"}, true);
        REQUIRE(grep);
        CHECK_FALSE(std::get<nesso::cli::GrepCommand>(grep->request).request.progress);
        const auto index = ParseWithStdin({"index", flag, "-o", "corpus.nesso", "-"}, true);
        REQUIRE(index);
        CHECK_FALSE(std::get<nesso::IndexRequest>(index->request).progress);
    }
    const auto plain = ParseWithStdin({"grep", "disk", "-"}, true);
    REQUIRE(plain);
    CHECK(std::get<nesso::cli::GrepCommand>(plain->request).request.progress);
}

TEST_CASE("index without -o writes the first FILE plus .nesso", "[cli][index]")
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "nesso-cli-parser-default-output";
    std::filesystem::create_directories(dir / "logs");
    const std::string log = (dir / "app.log").string();
    std::ofstream{log} << "disk full\n";
    const auto output_of = [](std::initializer_list<std::string_view> arguments) -> std::string
    {
        const auto parsed = ParseWithStdin(arguments, true);
        REQUIRE(parsed);
        return std::get<nesso::IndexRequest>(parsed->request).output.string();
    };

    CHECK(output_of({"index", log}) == log + ".nesso");
    CHECK(output_of({"index", log, "-"}) == log + ".nesso");
    CHECK(output_of({"index", (dir / "logs").string()}) == (dir / "logs.nesso").string());
    CHECK(output_of({"index", (dir / "logs").string() + "/"}) == (dir / "logs.nesso").string());
    CHECK(output_of({"index", (dir / "logs" / ".").string()}) == (dir / "logs.nesso").string());
    // An explicit -o wins.
    CHECK(output_of({"index", "-o", "corpus.nesso", log}) == "corpus.nesso");

    // Stdin has no name, explicit or implicit, and neither has the root.
    CHECK(Error({"index", "-", log}) == 2);
    CHECK_FALSE(ParseWithStdin({"index"}, false));
    CHECK(Error({"index", "/"}) == 2);

    std::filesystem::remove_all(dir);
}

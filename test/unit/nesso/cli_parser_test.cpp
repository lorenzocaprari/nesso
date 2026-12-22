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

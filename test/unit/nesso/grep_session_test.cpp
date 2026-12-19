// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

// A `grep` session of `nesso mcp` (ADR 0026) answers every call with what a
// fresh grep returns, keeps a state only while its files are unchanged, and
// keeps no more than its bound.

#include <catch2/catch_all.hpp>
#include <cli/grep_session.hpp>
#include <nesso/nesso.hpp>

#include "grep_test_support.hpp"

#include <fcntl.h>
#include <sys/stat.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using nesso::cli::GrepSession;
using nesso::cli::GrepSessionOptions;
using nesso_test::HashEmbedder;
using nesso_test::Outcome;
using nesso_test::TempDir;
using nesso_test::WriteFile;

// Files written by a test are seconds old at most, so the tests that expect a
// state to be kept turn the racy margin off. Only a stamp in the future is
// then racy.
constexpr GrepSessionOptions KEEP_FRESH{.max_bytes = std::uint64_t{1} << 30U,
                                        .racy_margin = std::chrono::nanoseconds{0}};

auto MakeNesso(std::size_t *batch_texts) -> nesso::Nesso
{
    return nesso::Nesso{nesso::Config{}, std::make_unique<HashEmbedder>(batch_texts)};
}

// A `grep` as the MCP tool builds it.
auto Request(std::vector<std::filesystem::path> files, std::string query,
             nesso::SearchMode mode = nesso::SearchMode::Auto, std::size_t top_k = 5, bool group = false)
    -> nesso::GrepRequest
{
    nesso::GrepRequest request;
    request.query = std::move(query);
    request.files = std::move(files);
    request.top_k = top_k;
    request.json = true;
    request.progress = false;
    request.mode = mode;
    request.group = group;
    request.collapse = !group;
    return request;
}

// The outcome of the same request in a fresh process.
auto Fresh(const nesso::GrepRequest &request) -> std::string
{
    std::size_t unused = 0;
    const nesso::Nesso nesso = MakeNesso(&unused);
    return Outcome(nesso.Grep(request));
}

// Moves the clock of the next write on, so a rewrite within one coarse
// timestamp tick cannot keep the old change time.
void NextTick() { std::this_thread::sleep_for(std::chrono::milliseconds{30}); }

void SetModified(const std::filesystem::path &path, std::int64_t seconds, std::int64_t nanoseconds)
{
    const std::array<timespec, 2> times{timespec{.tv_sec = 0, .tv_nsec = UTIME_OMIT},
                                        timespec{.tv_sec = seconds, .tv_nsec = nanoseconds}};
    REQUIRE(::utimensat(AT_FDCWD, path.c_str(), times.data(), 0) == 0);
}

constexpr const char *LOG = "disk full on node 7\n"
                            "ERR_42 payment declined\n"
                            "disk full on node 7\n"
                            "connection reset by peer\n"
                            "user 17 logged in\n"
                            "user 18 logged in\n"
                            "kernel panic: out of memory\n";

constexpr const char *JSON_LOG = R"({"message":"queue is full","service":"api","level":"error"})"
                                 "\n"
                                 R"({"message":"queue drained","service":"worker","level":"info"})"
                                 "\n"
                                 R"({"message":"ERR_42 retry","service":"api","level":"warn"})"
                                 "\n";

} // namespace

TEST_CASE("a repeated grep is ranked from the kept state and equals a fresh grep", "[grep][session]")
{
    const TempDir dir{"nesso_grep_session_same"};
    WriteFile(dir.Path() / "app.log", LOG);
    std::filesystem::create_directories(dir.Path() / "logs");
    WriteFile(dir.Path() / "logs" / "a.log", "alpha disk error\nbeta disk error\n");
    WriteFile(dir.Path() / "logs" / "b.log", "gamma network error\n");
    WriteFile(dir.Path() / "events.jsonl", JSON_LOG);

    std::size_t embedded = 0;
    const nesso::Nesso nesso = MakeNesso(&embedded);
    GrepSession session{nesso, KEEP_FRESH};

    const std::vector<std::vector<std::filesystem::path>> sources{
        {dir.Path() / "app.log"}, {dir.Path() / "logs"}, {dir.Path() / "events.jsonl"}};
    std::vector<std::size_t> embedded_after_first(sources.size(), 0);
    for (int round = 0; round < 2; ++round)
    {
        for (std::size_t at = 0; at < sources.size(); ++at)
        {
            for (const std::string query : {"disk full error", "ERR_42", "zzzqqq", "queue"})
            {
                for (const nesso::SearchMode mode : {nesso::SearchMode::Auto, nesso::SearchMode::Hybrid,
                                                     nesso::SearchMode::Dense, nesso::SearchMode::Lexical})
                {
                    for (const std::size_t top_k : {std::size_t{1}, std::size_t{3}, std::size_t{50}})
                    {
                        for (const bool group : {false, true})
                        {
                            const nesso::GrepRequest request = Request(sources[at], query, mode, top_k, group);
                            INFO("source " << at << " query " << query << " mode " << static_cast<int>(mode)
                                           << " top_k " << top_k << " group " << group);
                            CHECK(Outcome(session.Grep(request)) == Fresh(request));
                        }
                    }
                }
            }
            if (round == 0)
            {
                embedded_after_first[at] = embedded;
            }
        }
    }
    // The first round embedded each source set once; the second embedded nothing.
    CHECK(embedded == embedded_after_first.back());
    CHECK(session.KeptStates() == sources.size());

    SECTION("a filter is part of the source set")
    {
        nesso::GrepRequest filtered = Request({dir.Path() / "events.jsonl"}, "queue");
        filtered.filter.service = {"api"};
        CHECK(Outcome(session.Grep(filtered)) == Fresh(filtered));
        CHECK(session.KeptStates() == sources.size() + 1);
        CHECK(Outcome(session.Grep(filtered)) == Fresh(filtered));
        CHECK(session.KeptStates() == sources.size() + 1);
    }
}

TEST_CASE("a change to the files makes the next grep read them again", "[grep][session]")
{
    const TempDir dir{"nesso_grep_session_change"};
    const std::filesystem::path log = dir.Path() / "app.log";
    WriteFile(log, LOG);
    std::size_t embedded = 0;
    const nesso::Nesso nesso = MakeNesso(&embedded);
    GrepSession session{nesso, KEEP_FRESH};
    const nesso::GrepRequest request = Request({log}, "disk full error", nesso::SearchMode::Hybrid);
    REQUIRE(Outcome(session.Grep(request)) == Fresh(request));
    REQUIRE(session.KeptStates() == 1);

    SECTION("an appended line")
    {
        NextTick();
        WriteFile(log, std::string{LOG} + "disk full on node 9\n");
        const std::size_t before = embedded;
        const std::string answer = Outcome(session.Grep(request));
        CHECK(answer == Fresh(request));
        CHECK(answer.contains("node 9"));
        CHECK(embedded > before);
        // The state of the old content can match no later call and is gone.
        CHECK(session.KeptStates() == 1);
    }

    SECTION("a rewrite with the same size and modification time")
    {
        struct stat status{};
        REQUIRE(::stat(log.c_str(), &status) == 0);
        std::string rewritten{LOG};
        rewritten.replace(rewritten.find("node 7"), 6, "node 8");
        REQUIRE(rewritten.size() == std::string{LOG}.size());
        NextTick();
        WriteFile(log, rewritten);
        SetModified(log, status.st_mtim.tv_sec, status.st_mtim.tv_nsec);
        struct stat after{};
        REQUIRE(::stat(log.c_str(), &after) == 0);
        REQUIRE(after.st_size == status.st_size);
        REQUIRE(after.st_mtim.tv_nsec == status.st_mtim.tv_nsec);
        const std::string answer = Outcome(session.Grep(request));
        CHECK(answer == Fresh(request));
        CHECK(answer.contains("node 8"));
    }

    SECTION("a deleted file")
    {
        std::filesystem::remove(log);
        const std::string answer = Outcome(session.Grep(request));
        CHECK(answer.starts_with("error "));
        CHECK(answer == Fresh(request));
    }

    SECTION("a file added to a directory")
    {
        std::filesystem::create_directories(dir.Path() / "logs");
        WriteFile(dir.Path() / "logs" / "a.log", "alpha disk full\n");
        const nesso::GrepRequest in_dir = Request({dir.Path() / "logs"}, "disk full", nesso::SearchMode::Hybrid);
        REQUIRE(Outcome(session.Grep(in_dir)) == Fresh(in_dir));
        WriteFile(dir.Path() / "logs" / "b.log", "beta disk full\n");
        const std::string answer = Outcome(session.Grep(in_dir));
        CHECK(answer == Fresh(in_dir));
        CHECK(answer.contains("beta"));
        std::filesystem::remove(dir.Path() / "logs" / "a.log");
        CHECK(Outcome(session.Grep(in_dir)) == Fresh(in_dir));
    }
}

TEST_CASE("a state built close to a change of its files is not kept", "[grep][session]")
{
    const TempDir dir{"nesso_grep_session_racy"};
    const std::filesystem::path log = dir.Path() / "app.log";
    WriteFile(log, LOG);
    std::size_t embedded = 0;
    const nesso::Nesso nesso = MakeNesso(&embedded);
    const nesso::GrepRequest request = Request({log}, "disk full error", nesso::SearchMode::Hybrid);

    SECTION("a file changed within the margin")
    {
        GrepSession session{nesso, GrepSessionOptions{.max_bytes = std::uint64_t{1} << 30U,
                                                      .racy_margin = std::chrono::hours{1}}};
        CHECK(Outcome(session.Grep(request)) == Fresh(request));
        CHECK(session.KeptStates() == 0);
        const std::size_t before = embedded;
        CHECK(Outcome(session.Grep(request)) == Fresh(request));
        CHECK(embedded > before);
    }

    SECTION("a modification time in the future")
    {
        const auto later = std::chrono::system_clock::now() + std::chrono::hours{1};
        SetModified(log, std::chrono::duration_cast<std::chrono::seconds>(later.time_since_epoch()).count(), 0);
        GrepSession session{nesso, KEEP_FRESH};
        CHECK(Outcome(session.Grep(request)) == Fresh(request));
        CHECK(session.KeptStates() == 0);
    }
}

TEST_CASE("kept states stay within the bound, least recently used first out", "[grep][session]")
{
    const TempDir dir{"nesso_grep_session_bound"};
    std::vector<std::filesystem::path> logs;
    for (const char *name : {"x.log", "y.log", "z.log"})
    {
        logs.push_back(dir.Path() / name);
        WriteFile(logs.back(), LOG);
    }
    std::size_t embedded = 0;
    const nesso::Nesso nesso = MakeNesso(&embedded);
    const auto request = [&logs](std::size_t at) -> nesso::GrepRequest
    { return Request({logs[at]}, "disk full error", nesso::SearchMode::Hybrid); };

    // The size of one kept state, with its vectors.
    std::uint64_t one = 0;
    {
        GrepSession measure{nesso, KEEP_FRESH};
        static_cast<void>(measure.Grep(request(0)));
        REQUIRE(measure.KeptStates() == 1);
        one = measure.KeptBytes();
        REQUIRE(one > 0);
    }

    SECTION("a state larger than the bound is not kept")
    {
        GrepSession session{nesso, GrepSessionOptions{.max_bytes = one - 1, .racy_margin = {}}};
        CHECK(Outcome(session.Grep(request(0))) == Fresh(request(0)));
        CHECK(session.KeptStates() == 0);
        CHECK(session.KeptBytes() == 0);
    }

    SECTION("the least recently used state goes first")
    {
        GrepSession session{nesso, GrepSessionOptions{.max_bytes = 2 * one + one / 2, .racy_margin = {}}};
        static_cast<void>(session.Grep(request(0)));
        static_cast<void>(session.Grep(request(1)));
        CHECK(session.KeptStates() == 2);
        // Using x makes y the least recently used.
        static_cast<void>(session.Grep(request(0)));
        static_cast<void>(session.Grep(request(2)));
        CHECK(session.KeptStates() == 2);
        CHECK(session.KeptBytes() <= 2 * one + one / 2);

        std::size_t before = embedded;
        CHECK(Outcome(session.Grep(request(0))) == Fresh(request(0)));
        CHECK(embedded == before);
        CHECK(Outcome(session.Grep(request(2))) == Fresh(request(2)));
        CHECK(embedded == before);
        // y was dropped, so it is read and embedded again, and x, now the oldest, goes.
        CHECK(Outcome(session.Grep(request(1))) == Fresh(request(1)));
        CHECK(embedded > before);
        before = embedded;
        CHECK(Outcome(session.Grep(request(0))) == Fresh(request(0)));
        CHECK(embedded > before);
    }

    SECTION("a bound of 0 keeps nothing")
    {
        GrepSession session{nesso, GrepSessionOptions{.max_bytes = 0, .racy_margin = {}}};
        for (int call = 0; call < 3; ++call)
        {
            const std::size_t before = embedded;
            CHECK(Outcome(session.Grep(request(0))) == Fresh(request(0)));
            CHECK(embedded > before);
            CHECK(session.KeptStates() == 0);
        }
    }
}

TEST_CASE("the size of a prepared state grows with its input and its vectors", "[grep][session]")
{
    const TempDir dir{"nesso_grep_session_size"};
    const std::filesystem::path small = dir.Path() / "small.log";
    const std::filesystem::path large = dir.Path() / "large.log";
    WriteFile(small, LOG);
    std::string many;
    for (int line = 0; line < 2000; ++line)
    {
        many += "request " + std::to_string(line) + " took " + std::to_string(line * 7) + " ms on host-" +
                std::to_string(line % 13) + "\n";
    }
    WriteFile(large, many);
    auto small_state = nesso::Nesso::PrepareGrep(Request({small}, ""));
    auto large_state = nesso::Nesso::PrepareGrep(Request({large}, ""));
    REQUIRE(small_state);
    REQUIRE(large_state);
    CHECK(small_state->Files().size() == 1);
    CHECK(small_state->Files().front() == small);
    // 2,000 lines with their text, BM25 rows and trace entries take well over 100 bytes a line.
    CHECK(large_state->ApproxBytes() > 2000 * 100);
    CHECK(large_state->ApproxBytes() > 10 * small_state->ApproxBytes());

    std::size_t embedded = 0;
    const nesso::Nesso nesso = MakeNesso(&embedded);
    const std::size_t before = large_state->ApproxBytes();
    REQUIRE(nesso.RankPreparedGrep(*large_state, Request({large}, "slow request", nesso::SearchMode::Dense)));
    CHECK(large_state->ApproxBytes() > before);
}

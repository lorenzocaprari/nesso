// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

// A prepared grep (ADR 0026) ranks every request to the results a fresh grep
// gives, in any call order, and embeds the distinct texts only once.

#include <catch2/catch_all.hpp>
#include <embed/embedder.hpp>
#include <nesso/field_filter.hpp>
#include <nesso/nesso.hpp>

#include "grep_test_support.hpp"
#include "test_embedder_identity.hpp"

#include <unistd.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using nesso_test::HashEmbedder;
using nesso_test::Outcome;
using nesso_test::TempDir;
using nesso_test::WriteFile;

// Fails one step on purpose: the query, the texts, or the vector length.
enum class Fault : std::uint8_t
{
    Query,
    Texts,
    Length,
};

class FaultyEmbedder final : public nesso::embed::Embedder
{
  public:
    explicit FaultyEmbedder(Fault fault) noexcept : fault_(fault) {}

    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        if (fault_ == Fault::Query)
        {
            return std::unexpected(nesso::embed::EmbedError::InferenceFailure);
        }
        return std::vector<float>{1.F, 0.F};
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        if (fault_ == Fault::Texts)
        {
            return std::unexpected(nesso::embed::EmbedError::InferenceFailure);
        }
        return std::vector<std::vector<float>>(texts.size(), std::vector<float>{1.F, 0.F, 0.F});
    }

  private:
    Fault fault_;
};

auto MakeNesso(std::size_t *batch_texts) -> nesso::Nesso
{
    return nesso::Nesso{nesso::Config{}, std::make_unique<HashEmbedder>(batch_texts)};
}

struct Case
{
    std::string query;
    nesso::SearchMode mode = nesso::SearchMode::Auto;
    std::size_t top_k = 5;
    bool group = false;
    bool collapse = false;
    std::size_t trace = 0;
};

auto Cases(std::span<const std::string> queries) -> std::vector<Case>
{
    std::vector<Case> cases;
    for (const std::string &query : queries)
    {
        for (const nesso::SearchMode mode :
             {nesso::SearchMode::Auto, nesso::SearchMode::Hybrid, nesso::SearchMode::Dense, nesso::SearchMode::Lexical})
        {
            for (const std::size_t top_k : {std::size_t{1}, std::size_t{3}, std::size_t{50}})
            {
                cases.push_back({.query = query, .mode = mode, .top_k = top_k});
                cases.push_back({.query = query, .mode = mode, .top_k = top_k, .group = true});
                cases.push_back({.query = query, .mode = mode, .top_k = top_k, .collapse = true});
            }
            cases.push_back({.query = query, .mode = mode, .trace = 1});
            cases.push_back({.query = query, .mode = mode, .trace = 2});
        }
    }
    return cases;
}

auto RequestFor(const nesso::GrepRequest &base, const Case &item) -> nesso::GrepRequest
{
    nesso::GrepRequest request = base;
    request.query = item.query;
    request.mode = item.mode;
    request.top_k = item.top_k;
    request.group = item.group;
    request.collapse = item.collapse;
    request.trace = item.trace;
    return request;
}

// Ranks every case against one prepared state, forwards then backwards, and
// compares each outcome with a fresh grep.
void RequireSameAsFresh(const nesso::GrepRequest &base, std::span<const std::string> queries)
{
    std::size_t fresh_texts = 0;
    const nesso::Nesso fresh = MakeNesso(&fresh_texts);
    std::size_t prepared_texts = 0;
    const nesso::Nesso warm = MakeNesso(&prepared_texts);
    auto prepared = nesso::Nesso::PrepareGrep(base);
    REQUIRE(prepared);
    const std::vector<Case> cases = Cases(queries);
    for (const bool backwards : {false, true})
    {
        for (std::size_t step = 0; step < cases.size(); ++step)
        {
            const Case &item = cases[backwards ? cases.size() - 1 - step : step];
            const nesso::GrepRequest request = RequestFor(base, item);
            INFO("query '" << item.query << "' mode " << static_cast<int>(item.mode) << " top_k " << item.top_k
                           << " group " << item.group << " collapse " << item.collapse << " trace " << item.trace);
            CHECK(Outcome(warm.RankPreparedGrep(*prepared, request)) == Outcome(fresh.Grep(request)));
        }
    }
}

constexpr std::string_view PLAIN_LOG = "disk full on node 7\n"
                                       "request failed for blk_-1608999687919862906 on node\n"
                                       "disk full on node 7\n"
                                       "host 10.0.0.1 connected\n"
                                       "printer jammed in room 4\n"
                                       "disk full on node 9\n"
                                       "request failed for blk_-1608999687919862906 on node\n"
                                       "kernel panic while loading module\n"
                                       "disk full on node 7\n"
                                       "user alice logged in\n";

constexpr std::string_view JSON_LOG =
    R"({"message":"checkout started","level":"INFO","trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","span_id":"00f067aa0ba902b7","time":"2026-12-01T10:00:00Z"})"
    "\n"
    R"({"message":"payment timeout waiting for the bank","level":"ERROR","trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","span_id":"00f067aa0ba902b8","time":"2026-12-01T10:00:02Z"})"
    "\n"
    R"({"message":"heartbeat ok","level":"INFO"})"
    "\n"
    R"({"message":"payment timeout waiting for the bank","level":"ERROR","trace_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","span_id":"00f067aa0ba902b9","time":"2026-12-01T10:00:05Z"})"
    "\n"
    R"({"message":"inventory reserved","level":"WARN","trace_id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","span_id":"00f067aa0ba902ba","time":"2026-12-01T10:00:04Z"})"
    "\n"
    R"({"level":"INFO"})"
    "\n";

} // namespace

TEST_CASE("a prepared grep ranks a plain log as a fresh grep does", "[nesso][grep][prepared]")
{
    const TempDir dir{"nesso_prepared_plain"};
    WriteFile(dir.Path() / "app.log", PLAIN_LOG);
    nesso::GrepRequest base;
    base.files = {dir.Path() / "app.log"};
    const std::vector<std::string> queries{"disk is full", "blk_-1608999687919862906", "zzqx unseen words",
                                           "printer jammed"};
    RequireSameAsFresh(base, queries);
}

TEST_CASE("a prepared grep ranks JSON lines, traces and a filter as a fresh grep does", "[nesso][grep][prepared]")
{
    const TempDir dir{"nesso_prepared_json"};
    WriteFile(dir.Path() / "app.jsonl", JSON_LOG);
    nesso::GrepRequest base;
    base.files = {dir.Path() / "app.jsonl"};
    base.json_field = "message";
    const std::vector<std::string> queries{"payment timeout", "the bank did not answer", "4bf92f3577b34da6"};
    RequireSameAsFresh(base, queries);

    base.filter.level = {"ERROR"};
    RequireSameAsFresh(base, queries);
}

TEST_CASE("a prepared grep ranks a directory and one repeated text as a fresh grep does", "[nesso][grep][prepared]")
{
    const TempDir dir{"nesso_prepared_dir"};
    std::filesystem::create_directories(dir.Path() / "logs");
    WriteFile(dir.Path() / "logs" / "b.log", PLAIN_LOG);
    WriteFile(dir.Path() / "logs" / "a.log", "disk full on node 7\ndisk full on node 7\n");
    WriteFile(dir.Path() / "same.log", "same line\nsame line\nsame line\n");
    nesso::GrepRequest base;
    base.files = {dir.Path() / "logs"};
    const std::vector<std::string> queries{"disk is full", "kernel panic"};
    RequireSameAsFresh(base, queries);

    base.files = {dir.Path() / "same.log"};
    const std::vector<std::string> same{"same line", "other words"};
    RequireSameAsFresh(base, same);
}

TEST_CASE("a prepared grep embeds the distinct texts once and loads no model before it ranks densely",
          "[nesso][grep][prepared]")
{
    const TempDir dir{"nesso_prepared_count"};
    WriteFile(dir.Path() / "app.log", PLAIN_LOG);
    std::size_t texts = 0;
    const nesso::Nesso warm = MakeNesso(&texts);
    nesso::GrepRequest request;
    request.files = {dir.Path() / "app.log"};
    auto prepared = nesso::Nesso::PrepareGrep(request);
    REQUIRE(prepared);
    CHECK(texts == 0);

    request.query = "blk_-1608999687919862906";
    REQUIRE(warm.RankPreparedGrep(*prepared, request));
    CHECK(texts == 0);

    request.query = "disk is full";
    REQUIRE(warm.RankPreparedGrep(*prepared, request));
    const std::size_t first = texts;
    CHECK(first > 0);
    request.mode = nesso::SearchMode::Dense;
    REQUIRE(warm.RankPreparedGrep(*prepared, request));
    request.query = "kernel panic";
    request.mode = nesso::SearchMode::Hybrid;
    REQUIRE(warm.RankPreparedGrep(*prepared, request));
    CHECK(texts == first);
}

TEST_CASE("preparing gives the errors a fresh grep gives", "[nesso][grep][prepared]")
{
    const TempDir dir{"nesso_prepared_errors"};
    WriteFile(dir.Path() / "empty.log", "");
    WriteFile(dir.Path() / "app.jsonl", JSON_LOG);
    std::size_t texts = 0;
    const nesso::Nesso nesso = MakeNesso(&texts);

    nesso::GrepRequest request;
    request.query = "anything";
    request.files = {dir.Path() / "empty.log"};
    const auto empty = nesso::Nesso::PrepareGrep(request);
    const auto empty_fresh = nesso.Grep(request);
    REQUIRE_FALSE(empty);
    REQUIRE_FALSE(empty_fresh);
    CHECK(empty.error().kind == empty_fresh.error().kind);
    CHECK(empty.error().cause == empty_fresh.error().cause);

    request.files = {dir.Path() / "missing.log"};
    const auto missing = nesso::Nesso::PrepareGrep(request);
    const auto missing_fresh = nesso.Grep(request);
    REQUIRE_FALSE(missing);
    REQUIRE_FALSE(missing_fresh);
    CHECK(missing.error().kind == missing_fresh.error().kind);

    request.files = {dir.Path() / "app.jsonl"};
    request.filter.level = {"FATAL"};
    const auto filtered = nesso::Nesso::PrepareGrep(request);
    const auto filtered_fresh = nesso.Grep(request);
    REQUIRE_FALSE(filtered);
    REQUIRE_FALSE(filtered_fresh);
    CHECK(filtered.error().kind == filtered_fresh.error().kind);
    CHECK(filtered.error().filter.kept == filtered_fresh.error().filter.kept);
}

TEST_CASE("a failing embedder gives the error a fresh grep gives", "[nesso][grep][prepared]")
{
    const TempDir dir{"nesso_prepared_faults"};
    WriteFile(dir.Path() / "app.log", PLAIN_LOG);
    for (const Fault fault : {Fault::Query, Fault::Texts, Fault::Length})
    {
        INFO("fault " << static_cast<int>(fault));
        const nesso::Nesso nesso{nesso::Config{}, std::make_unique<FaultyEmbedder>(fault)};
        nesso::GrepRequest request;
        request.query = "disk is full";
        request.files = {dir.Path() / "app.log"};
        auto prepared = nesso::Nesso::PrepareGrep(request);
        REQUIRE(prepared);
        const auto warm = nesso.RankPreparedGrep(*prepared, request);
        const auto fresh = nesso.Grep(request);
        REQUIRE_FALSE(warm);
        REQUIRE_FALSE(fresh);
        CHECK(warm.error().kind == fresh.error().kind);
        CHECK(warm.error().cause == fresh.error().cause);
    }
}

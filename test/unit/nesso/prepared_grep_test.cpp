// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

// A prepared grep (ADR 0026) ranks every request to the results a fresh grep
// gives, in any call order, and embeds the distinct texts only once.

#include <catch2/catch_all.hpp>
#include <embed/embedder.hpp>
#include <nesso/field_filter.hpp>
#include <nesso/nesso.hpp>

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

class TempDir
{
  public:
    explicit TempDir(const std::string &name)
        : path_(std::filesystem::temp_directory_path() / (name + "_" + std::to_string(getpid())))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    TempDir(const TempDir &) = delete;
    auto operator=(const TempDir &) -> TempDir & = delete;
    TempDir(TempDir &&) = delete;
    auto operator=(TempDir &&) -> TempDir & = delete;
    ~TempDir() { std::filesystem::remove_all(path_); }

    [[nodiscard]] auto Path() const -> const std::filesystem::path & { return path_; }

  private:
    std::filesystem::path path_;
};

void WriteFile(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream output(path);
    REQUIRE(output);
    output << text;
    REQUIRE(output);
}

// A vector per text from a hash of its bytes, so texts score apart, and the
// same text always gets the same vector. Counts the texts it embeds.
class HashEmbedder final : public nesso::embed::Embedder
{
  public:
    explicit HashEmbedder(std::size_t *batch_texts) noexcept : batch_texts_(batch_texts) {}

    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view text) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return Vector(text);
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        *batch_texts_ += texts.size();
        std::vector<std::vector<float>> vectors;
        vectors.reserve(texts.size());
        for (const std::string &text : texts)
        {
            vectors.push_back(Vector(text));
        }
        return vectors;
    }

  private:
    static auto Vector(std::string_view text) -> std::vector<float>
    {
        constexpr std::size_t dims = 8;
        std::vector<float> vector(dims, 0.0F);
        std::uint64_t hash = 1469598103934665603ULL;
        for (const char byte : text)
        {
            hash = (hash ^ static_cast<unsigned char>(byte)) * 1099511628211ULL;
            vector[hash % dims] += static_cast<float>((hash >> 20U) % 1000U) / 1000.0F;
        }
        return vector;
    }

    std::size_t *batch_texts_;
};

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

void Bits(std::string &out, float value) { out += std::to_string(std::bit_cast<std::uint32_t>(value)) + ','; }

// Every field a renderer can read, floats by their bits.
auto Fingerprint(const nesso::TextResults &results) -> std::string
{
    std::string out;
    for (const nesso::TextMatch &match : results.matches)
    {
        out += match.source + '|' + std::to_string(match.line) + '|';
        Bits(out, match.score);
        out += match.text + '|' + std::to_string(static_cast<int>(match.array_element)) + '|' +
               std::to_string(match.occurrences) + '|' + std::to_string(match.repeats) + '|';
        for (const std::uint64_t line : match.also_lines)
        {
            out += std::to_string(line) + ',';
        }
        out += '|' + match.mode + '|';
        out += match.dense ? std::to_string(std::bit_cast<std::uint32_t>(*match.dense)) : "-";
        out += '|';
        out += match.lexical ? std::to_string(std::bit_cast<std::uint32_t>(*match.lexical)) : "-";
        out += '|' + match.trace_id + '|' + match.span_id + '\n';
    }
    out += "counts " + std::to_string(results.skipped_lines) + ',' + std::to_string(results.empty_lines) + ',' +
           std::to_string(results.malformed_lines) + ',' + std::to_string(results.missing_field_lines) + ',' +
           std::to_string(results.truncated_lines) + ',' + std::to_string(results.binary_entries) + ',' +
           results.json_field + ',' + std::to_string(static_cast<int>(results.multiple_sources)) + ',' +
           std::to_string(results.stale_sources.size()) + ',' + std::to_string(results.bundle_skips.size()) + ',' +
           std::to_string(static_cast<int>(results.policy_mismatch)) + ',' +
           std::to_string(static_cast<int>(results.lexical_fallback)) + ',' +
           std::to_string(static_cast<int>(results.grouped)) + '\n';
    out += "filter " + std::to_string(static_cast<int>(results.filter.active)) + ',' +
           std::to_string(results.filter.total) + ',' + std::to_string(results.filter.kept) + ',' +
           std::to_string(results.filter.unverified) + '\n';
    if (results.trace)
    {
        out += "trace " + std::to_string(results.trace->lines_without_trace) + '\n';
        for (const nesso::FollowedTrace &trace : results.trace->traces)
        {
            out += trace.trace_id + ' ' + std::to_string(trace.rank) + ' ' + std::to_string(trace.sources) + ' ' +
                   std::to_string(trace.untimed) + ' ' + std::to_string(trace.unverified) + '\n';
            for (const nesso::TraceRow &row : trace.rows)
            {
                out += "  " + row.source + ':' + std::to_string(row.line) + ':' +
                       std::to_string(static_cast<int>(row.array_element)) + ':' + row.span_id + ':' + row.text +
                       '\n';
            }
        }
        for (const nesso::UnfollowedHit &hit : results.trace->unfollowed)
        {
            out += "unfollowed " + std::to_string(hit.rank) + ' ' + std::to_string(static_cast<int>(hit.unavailable)) +
                   '\n';
        }
    }
    return out;
}

auto Outcome(const std::expected<nesso::TextResults, nesso::Error> &result) -> std::string
{
    if (!result)
    {
        return "error " + std::to_string(static_cast<int>(result.error().kind)) + ' ' +
               std::to_string(static_cast<int>(result.error().cause));
    }
    return Fingerprint(*result);
}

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
        for (const nesso::SearchMode mode : {nesso::SearchMode::Auto, nesso::SearchMode::Hybrid,
                                             nesso::SearchMode::Dense, nesso::SearchMode::Lexical})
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

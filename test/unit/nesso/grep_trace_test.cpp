// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>

#include "test_embedder_identity.hpp"

#include <cstddef>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace
{

struct RestoreCerr
{
    std::streambuf *original = std::cerr.rdbuf();
    ~RestoreCerr() { std::cerr.rdbuf(original); }
};

struct ClearTraceEnv
{
    ~ClearTraceEnv() { unsetenv("NESSO_TRACE"); }
};

// Each text embeds to a vector whose first component depends on its length, so
// the dense scores differ without a model.
class LengthEmbedder final : public nesso::embed::Embedder
{
  public:
    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return std::vector<float>{1.F, 0.F, 0.F, 0.F};
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback progress) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        std::vector<std::vector<float>> rows;
        rows.reserve(texts.size());
        for (const std::string &text : texts)
        {
            rows.push_back({1.F / static_cast<float>(text.size()), 0.F, 0.F, 0.F});
        }
        if (progress)
        {
            progress(texts.size(), texts.size());
        }
        return rows;
    }
};

auto WriteLog() -> std::filesystem::path
{
    const auto path =
        std::filesystem::temp_directory_path() / ("nesso_grep_trace_" + std::to_string(getpid()) + ".log");
    std::ofstream output(path);
    output << "disk full on volume alpha\n"
           << "disk error while writing beta\n"
           << "network timeout from gateway\n"
           << "disk event gamma\n";
    return path;
}

// Runs one grep with NESSO_TRACE set to `trace` (unset when null) and returns
// the results; `captured` receives whatever the run wrote to stderr.
auto Run(const std::filesystem::path &log, nesso::SearchMode mode, const char *trace, std::string &captured)
    -> nesso::TextResults
{
    if (trace != nullptr)
    {
        setenv("NESSO_TRACE", trace, 1);
    }
    else
    {
        unsetenv("NESSO_TRACE");
    }
    std::stringstream sink;
    nesso::TextResults results;
    {
        const RestoreCerr restore;
        std::cerr.rdbuf(sink.rdbuf());
        const nesso::Nesso app{nesso::Config{}, std::make_unique<LengthEmbedder>()};
        auto run = app.Grep({.query = "disk error", .files = {log}, .top_k = 3, .mode = mode});
        REQUIRE(run.has_value());
        results = *std::move(run);
    }
    unsetenv("NESSO_TRACE");
    captured = sink.str();
    return results;
}

auto Position(const std::string &trace, std::string_view stage) -> std::size_t
{
    return trace.find("\"name\":\"" + std::string{stage} + "\"");
}

void RequireSame(const nesso::TextResults &left, const nesso::TextResults &right)
{
    REQUIRE(left.matches.size() == right.matches.size());
    for (std::size_t index = 0; index < left.matches.size(); ++index)
    {
        CHECK(left.matches[index].line == right.matches[index].line);
        CHECK(left.matches[index].text == right.matches[index].text);
        CHECK(left.matches[index].score == right.matches[index].score);
        CHECK(left.matches[index].mode == right.matches[index].mode);
    }
    CHECK(left.lexical_fallback == right.lexical_fallback);
}

} // namespace

TEST_CASE("hybrid grep traces lexical and rank after embed", "[nesso][grep][trace]")
{
    const ClearTraceEnv clear_env;
    const auto log = WriteLog();
    for (const nesso::SearchMode mode : {nesso::SearchMode::Hybrid, nesso::SearchMode::Auto})
    {
        std::string traced;
        std::string untraced;
        const auto with_trace = Run(log, mode, "1", traced);
        const auto without_trace = Run(log, mode, nullptr, untraced);
        CHECK(untraced.empty());
        const std::size_t parse = Position(traced, "parse");
        const std::size_t query_embed = Position(traced, "query-embed");
        const std::size_t embed = Position(traced, "embed");
        const std::size_t lexical = Position(traced, "lexical");
        const std::size_t rank = Position(traced, "rank");
        REQUIRE(parse != std::string::npos);
        REQUIRE(query_embed != std::string::npos);
        REQUIRE(embed != std::string::npos);
        REQUIRE(lexical != std::string::npos);
        REQUIRE(rank != std::string::npos);
        CHECK(parse < query_embed);
        CHECK(query_embed < embed);
        CHECK(embed < lexical);
        CHECK(lexical < rank);
        RequireSame(with_trace, without_trace);
    }
    std::filesystem::remove(log);
}

TEST_CASE("lexical grep with a BM25 hit traces parse, lexical and rank, and no embedding", "[nesso][grep][trace]")
{
    const ClearTraceEnv clear_env;
    const auto log = WriteLog();
    std::string traced;
    std::string untraced;
    const auto with_trace = Run(log, nesso::SearchMode::Lexical, "1", traced);
    const auto without_trace = Run(log, nesso::SearchMode::Lexical, nullptr, untraced);
    CHECK(untraced.empty());
    const std::size_t parse = Position(traced, "parse");
    const std::size_t lexical = Position(traced, "lexical");
    const std::size_t rank = Position(traced, "rank");
    REQUIRE(parse != std::string::npos);
    REQUIRE(lexical != std::string::npos);
    REQUIRE(rank != std::string::npos);
    CHECK(Position(traced, "query-embed") == std::string::npos);
    CHECK(Position(traced, "embed") == std::string::npos);
    CHECK(parse < lexical);
    CHECK(lexical < rank);
    RequireSame(with_trace, without_trace);
}

TEST_CASE("dense grep traces no lexical or rank stage", "[nesso][grep][trace]")
{
    const ClearTraceEnv clear_env;
    const auto log = WriteLog();
    std::string traced;
    std::string untraced;
    const auto with_trace = Run(log, nesso::SearchMode::Dense, "1", traced);
    const auto without_trace = Run(log, nesso::SearchMode::Dense, nullptr, untraced);
    CHECK(Position(traced, "embed") != std::string::npos);
    CHECK(Position(traced, "lexical") == std::string::npos);
    CHECK(Position(traced, "rank") == std::string::npos);
    RequireSame(with_trace, without_trace);
    std::filesystem::remove(log);
}

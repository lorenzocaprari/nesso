// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <core/corpus_index.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>

#include "test_embedder_identity.hpp"

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <zlib.h>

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

class CinGuard
{
  public:
    explicit CinGuard(std::istream &input) : previous_(std::cin.rdbuf(input.rdbuf())) { std::cin.clear(); }

    CinGuard(const CinGuard &) = delete;
    auto operator=(const CinGuard &) -> CinGuard & = delete;

    ~CinGuard()
    {
        std::cin.rdbuf(previous_);
        std::cin.clear();
    }

  private:
    std::streambuf *previous_;
};

// Runs the scope with `directory` as the current directory.
class CwdGuard
{
  public:
    explicit CwdGuard(const std::filesystem::path &directory) : previous_(std::filesystem::current_path())
    {
        std::filesystem::current_path(directory);
    }

    CwdGuard(const CwdGuard &) = delete;
    auto operator=(const CwdGuard &) -> CwdGuard & = delete;
    CwdGuard(CwdGuard &&) = delete;
    auto operator=(CwdGuard &&) -> CwdGuard & = delete;
    ~CwdGuard() { std::filesystem::current_path(previous_); }

  private:
    std::filesystem::path previous_;
};

void WriteFile(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream output(path);
    REQUIRE(output);
    output << text;
    REQUIRE(output);
}

void WriteGzip(const std::filesystem::path &path, std::string_view text)
{
    gzFile file = gzopen(path.c_str(), "wbe");
    REQUIRE(file != nullptr);
    REQUIRE(gzwrite(file, text.data(), static_cast<unsigned>(text.size())) == static_cast<int>(text.size()));
    REQUIRE(gzclose(file) == Z_OK);
}

class ScriptedEmbedder final : public nesso::embed::Embedder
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

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        std::vector<std::vector<float>> rows;
        rows.reserve(texts.size());
        for (const std::string &text : texts)
        {
            if (text.contains("BEST"))
            {
                rows.push_back({1.F, 0.F, 0.F, 0.F});
            }
            else if (text.contains("MID"))
            {
                rows.push_back({0.5F, 0.F, 0.F, 0.F});
            }
            else
            {
                rows.push_back({0.F, 1.F, 0.F, 0.F});
            }
        }
        return rows;
    }
};

class HashEmbedder final : public nesso::embed::Embedder
{
  public:
    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view text) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return Hashed(text);
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        std::vector<std::vector<float>> rows;
        rows.reserve(texts.size());
        for (const std::string &text : texts)
        {
            rows.push_back(Hashed(text));
        }
        return rows;
    }

  private:
    [[nodiscard]] static auto Hashed(std::string_view text) -> std::vector<float>
    {
        std::uint32_t state = 2166136261u;
        for (const char character : text)
        {
            const auto byte = static_cast<unsigned char>(character);
            state ^= byte;
            state *= 16777619u;
        }
        std::vector<float> values(4);
        for (float &value : values)
        {
            state = (state * 1664525u) + 1013904223u;
            const int bucket = static_cast<int>(state % 2001u) - 1000;
            value = static_cast<float>(bucket);
        }
        return values;
    }
};

auto ScriptedApp() -> nesso::Nesso { return nesso::Nesso{nesso::Config{}, std::make_unique<ScriptedEmbedder>()}; }

auto MatchAtLine(const nesso::TextResults &results, std::uint64_t line) -> const nesso::TextMatch *
{
    for (const nesso::TextMatch &match : results.matches)
    {
        if (match.line == line)
        {
            return &match;
        }
    }
    return nullptr;
}

void RequireSameRow(const nesso::TextMatch &left, const nesso::TextMatch &right)
{
    REQUIRE(left.line == right.line);
    REQUIRE(left.score == right.score);
    REQUIRE(left.text == right.text);
    REQUIRE(left.array_element == right.array_element);
    REQUIRE(left.occurrences == right.occurrences);
    REQUIRE(left.mode == right.mode);
    REQUIRE(left.dense == right.dense);
    REQUIRE(left.lexical == right.lexical);
}

void RequireSameResults(const nesso::TextResults &left, const nesso::TextResults &right)
{
    REQUIRE(left.matches.size() == right.matches.size());
    CHECK(left.lexical_fallback == right.lexical_fallback);
    CHECK(left.grouped == right.grouped);
    for (std::size_t index = 0; index < left.matches.size(); ++index)
    {
        RequireSameRow(left.matches[index], right.matches[index]);
        CHECK(left.matches[index].source == right.matches[index].source);
    }
}

} // namespace

TEST_CASE("dense --group keeps one row per key and -k counts groups", "[nesso][text]")
{
    const TempDir dir{"nesso_group_dense"};
    const auto log = dir.Path() / "app.log";
    WriteFile(log, "same 1\nsame 2\nsame 3\nother 1\n");
    const nesso::Nesso app = ScriptedApp();

    const auto lines = app.Grep({.query = "same", .files = {log}, .top_k = 2, .mode = nesso::SearchMode::Dense});
    REQUIRE(lines.has_value());
    CHECK_FALSE(lines->grouped);
    REQUIRE(lines->matches.size() == 2);
    CHECK(lines->matches[0].text == "same 1");
    CHECK(lines->matches[1].text == "same 2");

    const auto grouped =
        app.Grep({.query = "same", .files = {log}, .top_k = 2, .mode = nesso::SearchMode::Dense, .group = true});
    REQUIRE(grouped.has_value());
    CHECK(grouped->grouped);
    REQUIRE(grouped->matches.size() == 2);
    CHECK(grouped->matches[0].text == "same 1");
    CHECK(grouped->matches[0].line == 1);
    CHECK(grouped->matches[0].occurrences == 3);
    CHECK(grouped->matches[0].score == 0.0F);
    CHECK(grouped->matches[0].mode == "dense");
    CHECK(grouped->matches[0].dense == 0.0F);
    CHECK_FALSE(grouped->matches[0].lexical.has_value());
    CHECK(grouped->matches[1].text == "other 1");
    CHECK(grouped->matches[1].line == 4);
    CHECK(grouped->matches[1].occurrences == 1);

    WriteFile(log, "user 10 note\nuser 20 note\nBEST unique line\n");
    const auto best =
        app.Grep({.query = "same", .files = {log}, .top_k = 1, .mode = nesso::SearchMode::Dense, .group = true});
    REQUIRE(best.has_value());
    REQUIRE(best->matches.size() == 1);
    CHECK(best->matches[0].text == "BEST unique line");
    CHECK(best->matches[0].score == 1.0F);

    const auto two =
        app.Grep({.query = "same", .files = {log}, .top_k = 2, .mode = nesso::SearchMode::Dense, .group = true});
    REQUIRE(two.has_value());
    REQUIRE(two->matches.size() == 2);
    CHECK(two->matches[0].text == "BEST unique line");
    CHECK(two->matches[1].text == "user 10 note");
    CHECK(two->matches[1].occurrences == 2);
    CHECK(two->matches[1].line == 1);
    CHECK(two->matches[1].score == 0.0F);
}

TEST_CASE("lexical --group shows the first raw line and the best member score", "[nesso][text]")
{
    const TempDir dir{"nesso_group_lexical"};
    const auto log = dir.Path() / "app.log";
    WriteFile(log, "user 10 note\nuser 20 note\n");
    const nesso::Nesso app = ScriptedApp();

    const nesso::GrepRequest ungrouped{.query = "20", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Lexical};
    const auto lines = app.Grep(ungrouped);
    REQUIRE(lines.has_value());
    REQUIRE(lines->matches.size() == 1);
    CHECK(lines->matches[0].line == 2);

    const auto grouped =
        app.Grep({.query = "20", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Lexical, .group = true});
    REQUIRE(grouped.has_value());
    REQUIRE(grouped->matches.size() == 1);
    CHECK(grouped->matches[0].text == "user 10 note");
    CHECK(grouped->matches[0].line == 1);
    CHECK(grouped->matches[0].occurrences == 2);
    CHECK(grouped->matches[0].score == lines->matches[0].score);
    CHECK(grouped->matches[0].lexical == lines->matches[0].lexical);
    CHECK_FALSE(grouped->matches[0].dense.has_value());
    CHECK(grouped->matches[0].mode == "lexical");

    WriteFile(log, "user 10 note\nnode 20 up\nuser 20 note\n");
    const auto ties =
        app.Grep({.query = "20", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Lexical, .group = true});
    REQUIRE(ties.has_value());
    REQUIRE(ties->matches.size() == 2);
    CHECK(ties->matches[0].mode == "lexical");
    CHECK(ties->matches[1].mode == "lexical");
    const bool user_first = ties->matches[0].text == "user 10 note";
    CHECK((user_first || ties->matches[0].text == "node 20 up"));
    CHECK(ties->matches[0].score >= ties->matches[1].score);

    std::string long_hit = "BEST";
    for (int repeat = 0; repeat < 16; ++repeat)
    {
        long_hit += " zz";
    }
    long_hit.push_back('\n');
    WriteFile(log, std::string{"best\n"} + long_hit);
    const auto flat = app.Grep({.query = "BEST", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    const auto tier =
        app.Grep({.query = "BEST", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Lexical, .group = true});
    REQUIRE(flat.has_value());
    REQUIRE(tier.has_value());
    REQUIRE(flat->matches.size() == 2);
    REQUIRE(tier->matches.size() == 2);
    const nesso::TextMatch *short_line = MatchAtLine(*flat, 1);
    const nesso::TextMatch *long_line = MatchAtLine(*flat, 2);
    REQUIRE(short_line != nullptr);
    REQUIRE(long_line != nullptr);
    REQUIRE(short_line->score > long_line->score);
    CHECK(tier->matches[0].text == long_line->text);
    CHECK(tier->matches[0].score == long_line->score);
    CHECK(tier->matches[0].line == 2);
    CHECK(tier->matches[1].text == "best");
    CHECK(tier->matches[1].score == short_line->score);
}

TEST_CASE("hybrid and auto --group use the effective mode score", "[nesso][text]")
{
    const TempDir dir{"nesso_group_hybrid"};
    const auto log = dir.Path() / "app.log";
    WriteFile(log, "user 10 note\nuser 20 note\n");
    const nesso::Nesso app = ScriptedApp();

    const auto lines = app.Grep({.query = "20", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Hybrid});
    REQUIRE(lines.has_value());
    const nesso::TextMatch *first = MatchAtLine(*lines, 1);
    const nesso::TextMatch *second = MatchAtLine(*lines, 2);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    REQUIRE(second->score != first->score);

    const auto grouped =
        app.Grep({.query = "20", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Hybrid, .group = true});
    REQUIRE(grouped.has_value());
    REQUIRE(grouped->matches.size() == 1);
    CHECK(grouped->matches[0].text == "user 10 note");
    CHECK(grouped->matches[0].line == 1);
    CHECK(grouped->matches[0].occurrences == 2);
    CHECK(grouped->matches[0].score == second->score);
    CHECK(grouped->matches[0].lexical == second->lexical);
    CHECK(grouped->matches[0].dense == first->dense);
    CHECK(grouped->matches[0].mode == "hybrid");

    const auto natural =
        app.Grep({.query = "note", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Auto, .group = true});
    REQUIRE(natural.has_value());
    REQUIRE_FALSE(natural->matches.empty());
    CHECK(natural->matches[0].mode == "hybrid");

    WriteFile(log, "request failed for blk_111111111111 today\n"
                   "request failed for blk_38865049064139660 today\n");
    const auto identifier_lines =
        app.Grep({.query = "blk_38865049064139660", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Auto});
    const auto identifier = app.Grep(
        {.query = "blk_38865049064139660", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Auto, .group = true});
    REQUIRE(identifier_lines.has_value());
    REQUIRE(identifier.has_value());
    const nesso::TextMatch *hit = MatchAtLine(*identifier_lines, 2);
    REQUIRE(hit != nullptr);
    REQUIRE(identifier->matches.size() == 1);
    CHECK(identifier->matches[0].mode == "lexical");
    CHECK(identifier->matches[0].text == "request failed for blk_111111111111 today");
    CHECK(identifier->matches[0].occurrences == 2);
    CHECK(identifier->matches[0].score == hit->score);
    CHECK(identifier->matches[0].lexical == hit->lexical);
    CHECK_FALSE(identifier->lexical_fallback);

    WriteFile(log, "plain words here\nmore plain words\n");
    const auto fallback = app.Grep(
        {.query = "zzzznotpresent99", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Lexical, .group = true});
    REQUIRE(fallback.has_value());
    CHECK(fallback->lexical_fallback);
    REQUIRE(fallback->matches.size() == 2);
    CHECK(fallback->matches[0].mode == "hybrid");
    CHECK(fallback->matches[1].mode == "hybrid");
}

TEST_CASE("search --group matches grep and keeps the first line when a source "
          "is missing",
          "[nesso][text]")
{
    const TempDir dir{"nesso_group_search"};
    const auto log = dir.Path() / "app.log";
    WriteFile(log, "user 10 note\nuser 20 note\nBEST unique line\n");
    const nesso::Nesso app = ScriptedApp();
    const auto indexed = app.Index({.files = {log}, .output = dir.Path() / "corpus.nesso"});
    REQUIRE(indexed.has_value());

    const auto grepped =
        app.Grep({.query = "20", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Hybrid, .group = true});
    const auto searched = app.Search({.query = "20",
                                      .index = dir.Path() / "corpus.nesso",
                                      .top_k = 5,
                                      .mode = nesso::SearchMode::Hybrid,
                                      .group = true});
    REQUIRE(grepped.has_value());
    REQUIRE(searched.has_value());
    REQUIRE(grepped->matches.size() == 2);
    REQUIRE(searched->matches.size() == 2);
    const nesso::TextMatch *grep_user = nullptr;
    const nesso::TextMatch *search_user = nullptr;
    for (const nesso::TextMatch &match : grepped->matches)
    {
        if (match.text == "user 10 note")
        {
            grep_user = &match;
        }
    }
    for (const nesso::TextMatch &match : searched->matches)
    {
        if (match.text == "user 10 note")
        {
            search_user = &match;
        }
    }
    REQUIRE(grep_user != nullptr);
    REQUIRE(search_user != nullptr);
    CHECK(searched->grouped);
    CHECK(search_user->text == grep_user->text);
    CHECK(search_user->line == 1);
    CHECK(search_user->score == grep_user->score);
    CHECK(search_user->lexical == grep_user->lexical);
    CHECK(search_user->dense == grep_user->dense);
    CHECK(search_user->occurrences == 2);
    CHECK(search_user->mode == "hybrid");

    const auto lexical = app.Search({.query = "20",
                                     .index = dir.Path() / "corpus.nesso",
                                     .top_k = 1,
                                     .mode = nesso::SearchMode::Lexical,
                                     .group = true});
    REQUIRE(lexical.has_value());
    REQUIRE(lexical->matches.size() == 1);
    CHECK(lexical->matches[0].text == "user 10 note");
    CHECK(lexical->matches[0].occurrences == 2);
    CHECK(lexical->matches[0].mode == "lexical");

    const auto dense = app.Search({.query = "note",
                                   .index = dir.Path() / "corpus.nesso",
                                   .top_k = 5,
                                   .mode = nesso::SearchMode::Dense,
                                   .group = true});
    REQUIRE(dense.has_value());
    REQUIRE(dense->matches.size() == 2);
    CHECK(dense->matches[0].text == "BEST unique line");
    CHECK(dense->matches[0].score == 1.0F);
    CHECK(dense->matches[1].text == "user 10 note");
    CHECK(dense->matches[1].occurrences == 2);

    WriteFile(log, "kept 10\n\nkept 20\n");
    const auto blank_index = app.Index({.files = {log}, .output = dir.Path() / "blank.nesso"});
    REQUIRE(blank_index.has_value());
    const auto blank = app.Search({.query = "kept",
                                   .index = dir.Path() / "blank.nesso",
                                   .top_k = 5,
                                   .mode = nesso::SearchMode::Dense,
                                   .group = true});
    REQUIRE(blank.has_value());
    REQUIRE(blank->matches.size() == 1);
    CHECK(blank->matches[0].text == "kept 10");
    CHECK(blank->matches[0].occurrences == 2);

    std::filesystem::remove(log);
    const auto missing = app.Search({.query = "20",
                                     .index = dir.Path() / "corpus.nesso",
                                     .top_k = 5,
                                     .mode = nesso::SearchMode::Lexical,
                                     .group = true});
    REQUIRE(missing.has_value());
    REQUIRE(missing->matches.size() == 1);
    CHECK(missing->matches[0].text == "user 10 note");
    CHECK(missing->matches[0].occurrences == 2);
    CHECK_FALSE(missing->stale_sources.empty());

    const auto first = dir.Path() / "a.log";
    const auto second = dir.Path() / "b.log";
    WriteFile(first, "same 1\n");
    WriteFile(second, "same 2\n");
    const auto multi_index = app.Index({.files = {first, second}, .output = dir.Path() / "multi.nesso"});
    REQUIRE(multi_index.has_value());
    const auto multi = app.Search({.query = "same",
                                   .index = dir.Path() / "multi.nesso",
                                   .top_k = 5,
                                   .mode = nesso::SearchMode::Dense,
                                   .group = true});
    REQUIRE(multi.has_value());
    CHECK(multi->multiple_sources);
    REQUIRE(multi->matches.size() == 1);
    CHECK(multi->matches[0].source == first.string());
    CHECK(multi->matches[0].text == "same 1");
    CHECK(multi->matches[0].occurrences == 2);

    std::stringstream input{"user 10 note\nuser 20 note\n"};
    const CinGuard guard{input};
    const auto stdin_index = app.Index({.files = {"-"}, .output = dir.Path() / "stdin.nesso"});
    REQUIRE(stdin_index.has_value());
    const auto stdin_search = app.Search({.query = "20",
                                          .index = dir.Path() / "stdin.nesso",
                                          .top_k = 5,
                                          .mode = nesso::SearchMode::Lexical,
                                          .group = true});
    REQUIRE(stdin_search.has_value());
    REQUIRE(stdin_search->matches.size() == 1);
    CHECK(stdin_search->matches[0].source == "-");
    CHECK(stdin_search->matches[0].text == "user 10 note");
    CHECK(stdin_search->matches[0].occurrences == 2);
    CHECK(stdin_search->matches[0].mode == "lexical");
}

TEST_CASE("search reads a relative source next to the corpus from another directory", "[nesso][text]")
{
    const TempDir dir{"nesso_relative_source"};
    const auto logs = dir.Path() / "a";
    std::filesystem::create_directories(logs);
    WriteFile(logs / "app.log",
              "login from 10.0.0.1 port 22\nlogin from 10.0.0.2 port 23\nlogin from 10.0.0.3 port 24\n");
    const nesso::Nesso app = ScriptedApp();
    {
        const CwdGuard inside{logs};
        REQUIRE(app.Index({.files = {"app.log"}, .output = "app.nesso"}).has_value());
    }

    const CwdGuard parent{dir.Path()};
    for (const auto mode : {nesso::SearchMode::Lexical, nesso::SearchMode::Dense, nesso::SearchMode::Hybrid})
    {
        const auto found = app.Search({.query = "login", .index = "a/app.nesso", .top_k = 3, .mode = mode});
        REQUIRE(found.has_value());
        CHECK(found->stale_sources.empty());
        REQUIRE(found->matches.size() == 3);
        for (const std::uint64_t line : {1U, 2U, 3U})
        {
            const nesso::TextMatch *match = MatchAtLine(*found, line);
            REQUIRE(match != nullptr);
            CHECK(match->source == "app.log");
            CHECK(match->text == std::format("login from 10.0.0.{} port {}", line, 21 + line));
        }
    }

    // A path that is not next to the corpus is still read from the current directory.
    WriteFile(dir.Path() / "here.log", "user 10 note\nuser 20 note\n");
    REQUIRE(app.Index({.files = {"here.log"}, .output = "a/here.nesso"}).has_value());
    const auto here =
        app.Search({.query = "note", .index = "a/here.nesso", .top_k = 2, .mode = nesso::SearchMode::Dense});
    REQUIRE(here.has_value());
    CHECK(here->stale_sources.empty());
    REQUIRE(here->matches.size() == 2);
    CHECK(here->matches[1].text == "user 20 note");

    // A file next to the corpus that is not the one indexed loses to the current
    // directory's file that still is.
    WriteFile(logs / "here.log", "other 1\nother 2\nother 3\n");
    const auto kept =
        app.Search({.query = "note", .index = "a/here.nesso", .top_k = 2, .mode = nesso::SearchMode::Dense});
    REQUIRE(kept.has_value());
    CHECK(kept->stale_sources.empty());
    REQUIRE(kept->matches.size() == 2);
    CHECK(kept->matches[1].text == "user 20 note");

    // With neither file the indexed one, the file next to the corpus is the one checked.
    WriteFile(dir.Path() / "here.log", "user 10 note changed\n");
    const auto changed =
        app.Search({.query = "note", .index = "a/here.nesso", .top_k = 2, .mode = nesso::SearchMode::Dense});
    REQUIRE(changed.has_value());
    REQUIRE(changed->stale_sources.size() == 1);
    CHECK(changed->stale_sources[0].path == "here.log");
    CHECK_FALSE(changed->stale_sources[0].missing);
}

TEST_CASE("search of a missing source never prints another line's values", "[nesso][text]")
{
    const TempDir dir{"nesso_missing_source"};
    const auto log = dir.Path() / "app.log";
    WriteFile(log, "login from 10.0.0.1 port 22\nlogin from 10.0.0.2 port 23\nlogin from 10.0.0.3 port 24\n");
    const nesso::Nesso app = ScriptedApp();
    const auto corpus = dir.Path() / "app.nesso";
    REQUIRE(app.Index({.files = {log}, .output = corpus}).has_value());
    std::filesystem::remove(log);

    for (const auto mode : {nesso::SearchMode::Lexical, nesso::SearchMode::Dense, nesso::SearchMode::Hybrid})
    {
        const auto found = app.Search({.query = "login", .index = corpus, .top_k = 3, .mode = mode});
        REQUIRE(found.has_value());
        REQUIRE(found->stale_sources.size() == 1);
        CHECK(found->stale_sources[0].path == log.string());
        CHECK(found->stale_sources[0].missing);
        REQUIRE(found->matches.size() == 3);
        const nesso::TextMatch *first = MatchAtLine(*found, 1);
        REQUIRE(first != nullptr);
        CHECK(first->text == "login from 10.0.0.1 port 22");
        for (const std::uint64_t line : {2U, 3U})
        {
            const nesso::TextMatch *match = MatchAtLine(*found, line);
            REQUIRE(match != nullptr);
            CHECK(match->text == "login from <*> port <*>");
        }
    }

    const auto grouped =
        app.Search({.query = "login", .index = corpus, .top_k = 3, .mode = nesso::SearchMode::Dense, .group = true});
    REQUIRE(grouped.has_value());
    REQUIRE(grouped->matches.size() == 1);
    CHECK(grouped->matches[0].line == 1);
    CHECK(grouped->matches[0].text == "login from 10.0.0.1 port 22");
    CHECK(grouped->matches[0].occurrences == 3);
}

TEST_CASE("search does not follow a FIFO next to the corpus", "[nesso][text]")
{
    const TempDir dir{"nesso_fifo_source"};
    const auto logs = dir.Path() / "a";
    std::filesystem::create_directories(logs);
    WriteFile(logs / "app.log", "login from 10.0.0.1 port 22\nlogin from 10.0.0.2 port 23\n");
    const nesso::Nesso app = ScriptedApp();
    {
        const CwdGuard inside{logs};
        REQUIRE(app.Index({.files = {"app.log"}, .output = "app.nesso"}).has_value());
    }
    REQUIRE(std::filesystem::remove(logs / "app.log"));
    REQUIRE(mkfifo((logs / "app.log").c_str(), 0600) == 0);

    // Mapping must not adopt the FIFO as the reread path. Searching from the
    // parent directory then reads the recorded relative path, which is missing,
    // instead of opening the FIFO and blocking.
    const auto mapped = nesso::core::MapCorpusFile(logs / "app.nesso");
    REQUIRE(mapped.has_value());
    REQUIRE(mapped->corpus.Sources().size() == 1);
    CHECK(mapped->corpus.Sources()[0].location == "app.log");
    CHECK(mapped->corpus.Sources()[0].location != logs / "app.log");

    const CwdGuard parent{dir.Path()};
    const auto found =
        app.Search({.query = "login", .index = "a/app.nesso", .top_k = 2, .mode = nesso::SearchMode::Dense});
    REQUIRE(found.has_value());
    REQUIRE_FALSE(found->stale_sources.empty());
    REQUIRE(found->matches.size() == 2);
    CHECK(found->matches[0].text == "login from 10.0.0.1 port 22");
    CHECK(found->matches[1].text == "login from <*> port <*>");
}

TEST_CASE("search prefers an unchanged gzip in the current directory", "[nesso][text]")
{
    const TempDir dir{"nesso_gzip_source"};
    const auto logs = dir.Path() / "a";
    std::filesystem::create_directories(logs);
    const std::string original = "login from 10.0.0.1 port 22\nlogin from 10.0.0.2 port 23\n";
    WriteGzip(logs / "app.log.gz", original);
    const nesso::Nesso app = ScriptedApp();
    {
        const CwdGuard inside{logs};
        REQUIRE(app.Index({.files = {"app.log.gz"}, .output = "app.nesso"}).has_value());
    }

    const auto cwd_copy = dir.Path() / "app.log.gz";
    std::filesystem::copy_file(logs / "app.log.gz", cwd_copy);
    std::filesystem::last_write_time(cwd_copy, std::filesystem::last_write_time(logs / "app.log.gz"));
    WriteGzip(logs / "app.log.gz", "other 1\nother 2\n");

    const CwdGuard parent{dir.Path()};
    {
        const auto preferred = nesso::core::MapCorpusFile("a/app.nesso");
        REQUIRE(preferred.has_value());
        REQUIRE(preferred->corpus.Sources().size() == 1);
        CHECK(preferred->corpus.Sources()[0].location == "app.log.gz");
        CHECK(preferred->corpus.Sources()[0].location != logs / "app.log.gz");
    }
    const auto kept =
        app.Search({.query = "login", .index = "a/app.nesso", .top_k = 2, .mode = nesso::SearchMode::Dense});
    REQUIRE(kept.has_value());
    CHECK(kept->stale_sources.empty());
    REQUIRE(kept->matches.size() == 2);
    CHECK(kept->matches[0].text == "login from 10.0.0.1 port 22");
    CHECK(kept->matches[1].text == "login from 10.0.0.2 port 23");

    // When the current-directory file no longer matches, the file next to the
    // corpus is the one used. Gzip sources are stored_only, so this shows up
    // in the mapped location rather than stale_sources.
    WriteGzip(cwd_copy, "changed 1\nchanged 2\n");
    const auto mapped = nesso::core::MapCorpusFile("a/app.nesso");
    REQUIRE(mapped.has_value());
    REQUIRE(mapped->corpus.Sources().size() == 1);
    CHECK(mapped->corpus.Sources()[0].location == std::filesystem::path("a") / "app.log.gz");
}

TEST_CASE("grouped grep and search stay byte-identical across thread counts", "[nesso][text]")
{
    const TempDir dir{"nesso_group_threads"};
    const auto log = dir.Path() / "rows.log";
    {
        std::ofstream output(log);
        REQUIRE(output);
        for (int index = 0; index < 1100; ++index)
        {
            output << "rowq" << index << " event\n";
        }
        output << "same 1\nsame 2\nsame 3\n";
        REQUIRE(output);
    }

    nesso::Config indexer_config;
    indexer_config.threads = 1;
    nesso::Nesso indexer{indexer_config, std::make_unique<HashEmbedder>()};
    const auto indexed = indexer.Index({.files = {log}, .output = dir.Path() / "corpus.nesso"});
    REQUIRE(indexed.has_value());

    const nesso::SearchMode modes[] = {nesso::SearchMode::Auto, nesso::SearchMode::Hybrid, nesso::SearchMode::Dense,
                                       nesso::SearchMode::Lexical};
    const size_t threads[] = {1, 4, 7};
    for (const nesso::SearchMode mode : modes)
    {
        for (const bool group : {false, true})
        {
            std::vector<nesso::TextResults> grepped;
            std::vector<nesso::TextResults> searched;
            for (const size_t budget : threads)
            {
                nesso::Config config;
                config.threads = budget;
                nesso::Nesso app{config, std::make_unique<HashEmbedder>()};
                const auto grep_result =
                    app.Grep({.query = "event", .files = {log}, .top_k = 5000, .mode = mode, .group = group});
                const auto search_result = app.Search({.query = "event",
                                                       .index = dir.Path() / "corpus.nesso",
                                                       .top_k = 5000,
                                                       .mode = mode,
                                                       .group = group});
                REQUIRE(grep_result.has_value());
                REQUIRE(search_result.has_value());
                CHECK(grep_result->grouped == group);
                CHECK(search_result->grouped == group);
                grepped.push_back(*grep_result);
                searched.push_back(*search_result);
            }
            RequireSameResults(grepped[0], grepped[1]);
            RequireSameResults(grepped[0], grepped[2]);
            RequireSameResults(searched[0], searched[1]);
            RequireSameResults(searched[0], searched[2]);
        }
    }
}

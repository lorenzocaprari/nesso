// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <embed/embedder.hpp>
#include <nesso/field_filter.hpp>
#include <nesso/nesso.hpp>
#include <parser/json_fields.hpp>

#include "test_embedder_identity.hpp"

#include <cstddef>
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

using nesso::FieldFilter;
using nesso::FieldsOf;
using nesso::Matches;

const nesso::parser::JsonHeaderFields NO_JSON;

auto FilterOf(std::vector<std::string> host, std::vector<std::string> level, std::vector<std::string> service)
    -> FieldFilter
{
    FieldFilter filter;
    filter.host = std::move(host);
    filter.level = std::move(level);
    filter.service = std::move(service);
    return filter;
}

auto CountsOf(bool active, size_t total, size_t kept, size_t unverified) -> nesso::FilterCounts
{
    nesso::FilterCounts counts;
    counts.active = active;
    counts.total = total;
    counts.kept = kept;
    counts.unverified = unverified;
    return counts;
}

constexpr std::string_view WARN_LINE = "2026-11-23T10:00:00Z node12 4411 WARN fan speed low";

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
    CinGuard(CinGuard &&) = delete;
    auto operator=(CinGuard &&) -> CinGuard & = delete;

    ~CinGuard()
    {
        std::cin.rdbuf(previous_);
        std::cin.clear();
    }

  private:
    std::streambuf *previous_;
};

void WriteFile(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream output(path);
    REQUIRE(output);
    output << text;
    REQUIRE(output);
}

// Every line has the same dense score, so ranking falls to the lexical side.
class FlatEmbedder final : public nesso::embed::Embedder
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
        return std::vector<std::vector<float>>(texts.size(), std::vector<float>{1.F, 0.F, 0.F, 0.F});
    }
};

auto FlatApp() -> nesso::Nesso { return nesso::Nesso{nesso::Config{}, std::make_unique<FlatEmbedder>()}; }

constexpr std::string_view APP_LOG = "2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda\n"
                                     "2026-11-23T10:00:01Z node2 4412 WARN disk slow on sdb\n"
                                     "2026-11-23T10:00:02Z node1 4413 INFO disk ok on sdc\n"
                                     "2026-11-23T10:00:03Z node3 4414 error disk failing on sdd\n";

constexpr std::string_view EVENTS = "{\"message\":\"disk full\",\"host\":\"h1\",\"level\":\"error\"}\n"
                                    "{\"message\":\"disk slow\",\"host\":\"h2\",\"level\":\"warn\"}\n"
                                    "{\"message\":\"disk ok\"}\n";

auto TextsOf(const nesso::TextResults &results) -> std::vector<std::string>
{
    std::vector<std::string> texts;
    for (const nesso::TextMatch &match : results.matches)
    {
        texts.push_back(match.text);
    }
    return texts;
}

} // namespace

TEST_CASE("fields come from the plain-line header when the record names none", "[field_filter]")
{
    const nesso::LineFields plain = FieldsOf(WARN_LINE, NO_JSON);
    CHECK(plain.host == "node12");
    CHECK(plain.level == "WARN");
    CHECK(plain.service.empty());

    const nesso::LineFields prose = FieldsOf("ERROR disk full", NO_JSON);
    CHECK(prose.host.empty());
    CHECK(prose.level.empty());
}

TEST_CASE("a plain-line level loses its wrapper", "[field_filter]")
{
    CHECK(FieldsOf("2026-11-23T10:00:00Z <info> started", NO_JSON).level == "info");
    CHECK(FieldsOf("2026-11-23T10:00:00Z Error: disk full", NO_JSON).level == "Error");
    CHECK(FieldsOf("[2026-11-23T10:00:00Z] [WARN] disk almost full", NO_JSON).level == "WARN");
}

TEST_CASE("a record's own string wins per slot", "[field_filter]")
{
    const nesso::parser::JsonHeaderFields json{.host = "json-host", .service = "checkout"};
    const nesso::LineFields fields = FieldsOf("Jun 14 15:16:01 combo ERROR cron[12]: job failed", json);
    CHECK(fields.host == "json-host");
    CHECK(fields.level == "ERROR");
    CHECK(fields.service == "checkout");

    // A level the record names is used as written.
    const nesso::parser::JsonHeaderFields wrapped{.level = "[ERROR]"};
    CHECK(FieldsOf(WARN_LINE, wrapped).level == "[ERROR]");
}

TEST_CASE("an empty filter passes every line and is not active", "[field_filter]")
{
    const FieldFilter filter;
    CHECK_FALSE(nesso::IsActive(filter));
    CHECK(Matches(filter, FieldsOf("no header", NO_JSON)));
    CHECK(nesso::IsActive(FilterOf({}, {}, {"x"})));
}

TEST_CASE("level ignores ASCII case and has no aliases", "[field_filter]")
{
    const nesso::LineFields fields = FieldsOf(WARN_LINE, NO_JSON);
    CHECK(Matches(FilterOf({}, {"warn"}, {}), fields));
    CHECK(Matches(FilterOf({}, {"WaRn"}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({}, {"warning"}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({}, {"war"}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({}, {"warns"}, {}), fields));
    const nesso::LineFields error = FieldsOf("2026-11-23T10:00:00Z node1 ERROR boom", NO_JSON);
    CHECK_FALSE(Matches(FilterOf({}, {"err"}, {}), error));
}

TEST_CASE("a trace id matches byte for byte and an empty id does not pass", "[field_filter]")
{
    nesso::parser::JsonHeaderFields json;
    json.trace_id = "abc";
    const nesso::LineFields fields = FieldsOf("payment timeout", json);
    FieldFilter filter;
    filter.trace = {"abc"};
    CHECK(nesso::IsActive(filter));
    CHECK(Matches(filter, fields));
    filter.trace = {"ABC"};
    CHECK_FALSE(Matches(filter, fields));
    filter.trace = {"abc"};
    filter.service = {"checkout"};
    CHECK_FALSE(Matches(filter, fields));
    json.service = "checkout";
    CHECK(Matches(filter, FieldsOf("payment timeout", json)));
    CHECK_FALSE(Matches(filter, FieldsOf("plain line", NO_JSON)));
}

TEST_CASE("host and service match byte for byte", "[field_filter]")
{
    const nesso::parser::JsonHeaderFields json{.host = "Web-1", .service = "checkout"};
    const nesso::LineFields fields = FieldsOf("no header", json);
    CHECK(Matches(FilterOf({"Web-1"}, {}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({"web-1"}, {}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({"Web-1 "}, {}, {}), fields));
    CHECK(Matches(FilterOf({}, {}, {"checkout"}), fields));
    CHECK_FALSE(Matches(FilterOf({}, {}, {"Checkout"}), fields));
}

TEST_CASE("values of one field are alternatives and fields combine with AND", "[field_filter]")
{
    const nesso::LineFields fields = FieldsOf(WARN_LINE, NO_JSON);
    CHECK(Matches(FilterOf({}, {"error", "warn"}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({}, {"error", "info"}, {}), fields));
    CHECK(Matches(FilterOf({"node1", "node12"}, {"warn"}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({"node1"}, {"warn"}, {}), fields));
    CHECK_FALSE(Matches(FilterOf({"node12"}, {"info"}, {}), fields));
}

TEST_CASE("a line without the slot is excluded whenever its filter is set", "[field_filter]")
{
    const nesso::LineFields fields = FieldsOf(WARN_LINE, NO_JSON);
    CHECK_FALSE(Matches(FilterOf({}, {}, {"checkout"}), fields));
    CHECK_FALSE(Matches(FilterOf({"node12"}, {}, {"checkout"}), fields));
    const nesso::LineFields none = FieldsOf("prose only", NO_JSON);
    CHECK_FALSE(Matches(FilterOf({"node12"}, {}, {}), none));
    CHECK_FALSE(Matches(FilterOf({}, {"warn"}, {}), none));
}

TEST_CASE("the summary line counts and pluralizes", "[field_filter]")
{
    CHECK(nesso::FormatFilterSummary(nesso::FilterCounts{}).empty());
    CHECK(nesso::FormatFilterSummary(CountsOf(true, 15, 3, 0)) == "Filters kept 3 of 15 lines.");
    CHECK(nesso::FormatFilterSummary(CountsOf(true, 1, 1, 0)) == "Filters kept 1 of 1 line.");
    CHECK(nesso::FormatFilterSummary(CountsOf(true, 4, 1, 2)) ==
          "Filters kept 1 of 4 lines. 2 lines unverified: the source could not be read again.");
    CHECK(nesso::FormatFilterSummary(CountsOf(true, 1, 0, 1)) ==
          "Filters kept 0 of 1 line. 1 line unverified: the source could not be read again.");
}

TEST_CASE("grep ranks only the lines that pass the filter", "[field_filter][nesso]")
{
    const TempDir dir{"nesso_filter_grep"};
    const auto log = dir.Path() / "app.log";
    WriteFile(log, APP_LOG);
    const nesso::Nesso app = FlatApp();

    const auto errors = app.Grep({.query = "disk",
                                  .files = {log},
                                  .top_k = 5,
                                  .mode = nesso::SearchMode::Lexical,
                                  .filter = {.level = {"ERROR"}}});
    REQUIRE(errors.has_value());
    CHECK(errors->matches.size() == 2);
    CHECK(errors->filter.active);
    CHECK(errors->filter.total == 4);
    CHECK(errors->filter.kept == 2);
    CHECK(errors->filter.unverified == 0);

    // top-k counts the lines that pass.
    const auto first = app.Grep({.query = "disk",
                                 .files = {log},
                                 .top_k = 1,
                                 .mode = nesso::SearchMode::Lexical,
                                 .filter = {.level = {"error", "warn"}}});
    REQUIRE(first.has_value());
    CHECK(first->matches.size() == 1);

    const auto none = app.Grep({.query = "disk",
                                .files = {log},
                                .top_k = 5,
                                .mode = nesso::SearchMode::Lexical,
                                .filter = {.host = {"NODE1"}}});
    REQUIRE_FALSE(none.has_value());
    CHECK(none.error().kind == nesso::ErrorKind::NoMatches);
    CHECK(none.error().filter.active);
    CHECK(none.error().filter.total == 4);
    CHECK(none.error().filter.kept == 0);

    const auto unfiltered = app.Grep({.query = "disk", .files = {log}, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE(unfiltered.has_value());
    CHECK(unfiltered->matches.size() == 4);
    CHECK_FALSE(unfiltered->filter.active);
}

TEST_CASE("grep filters before it groups and in every mode", "[field_filter][nesso]")
{
    const TempDir dir{"nesso_filter_grep_group"};
    const auto log = dir.Path() / "jobs.log";
    WriteFile(log, "2026-11-23T10:00:00Z node1 4411 ERROR job 1 failed\n"
                   "2026-11-23T10:00:01Z node1 4412 ERROR job 2 failed\n"
                   "2026-11-23T10:00:02Z node1 4413 WARN job 3 failed\n");
    const nesso::Nesso app = FlatApp();
    for (const nesso::SearchMode mode :
         {nesso::SearchMode::Dense, nesso::SearchMode::Hybrid, nesso::SearchMode::Lexical})
    {
        const auto grouped = app.Grep({.query = "job failed",
                                       .files = {log},
                                       .top_k = 5,
                                       .mode = mode,
                                       .group = true,
                                       .filter = {.level = {"error"}}});
        REQUIRE(grouped.has_value());
        REQUIRE(grouped->matches.size() == 1);
        CHECK(grouped->matches[0].occurrences == 2);
    }
}

TEST_CASE("grep reads JSON and OpenTelemetry fields", "[field_filter][nesso]")
{
    const TempDir dir{"nesso_filter_grep_json"};
    const auto events = dir.Path() / "events.jsonl";
    WriteFile(events, EVENTS);
    const auto otel = dir.Path() / "otel.jsonl";
    WriteFile(
        otel,
        R"({"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}},)"
        R"({"key":"host.name","value":{"stringValue":"web-1"}}]},"scopeLogs":[{"logRecords":[)"
        R"({"severityText":"ERROR","body":{"stringValue":"database connection refused"}},)"
        R"({"severityText":"INFO","body":{"stringValue":"retry scheduled"}}]}]}]})"
        "\n");
    const nesso::Nesso app = FlatApp();

    const auto json = app.Grep({.query = "disk",
                                .files = {events},
                                .top_k = 5,
                                .mode = nesso::SearchMode::Lexical,
                                .filter = {.host = {"h1"}, .level = {"error"}}});
    REQUIRE(json.has_value());
    CHECK(TextsOf(*json) == std::vector<std::string>{"disk full"});

    const auto service = app.Grep({.query = "connection retry",
                                   .files = {otel},
                                   .top_k = 5,
                                   .mode = nesso::SearchMode::Lexical,
                                   .filter = {.host = {"web-1"}, .level = {"error"}, .service = {"checkout"}}});
    REQUIRE(service.has_value());
    CHECK(TextsOf(*service) == std::vector<std::string>{"database connection refused"});
}

TEST_CASE("search takes each line's slots from a fresh read of its source", "[field_filter][nesso]")
{
    const TempDir dir{"nesso_filter_search"};
    const auto log = dir.Path() / "app.log";
    WriteFile(log, APP_LOG);
    const auto events = dir.Path() / "events.jsonl";
    WriteFile(events, EVENTS);
    const nesso::Nesso app = FlatApp();
    REQUIRE(app.Index({.files = {log}, .output = dir.Path() / "log.nesso"}).has_value());
    REQUIRE(app.Index({.files = {events}, .output = dir.Path() / "events.nesso"}).has_value());

    for (const nesso::SearchMode mode :
         {nesso::SearchMode::Dense, nesso::SearchMode::Hybrid, nesso::SearchMode::Lexical})
    {
        const auto errors = app.Search({.query = "disk",
                                        .index = dir.Path() / "log.nesso",
                                        .top_k = 5,
                                        .mode = mode,
                                        .filter = {.level = {"ERROR"}}});
        REQUIRE(errors.has_value());
        CHECK(errors->matches.size() == 2);
        CHECK(errors->filter.total == 4);
        CHECK(errors->filter.kept == 2);
        CHECK(errors->filter.unverified == 0);
    }

    const auto json = app.Search({.query = "disk",
                                  .index = dir.Path() / "events.nesso",
                                  .top_k = 5,
                                  .mode = nesso::SearchMode::Lexical,
                                  .filter = {.host = {"h2"}, .level = {"warn"}}});
    REQUIRE(json.has_value());
    CHECK(TextsOf(*json) == std::vector<std::string>{"disk slow"});

    const auto top_one = app.Search({.query = "disk",
                                     .index = dir.Path() / "log.nesso",
                                     .top_k = 1,
                                     .mode = nesso::SearchMode::Lexical,
                                     .filter = {.level = {"info"}}});
    REQUIRE(top_one.has_value());
    REQUIRE(top_one->matches.size() == 1);
    CHECK(top_one->matches[0].line == 3);

    const auto none = app.Search({.query = "disk",
                                  .index = dir.Path() / "log.nesso",
                                  .top_k = 5,
                                  .mode = nesso::SearchMode::Lexical,
                                  .filter = {.host = {"NODE1"}}});
    REQUIRE_FALSE(none.has_value());
    CHECK(none.error().kind == nesso::ErrorKind::NoMatches);
    CHECK(none.error().filter.kept == 0);
    CHECK(none.error().filter.total == 4);
}

TEST_CASE("search filters before it groups", "[field_filter][nesso]")
{
    const TempDir dir{"nesso_filter_search_group"};
    const auto log = dir.Path() / "jobs.log";
    WriteFile(log, "2026-11-23T10:00:00Z node1 4411 ERROR job 1 failed\n"
                   "2026-11-23T10:00:01Z node1 4412 ERROR job 2 failed\n"
                   "2026-11-23T10:00:02Z node1 4413 WARN job 3 failed\n");
    const nesso::Nesso app = FlatApp();
    REQUIRE(app.Index({.files = {log}, .output = dir.Path() / "jobs.nesso"}).has_value());
    for (const nesso::SearchMode mode :
         {nesso::SearchMode::Dense, nesso::SearchMode::Hybrid, nesso::SearchMode::Lexical})
    {
        const auto grouped = app.Search({.query = "job failed",
                                         .index = dir.Path() / "jobs.nesso",
                                         .top_k = 5,
                                         .mode = mode,
                                         .group = true,
                                         .filter = {.level = {"error"}}});
        REQUIRE(grouped.has_value());
        REQUIRE(grouped->matches.size() == 1);
        CHECK(grouped->matches[0].occurrences == 2);
    }
}

TEST_CASE("search counts lines of a changed, missing, or stdin source as unverified", "[field_filter][nesso]")
{
    const TempDir dir{"nesso_filter_search_unverified"};
    const auto kept = dir.Path() / "kept.log";
    const auto changed = dir.Path() / "changed.log";
    WriteFile(kept, "2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda\n");
    WriteFile(changed, "2026-11-23T10:00:01Z node1 4412 ERROR disk gone on sdb\n"
                       "2026-11-23T10:00:02Z node1 4413 INFO disk ok on sdc\n");
    const nesso::Nesso app = FlatApp();
    const auto corpus = dir.Path() / "corpus.nesso";
    REQUIRE(app.Index({.files = {kept, changed}, .output = corpus}).has_value());

    // A different size is a changed source.
    WriteFile(changed, "2026-11-23T10:00:01Z node1 4412 ERROR disk gone on sdb, rewritten\n");
    const auto changed_search = app.Search({.query = "disk",
                                            .index = corpus,
                                            .top_k = 5,
                                            .mode = nesso::SearchMode::Lexical,
                                            .filter = {.level = {"error"}}});
    REQUIRE(changed_search.has_value());
    REQUIRE(changed_search->matches.size() == 1);
    CHECK(changed_search->matches[0].text == "2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda");
    CHECK(changed_search->filter.total == 3);
    CHECK(changed_search->filter.kept == 1);
    CHECK(changed_search->filter.unverified == 2);

    std::filesystem::remove(kept);
    const auto missing = app.Search({.query = "disk",
                                     .index = corpus,
                                     .top_k = 5,
                                     .mode = nesso::SearchMode::Lexical,
                                     .filter = {.level = {"error"}}});
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().kind == nesso::ErrorKind::NoMatches);
    CHECK(missing.error().filter.unverified == 3);

    std::istringstream input{"2026-11-23T10:00:00Z node1 4411 ERROR disk full on sda\n"};
    const CinGuard guard{input};
    const auto stdin_corpus = dir.Path() / "stdin.nesso";
    REQUIRE(app.Index({.files = {"-"}, .output = stdin_corpus}).has_value());
    const auto from_stdin = app.Search({.query = "disk",
                                        .index = stdin_corpus,
                                        .top_k = 5,
                                        .mode = nesso::SearchMode::Lexical,
                                        .filter = {.level = {"error"}}});
    REQUIRE_FALSE(from_stdin.has_value());
    CHECK(from_stdin.error().filter.total == 1);
    CHECK(from_stdin.error().filter.unverified == 1);

    const auto unfiltered = app.Search({.query = "disk", .index = stdin_corpus, .mode = nesso::SearchMode::Lexical});
    REQUIRE(unfiltered.has_value());
    CHECK_FALSE(unfiltered->filter.active);
}

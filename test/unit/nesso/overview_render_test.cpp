// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/render_json.hpp>
#include <cli/render_text.hpp>
#include <cli/value_display.hpp>
#include <nesso/overview.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{

auto Totals() -> nesso::OverviewResults
{
    nesso::OverviewResults results;
    results.lines = 2000;
    results.types = 146;
    return results;
}

constexpr std::size_t WIDE_OPEN = 65536;

auto Row(std::string source, std::uint64_t line, const std::string &text) -> nesso::EventTypeRow
{
    return nesso::EventTypeRow{.count = 1,
                               .source = std::move(source),
                               .line = line,
                               .array_element = false,
                               .text = text,
                               .key = text,
                               .first_seen = line,
                               .last_seen = line};
}

auto Results(std::vector<nesso::EventTypeRow> rows, std::uint64_t types) -> nesso::OverviewResults
{
    nesso::OverviewResults results;
    results.lines = 100;
    results.types = types;
    results.rows = std::move(rows);
    return results;
}

auto Compact(const nesso::OverviewResults &results, std::size_t max_bytes) -> std::string
{
    return nesso::cli::RenderOverviewJson(results, nesso::EventOrder::Rare, nesso::cli::ValueDisplay::Shown, max_bytes);
}

} // namespace

TEST_CASE("event type rows cite the first line and its count", "[overview][text]")
{
    const nesso::EventTypeRow line{.count = 3,
                                   .source = "app.log",
                                   .line = 12,
                                   .array_element = false,
                                   .text = "disk 3 failed",
                                   .key = "disk <*> failed",
                                   .first_seen = 7,
                                   .last_seen = 90};
    CHECK(nesso::cli::FormatEventTypeRow(line) == "app.log:line 12 (3): disk 3 failed");

    const nesso::EventTypeRow element{.count = 1,
                                      .source = "bundle.tar:var/rows.json",
                                      .line = 4,
                                      .array_element = true,
                                      .text = "quota: exceeded",
                                      .key = "quota: exceeded",
                                      .first_seen = 5,
                                      .last_seen = 5};
    CHECK(nesso::cli::FormatEventTypeRow(element) == "bundle.tar:var/rows.json:element 4 (1): quota: exceeded");

    const nesso::EventTypeRow piped{.count = 2,
                                    .source = "-",
                                    .line = 1,
                                    .array_element = false,
                                    .text = "x",
                                    .key = "x",
                                    .first_seen = 1,
                                    .last_seen = 2};
    CHECK(nesso::cli::FormatEventTypeRow(piped) == "-:line 1 (2): x");
}

TEST_CASE("event type rows escape the source and the text", "[overview][text]")
{
    const std::string text = "bell\x07 esc\x1B[2J c1\xC2\x9B bad\xFF ok\xC3\xA9";
    const nesso::EventTypeRow row{.count = 1,
                                  .source = "a\tb\xFE.log",
                                  .line = 1,
                                  .array_element = false,
                                  .text = text,
                                  .key = text,
                                  .first_seen = 1,
                                  .last_seen = 1};
    CHECK(nesso::cli::FormatEventTypeRow(row) ==
          "a\\x09b\\xFE.log:line 1 (1): bell\\x07 esc\\x1B[2J c1\\u009B bad\\xFF ok\xC3\xA9");
}

TEST_CASE("event type json keeps its key order and shares schema version 2", "[overview][json]")
{
    const nesso::OverviewResults results = Totals();
    const nesso::EventTypeRow line{.count = 3,
                                   .source = "app.log",
                                   .line = 12,
                                   .array_element = false,
                                   .text = "disk 3 failed",
                                   .key = "disk <*> failed",
                                   .first_seen = 7,
                                   .last_seen = 90};
    CHECK(
        nesso::cli::RenderEventTypeJson(results, line, 1) ==
        R"({"schema_version":2,"record":"event_type","rank":1,"count":3,"source":"app.log","kind":"line","line":12,"text":"disk 3 failed","key":"disk <*> failed","first_seen":7,"last_seen":90,"lines":2000,"types":146})");

    const nesso::EventTypeRow element{.count = 1,
                                      .source = "rows.json",
                                      .line = 4,
                                      .array_element = true,
                                      .text = "say \"hi\"\n",
                                      .key = "say \"hi\"\n",
                                      .first_seen = 2000,
                                      .last_seen = 2000};
    CHECK(
        nesso::cli::RenderEventTypeJson(results, element, 20) ==
        R"({"schema_version":2,"record":"event_type","rank":20,"count":1,"source":"rows.json","kind":"element","line":4,"text":"say \"hi\"\n","key":"say \"hi\"\n","first_seen":2000,"last_seen":2000,"lines":2000,"types":146})");
}

TEST_CASE("event type json replaces invalid utf-8", "[overview][json]")
{
    const nesso::OverviewResults results = Totals();
    const nesso::EventTypeRow row{.count = 1,
                                  .source = "a\xFF.log",
                                  .line = 1,
                                  .array_element = false,
                                  .text = "bad \xC3 end \xC3\xA9",
                                  .key = "key \xFE",
                                  .first_seen = 1,
                                  .last_seen = 1};
    CHECK(nesso::cli::RenderEventTypeJson(results, row, 1) ==
          "{\"schema_version\":2,\"record\":\"event_type\",\"rank\":1,\"count\":1,\"source\":\"a\xEF\xBF\xBD.log\","
          "\"kind\":\"line\",\"line\":1,\"text\":\"bad \xEF\xBF\xBD end \xC3\xA9\",\"key\":\"key \xEF\xBF\xBD\","
          "\"first_seen\":1,\"last_seen\":1,\"lines\":2000,\"types\":146}");
}

TEST_CASE("match json records keep no record key", "[overview][json]")
{
    const nesso::TextMatch match{.source = "app.log",
                                 .line = 2,
                                 .score = 0.5F,
                                 .text = "same",
                                 .array_element = false,
                                 .occurrences = 3,
                                 .mode = "dense",
                                 .dense = std::nullopt,
                                 .lexical = std::nullopt};
    CHECK(!nesso::cli::RenderMatchJson(match, 1).contains("\"record\""));
}

TEST_CASE("masked event type json prints the template as text and key", "[overview][json][privacy]")
{
    const nesso::OverviewResults results = Totals();
    const nesso::EventTypeRow row{.count = 3,
                                  .source = "app.log",
                                  .line = 12,
                                  .array_element = false,
                                  .text = "mail to alice@example.org failed 3 times",
                                  .key = "mail to alice@example.org failed <*> times",
                                  .first_seen = 7,
                                  .last_seen = 90};
    CHECK(
        nesso::cli::RenderEventTypeJson(results, row, 1, nesso::cli::ValueDisplay::Masked) ==
        R"({"schema_version":2,"record":"event_type","rank":1,"count":3,"source":"app.log","kind":"line","line":12,"text":"mail to <*> failed <*> times","key":"mail to <*> failed <*> times","first_seen":7,"last_seen":90,"lines":2000,"types":146})");
    CHECK(nesso::cli::RenderEventTypeJson(results, row, 1, nesso::cli::ValueDisplay::Shown) ==
          nesso::cli::RenderEventTypeJson(results, row, 1));
}

TEST_CASE("the compact overview is one object with its keys in order", "[overview][mcp]")
{
    nesso::OverviewResults results = Totals();
    results.rows = {nesso::EventTypeRow{.count = 3,
                                        .source = "app.log",
                                        .line = 12,
                                        .array_element = false,
                                        .text = "disk 3 failed",
                                        .key = "disk <*> failed",
                                        .first_seen = 7,
                                        .last_seen = 90},
                    nesso::EventTypeRow{.count = 1,
                                        .source = "rows.json",
                                        .line = 4,
                                        .array_element = true,
                                        .text = "say \"hi\"\n",
                                        .key = "say \"hi\"\n",
                                        .first_seen = 2000,
                                        .last_seen = 2000}};
    CHECK(
        nesso::cli::RenderOverviewJson(results, nesso::EventOrder::Rare, nesso::cli::ValueDisplay::Shown, 8192) ==
        R"({"schema_version":2,"record":"overview","by":"rare","lines":2000,"types":146,"rows":[)"
        R"({"rank":1,"count":3,"first_seen":7,"last_seen":90,"source":"app.log","line":12,"text":"disk 3 failed"},)"
        R"({"rank":2,"count":1,"first_seen":2000,"last_seen":2000,"source":"rows.json","line":4,"text":"say \"hi\"\n"}],)"
        R"("omitted":144,"truncated":false})");
    CHECK(nesso::cli::RenderOverviewJson(results, nesso::EventOrder::New, nesso::cli::ValueDisplay::Shown, 8192)
              .starts_with(R"({"schema_version":2,"record":"overview","by":"new","lines":2000,)"));
}

TEST_CASE("the compact overview masks text under privacy and has no key", "[overview][mcp][privacy]")
{
    nesso::OverviewResults results = Totals();
    results.rows = {nesso::EventTypeRow{.count = 3,
                                        .source = "app.log",
                                        .line = 12,
                                        .array_element = false,
                                        .text = "mail to alice@example.org failed 3 times",
                                        .key = "mail to alice@example.org failed <*> times",
                                        .first_seen = 7,
                                        .last_seen = 90}};
    const std::string masked =
        nesso::cli::RenderOverviewJson(results, nesso::EventOrder::Rare, nesso::cli::ValueDisplay::Masked, 8192);
    CHECK(masked ==
          R"({"schema_version":2,"record":"overview","by":"rare","lines":2000,"types":146,"source":"app.log","rows":[)"
          R"({"rank":1,"count":3,"first_seen":7,"last_seen":90,"line":12,"text":"mail to <*> failed <*> times"}],)"
          R"("omitted":145,"truncated":false})");
    CHECK_FALSE(masked.contains("\"key\""));
    CHECK_FALSE(masked.contains("alice"));
    CHECK(Compact(results, 8192).contains(R"("text":"mail to alice@example.org failed 3 times")"));
}

TEST_CASE("the compact overview replaces invalid utf-8 and may list no rows", "[overview][mcp]")
{
    const nesso::OverviewResults results = Results({Row("a\xFF.log", 1, "bad \xC3 end \xC3\xA9")}, 1);
    CHECK(Compact(results, 8192) ==
          "{\"schema_version\":2,\"record\":\"overview\",\"by\":\"rare\",\"lines\":100,\"types\":1,"
          "\"source\":\"a\xEF\xBF\xBD.log\",\"rows\":["
          "{\"rank\":1,\"count\":1,\"first_seen\":1,\"last_seen\":1,"
          "\"line\":1,\"text\":\"bad \xEF\xBF\xBD end \xC3\xA9\"}],\"omitted\":0,\"truncated\":false}");

    CHECK(
        Compact(Results({}, 7), 8192) ==
        R"({"schema_version":2,"record":"overview","by":"rare","lines":100,"types":7,"rows":[],"omitted":7,"truncated":false})");
}

TEST_CASE("a row that ends exactly at max_bytes is kept whole", "[overview][mcp][budget]")
{
    const nesso::OverviewResults results = Results({Row("app.log", 1, "abcdef")}, 1);
    const std::string whole = Compact(results, WIDE_OPEN);
    CHECK(whole.ends_with(R"("text":"abcdef"}],"omitted":0,"truncated":false})"));
    CHECK(Compact(results, whole.size()) == whole);
}

TEST_CASE("max_bytes shortens the text of the row that would pass it", "[overview][mcp][budget]")
{
    const nesso::OverviewResults results = Results({Row("app.log", 1, "abcdef")}, 1);
    const std::string whole = Compact(results, WIDE_OPEN);

    // "true" is a byte shorter than "false", but a truncated text is always
    // shorter than the whole one, so one byte over still drops a character.
    const std::string one_over = Compact(results, whole.size() - 1);
    CHECK(one_over.ends_with(R"("text":"abcde"}],"omitted":0,"truncated":true})"));
    CHECK(one_over.size() == whole.size() - 2);

    const std::string three_over = Compact(results, whole.size() - 3);
    CHECK(three_over.ends_with(R"("text":"abcd"}],"omitted":0,"truncated":true})"));
    CHECK(three_over.size() == whole.size() - 3);
}

TEST_CASE("a shortened text ends on a code point and an escape boundary", "[overview][mcp][budget]")
{
    // Each e-acute is two bytes, so a cut of one byte removes a whole one.
    const nesso::OverviewResults accents = Results({Row("app.log", 1, "\xC3\xA9\xC3\xA9\xC3\xA9")}, 1);
    const std::string whole = Compact(accents, WIDE_OPEN);
    const std::string cut = Compact(accents, whole.size() - 2);
    CHECK(cut.size() <= whole.size() - 2);
    const nlohmann::json parsed = nlohmann::json::parse(cut);
    CHECK(parsed["rows"][0]["text"] == "\xC3\xA9\xC3\xA9");
    CHECK(parsed["truncated"] == true);

    // A quote is two bytes escaped. It is kept whole or left out.
    const nesso::OverviewResults quoted = Results({Row("app.log", 1, "a\"b")}, 1);
    const std::string full = Compact(quoted, WIDE_OPEN);
    CHECK(nlohmann::json::parse(Compact(quoted, full.size() - 2))["rows"][0]["text"] == "a\"");
    const std::string no_quote = Compact(quoted, full.size() - 3);
    CHECK(no_quote.size() <= full.size() - 3);
    CHECK(nlohmann::json::parse(no_quote)["rows"][0]["text"] == "a");

    // A control character is six bytes escaped.
    const nesso::OverviewResults control = Results({Row("app.log", 1, "ab\x01")}, 1);
    const std::string escaped = Compact(control, WIDE_OPEN);
    CHECK(escaped.contains(R"("text":"ab\u0001")"));
    CHECK(nlohmann::json::parse(Compact(control, escaped.size() - 1))["rows"][0]["text"] == "ab");
}

TEST_CASE("max_bytes leaves out a row that does not fit with empty text, and every later row",
          "[overview][mcp][budget]")
{
    const std::string long_source = std::string(600, 's') + ".log";
    const nesso::OverviewResults results =
        Results({Row("a.log", 1, "first"), Row(long_source, 2, "second"), Row("c.log", 3, "third")}, 5);
    const std::string capped = Compact(results, 512);
    CHECK(capped.size() <= 512);
    CHECK(capped.ends_with(R"("text":"first"}],"omitted":4,"truncated":true})"));
    CHECK_FALSE(capped.contains("third"));

    CHECK(
        Compact(Results({Row(long_source, 1, "x"), Row("a.log", 2, "y")}, 2), 512) ==
        R"({"schema_version":2,"record":"overview","by":"rare","lines":100,"types":2,"rows":[],"omitted":2,"truncated":true})");

    // Room for the row with an empty text and nothing more.
    const nesso::OverviewResults single = Results({Row("a.log", 1, "xyz")}, 1);
    const std::string whole = Compact(single, WIDE_OPEN);
    const std::string empty_text = Compact(single, whole.size() - 4);
    CHECK(empty_text.ends_with(R"("text":""}],"omitted":0,"truncated":true})"));
    CHECK(empty_text.size() == whole.size() - 4);
    CHECK(
        Compact(single, whole.size() - 5) ==
        R"({"schema_version":2,"record":"overview","by":"rare","lines":100,"types":1,"rows":[],"omitted":1,"truncated":true})");
}

TEST_CASE("the compact overview repeats its bytes and stays within max_bytes", "[overview][mcp][budget]")
{
    std::vector<nesso::EventTypeRow> rows;
    for (std::uint64_t index = 1; index <= 40; ++index)
    {
        rows.push_back(Row("app.log", index, "event number " + std::to_string(index) + " \xC3\xA9\xE2\x82\xAC"));
    }
    const nesso::OverviewResults results = Results(std::move(rows), 60);
    for (const std::size_t budget : {std::size_t{512}, std::size_t{1000}, std::size_t{2345}, WIDE_OPEN})
    {
        const std::string first = Compact(results, budget);
        CHECK(first == Compact(results, budget));
        CHECK(first.size() <= budget);
        const nlohmann::json parsed = nlohmann::json::parse(first);
        CHECK(parsed["omitted"].get<std::size_t>() == 60 - parsed["rows"].size());
        CHECK(parsed["truncated"].get<bool>() == (budget != WIDE_OPEN));
    }
}

TEST_CASE("two sources put source on every row and none at the top", "[overview][mcp]")
{
    const std::string object =
        Compact(Results({Row("a.log", 1, "one"), Row("b.log", 2, "two"), Row("a.log", 3, "three")}, 3), WIDE_OPEN);
    CHECK(object == R"({"schema_version":2,"record":"overview","by":"rare","lines":100,"types":3,"rows":[)"
                    R"({"rank":1,"count":1,"first_seen":1,"last_seen":1,"source":"a.log","line":1,"text":"one"},)"
                    R"({"rank":2,"count":1,"first_seen":2,"last_seen":2,"source":"b.log","line":2,"text":"two"},)"
                    R"({"rank":3,"count":1,"first_seen":3,"last_seen":3,"source":"a.log","line":3,"text":"three"}],)"
                    R"("omitted":0,"truncated":false})");
    CHECK_FALSE(object.contains("\"kind\""));
}

TEST_CASE("one shared source is named once, after types", "[overview][mcp]")
{
    const std::string object = Compact(Results({Row("a.log", 1, "one"), Row("a.log", 2, "two")}, 2), WIDE_OPEN);
    CHECK(object ==
          R"({"schema_version":2,"record":"overview","by":"rare","lines":100,"types":2,"source":"a.log","rows":[)"
          R"({"rank":1,"count":1,"first_seen":1,"last_seen":1,"line":1,"text":"one"},)"
          R"({"rank":2,"count":1,"first_seen":2,"last_seen":2,"line":2,"text":"two"}],"omitted":0,"truncated":false})");
}

TEST_CASE("a source longer than max_bytes prints no row and no source key", "[overview][mcp][budget]")
{
    const std::string long_source = std::string(600, 's') + ".log";
    CHECK(
        Compact(Results({Row(long_source, 1, "x"), Row(long_source, 2, "y")}, 2), 512) ==
        R"({"schema_version":2,"record":"overview","by":"rare","lines":100,"types":2,"rows":[],"omitted":2,"truncated":true})");
}

TEST_CASE("one row ending exactly at max_bytes with the shared source is kept whole", "[overview][mcp][budget]")
{
    const nesso::OverviewResults results = Results({Row("shared.log", 4, "abc")}, 1);
    const std::string whole = Compact(results, WIDE_OPEN);
    CHECK(whole ==
          R"({"schema_version":2,"record":"overview","by":"rare","lines":100,"types":1,"source":"shared.log","rows":[)"
          R"({"rank":1,"count":1,"first_seen":4,"last_seen":4,"line":4,"text":"abc"}],"omitted":0,"truncated":false})");
    CHECK(Compact(results, whole.size()) == whole);
    // One byte less cuts the text, and the source stays with the row.
    const std::string cut = Compact(results, whole.size() - 1);
    CHECK(cut.contains(R"("types":1,"source":"shared.log","rows":[)"));
    CHECK(cut.ends_with(R"("text":"ab"}],"omitted":0,"truncated":true})"));
}

TEST_CASE("a row that is not printed decides the layout too", "[overview][mcp][budget]")
{
    const nesso::OverviewResults results = Results({Row("a.log", 1, "first"), Row("b.log", 2, "second")}, 2);
    const std::string first_only = Compact(Results({Row("a.log", 1, "first")}, 2), WIDE_OPEN);
    // Room for the first row with its own source, and not for the second.
    const std::string capped = Compact(results, first_only.size() + std::string(R"(,"source":"a.log")").size());
    CHECK(capped.contains(R"("types":2,"rows":[{"rank":1,"count":1,"first_seen":1,"last_seen":1,"source":"a.log",)"));
    CHECK_FALSE(capped.contains("b.log"));
    CHECK(capped.ends_with(R"(}],"omitted":1,"truncated":true})"));
}

TEST_CASE("no rows means no source key", "[overview][mcp]")
{
    CHECK_FALSE(Compact(Results({}, 7), WIDE_OPEN).contains("source"));
}

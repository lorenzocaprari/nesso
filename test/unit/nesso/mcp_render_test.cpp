// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/mcp_render.hpp>
#include <cli/render_json.hpp>
#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace
{

using nesso::cli::ValueDisplay;

auto Match(std::string source, std::uint64_t line, std::string text, std::uint32_t occurrences = 1, float score = 0.0F)
    -> nesso::TextMatch
{
    nesso::TextMatch match;
    match.source = std::move(source);
    match.line = line;
    match.text = std::move(text);
    match.occurrences = occurrences;
    match.score = score;
    return match;
}

// A match ranked in `mode` (`hybrid`, `dense`, or `lexical`).
auto Ranked(std::string mode, std::uint64_t line, float score, std::uint32_t occurrences = 1) -> nesso::TextMatch
{
    nesso::TextMatch match = Match("app.log", line, "payment timeout", occurrences, score);
    match.mode = std::move(mode);
    return match;
}

auto Results(std::vector<nesso::TextMatch> matches) -> nesso::TextResults
{
    nesso::TextResults results;
    results.matches = std::move(matches);
    return results;
}

auto Shown(const nesso::TextResults &results, bool group = false) -> std::string
{
    return nesso::cli::RenderCompactRows(results, group, ValueDisplay::Shown);
}

} // namespace

TEST_CASE("one source is named once, before its rows", "[mcp_render]")
{
    const auto results = Results(
        {Match("/srv/logs/app.log", 12, "payment timeout", 1, 0.8F), Match("/srv/logs/app.log", 3, "payment retry")});
    CHECK(Shown(results) == "== /srv/logs/app.log\n12:0.80:payment timeout\n3:0.00:payment retry");
}

TEST_CASE("a header line comes again whenever the source changes", "[mcp_render]")
{
    const auto results = Results({Match("/srv/logs/app.log", 12, "payment timeout on node <*>", 4, 7.125F),
                                  Match("/srv/logs/app.log", 3, "payment retry scheduled", 1, 6.5F),
                                  Match("/srv/logs/db.log", 7, "connection reset by peer", 1, 5.004F),
                                  Match("/srv/logs/app.log", 40, "payment declined", 1, -0.25F)});
    CHECK(Shown(results, true) == "== /srv/logs/app.log\n"
                                  "12:7.13:payment timeout on node <*> x4\n"
                                  "3:6.50:payment retry scheduled\n"
                                  "== /srv/logs/db.log\n"
                                  "7:5.00:connection reset by peer\n"
                                  "== /srv/logs/app.log\n"
                                  "40:-0.25:payment declined");
}

TEST_CASE("group appends xN only for a group of more than one line", "[mcp_render]")
{
    const auto results = Results({Match("a.log", 1, "one", 1, 2.0F), Match("a.log", 2, "four", 4, 1.5F)});
    CHECK(Shown(results, true) == "== a.log\n1:2.00:one\n2:1.50:four x4");
    // Without group, occurrences counts exact duplicates and prints nothing.
    const auto duplicates = Results({Match("a.log", 5, "same", 3, 0.315F)});
    CHECK(Shown(duplicates, false) == "== a.log\n5:0.32:same");
}

TEST_CASE("no match renders an empty block", "[mcp_render]")
{
    CHECK(Shown(Results({})).empty());
    CHECK(nesso::cli::RenderCompactRows(Results({}), true, ValueDisplay::Masked).empty());
}

TEST_CASE("control characters, line separators, and C1 controls become one space each", "[mcp_render]")
{
    std::string text = "a\nb\tc\rd";
    text += '\x1B';
    text += 'e';
    text.push_back('\0');
    text += "f\x7Fg\xC2\x85h\xE2\x80\xA8i\xE2\x80\xA9j";
    const auto results = Results({Match("a.log", 1, text)});
    CHECK(Shown(results) == "== a.log\n1:0.00:a b c d e f g h i j");

    CHECK(nesso::cli::OneLine("\xC2\x80\xC2\x9F") == "  ");
    // Printable code points that share a lead byte stay.
    CHECK(nesso::cli::OneLine("nbsp\xC2\xA0 dash\xE2\x80\x94 permille\xE2\x80\xB0") ==
          "nbsp\xC2\xA0 dash\xE2\x80\x94 permille\xE2\x80\xB0");
    CHECK(nesso::cli::OneLine("caf\xC3\xA9 ~") == "caf\xC3\xA9 ~");
    // A lead byte at the end is copied, not read past.
    CHECK(nesso::cli::OneLine("end\xC2") == "end\xC2");
    CHECK(nesso::cli::OneLine("").empty());
}

TEST_CASE("invalid utf-8 becomes U+FFFD in text and source", "[mcp_render]")
{
    const auto results = Results({Match("a\xFF.log", 1, "bad \xFF and cut \xE2\x82")});
    CHECK(Shown(results) == "== a\xEF\xBF\xBD.log\n1:0.00:bad \xEF\xBF\xBD and cut \xEF\xBF\xBD");
}

TEST_CASE("a source with a newline prints a one-line header", "[mcp_render]")
{
    const auto results = Results({Match("odd\nname.log", 2, "x")});
    CHECK(Shown(results) == "== odd name.log\n2:0.00:x");
}

TEST_CASE("a text that looks like a header stays a row", "[mcp_render]")
{
    const auto results = Results({Match("a.log", 5, "== /x", 1, 3.0F), Match("a.log", 6, "1.00:x")});
    CHECK(Shown(results) == "== a.log\n5:3.00:== /x\n6:0.00:1.00:x");
}

TEST_CASE("masked rows print the template and the same text as the json row", "[mcp_render][privacy]")
{
    nesso::TextMatch match = Match("app.log", 1, "login alice@example.org from 10.0.0.7 on dn228");
    match.trace_id = "4bf92f3577b34da6a3ce929d0e0e4736";
    match.span_id = "00f067aa0ba902b7";
    const auto results = Results({match});

    const std::string masked = nesso::cli::RenderCompactRows(results, false, ValueDisplay::Masked);
    CHECK(masked == "== app.log\n1:0.00:login <*> from <*> on <*>");
    for (const char *secret : {"alice", "example.org", "10.0.0.7", "dn228"})
    {
        CHECK_FALSE(masked.contains(secret));
    }

    const std::string shown = Shown(results);
    CHECK(shown == "== app.log\n1:0.00:login alice@example.org from 10.0.0.7 on dn228");
    // Ids are never printed in text rows.
    CHECK_FALSE(shown.contains("4bf92f3577b34da6a3ce929d0e0e4736"));
    CHECK_FALSE(shown.contains("00f067aa0ba902b7"));

    CHECK(nesso::cli::PrintedText(match.text, ValueDisplay::Masked) == "login <*> from <*> on <*>");
    CHECK(nesso::cli::PrintedText(match.text, ValueDisplay::Shown) == match.text);
}

TEST_CASE("a row score has two decimals, rounded half away from zero", "[mcp_render][score]")
{
    using nesso::cli::FormatRowScore;
    CHECK(FormatRowScore(0.0F) == "0.00");
    CHECK(FormatRowScore(0.004F) == "0.00");
    CHECK(FormatRowScore(0.005F) == "0.01");
    CHECK(FormatRowScore(0.015F) == "0.02");
    CHECK(FormatRowScore(0.5F) == "0.50");
    CHECK(FormatRowScore(1.0F) == "1.00");
    CHECK(FormatRowScore(1.995F) == "2.00");
    CHECK(FormatRowScore(4.994F) == "4.99");
    CHECK(FormatRowScore(4.995F) == "5.00");
    CHECK(FormatRowScore(9.999F) == "10.00");
    CHECK(FormatRowScore(99.995F) == "100.00");
    CHECK(FormatRowScore(12.3456F) == "12.35");
    CHECK(FormatRowScore(7.12F) == "7.12");
    CHECK(FormatRowScore(123456.79F) == "123456.79");
    CHECK(FormatRowScore(1e20F) == "100000000000000000000.00");
    CHECK(FormatRowScore(3.4028235e38F) == "340282350000000000000000000000000000000.00");
    CHECK(FormatRowScore(1e-30F) == "0.00");
}

TEST_CASE("a negative row score has a minus sign, and never -0.00", "[mcp_render][score]")
{
    using nesso::cli::FormatRowScore;
    CHECK(FormatRowScore(-0.0F) == "0.00");
    CHECK(FormatRowScore(-0.004F) == "0.00");
    CHECK(FormatRowScore(-0.005F) == "-0.01");
    CHECK(FormatRowScore(-0.25F) == "-0.25");
    CHECK(FormatRowScore(-1.995F) == "-2.00");
    CHECK(FormatRowScore(-3.14159F) == "-3.14");
    CHECK(FormatRowScore(-1e-30F) == "0.00");
    CHECK(FormatRowScore(-123456.79F) == "-123456.79");
    for (const float score : {0.0F, 0.004F, 1.995F, -0.005F, 12.3456F, -7.5F})
    {
        CHECK_FALSE(FormatRowScore(score).starts_with('+'));
        CHECK(FormatRowScore(score) == FormatRowScore(score));
    }
}

TEST_CASE("the same results render the same bytes", "[mcp_render]")
{
    const auto results = Results({Match("b.log", 9, "nine", 2, 1.995F), Match("a.log", 1, "one", 1, -0.004F)});
    const std::string first = nesso::cli::RenderCompactRows(results, true, ValueDisplay::Masked);
    CHECK(first == nesso::cli::RenderCompactRows(results, true, ValueDisplay::Masked));
    CHECK(first == "== b.log\n9:2.00:nine x2\n== a.log\n1:0.00:one");
}

TEST_CASE("the weak-match threshold is 5.00", "[mcp_render][footer]")
{
    STATIC_CHECK(nesso::cli::WEAK_MATCH_SCORE == 5.0F);
    CHECK(nesso::cli::FormatRowScore(nesso::cli::WEAK_MATCH_SCORE) == "5.00");
}

TEST_CASE("a hybrid block whose best score is under 5.00 ends with the weak-match line", "[mcp_render][footer]")
{
    const auto results = Results({Ranked("hybrid", 12, 4.2F), Ranked("hybrid", 3, 3.875F)});
    CHECK(nesso::cli::WeakMatchFooter(results) ==
          "Weak matches: best score 4.20 is under 5.00; try other words or overview.");
    CHECK(Shown(results) == "== app.log\n"
                            "12:4.20:payment timeout\n"
                            "3:3.88:payment timeout\n"
                            "Weak matches: best score 4.20 is under 5.00; try other words or overview.");
    // Masked or shown, the footer is the same last line.
    CHECK(nesso::cli::RenderCompactRows(results, false, ValueDisplay::Masked)
              .ends_with("\nWeak matches: best score 4.20 is under 5.00; try other words or overview."));
}

TEST_CASE("the first row decides the footer, not a later one", "[mcp_render][footer]")
{
    // Rows are in rank order, so the first is the best.
    CHECK(nesso::cli::WeakMatchFooter(Results({Ranked("hybrid", 1, 6.0F), Ranked("hybrid", 2, 1.0F)})).empty());
    CHECK(nesso::cli::WeakMatchFooter(Results({Ranked("hybrid", 1, -0.5F), Ranked("hybrid", 2, -1.0F)})) ==
          "Weak matches: best score -0.50 is under 5.00; try other words or overview.");
    CHECK(nesso::cli::WeakMatchFooter(Results({Ranked("hybrid", 1, 0.0F)})) ==
          "Weak matches: best score 0.00 is under 5.00; try other words or overview.");
}

TEST_CASE("no weak-match line at 5.00 and above", "[mcp_render][footer]")
{
    for (const float score : {5.0F, 5.004F, 5.25F, 12.0F})
    {
        const auto results = Results({Ranked("hybrid", 1, score)});
        CHECK(nesso::cli::WeakMatchFooter(results).empty());
        CHECK_FALSE(Shown(results).contains("Weak matches"));
    }
}

TEST_CASE("the footer compares the raw score, not the printed one", "[mcp_render][footer]")
{
    // 4.995 prints as 5.00 but is under the threshold, so the line still comes.
    CHECK(nesso::cli::WeakMatchFooter(Results({Ranked("hybrid", 1, 4.995F)})) ==
          "Weak matches: best score 5.00 is under 5.00; try other words or overview.");
    CHECK(nesso::cli::WeakMatchFooter(Results({Ranked("hybrid", 1, 4.99F)})) ==
          "Weak matches: best score 4.99 is under 5.00; try other words or overview.");
}

TEST_CASE("dense and lexical blocks have no weak-match line", "[mcp_render][footer]")
{
    for (const char *mode : {"dense", "lexical"})
    {
        const auto results = Results({Ranked(mode, 1, 0.42F), Ranked(mode, 2, 0.1F)});
        CHECK(nesso::cli::WeakMatchFooter(results).empty());
        CHECK(Shown(results) == "== app.log\n1:0.42:payment timeout\n2:0.10:payment timeout");
    }
}

TEST_CASE("no match has no weak-match line", "[mcp_render][footer]")
{
    CHECK(nesso::cli::WeakMatchFooter(Results({})).empty());
    CHECK(Shown(Results({})).empty());
}

TEST_CASE("with group, the best group's score decides the footer", "[mcp_render][footer]")
{
    const auto weak = Results({Ranked("hybrid", 4, 2.5F, 3), Ranked("hybrid", 9, 1.25F)});
    CHECK(Shown(weak, true) == "== app.log\n"
                               "4:2.50:payment timeout x3\n"
                               "9:1.25:payment timeout\n"
                               "Weak matches: best score 2.50 is under 5.00; try other words or overview.");
    const auto strong = Results({Ranked("hybrid", 4, 7.5F, 3), Ranked("hybrid", 9, 1.25F)});
    CHECK(Shown(strong, true) == "== app.log\n4:7.50:payment timeout x3\n9:1.25:payment timeout");
}

TEST_CASE("a two-source weak block names each source and ends with one footer", "[mcp_render][footer]")
{
    nesso::TextMatch other = Ranked("hybrid", 7, 1.5F);
    other.source = "db.log";
    const auto results = Results({Ranked("hybrid", 12, 3.0F), other, Ranked("hybrid", 40, 1.0F)});
    const std::string first = Shown(results);
    CHECK(first == "== app.log\n"
                   "12:3.00:payment timeout\n"
                   "== db.log\n"
                   "7:1.50:payment timeout\n"
                   "== app.log\n"
                   "40:1.00:payment timeout\n"
                   "Weak matches: best score 3.00 is under 5.00; try other words or overview.");
    CHECK(first == Shown(results));
}

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/render_text.hpp>
#include <cli/value_display.hpp>
#include <nesso/nesso.hpp>

#include <string>

TEST_CASE("terminal text escapes ASCII controls", "[text][terminal]")
{
    std::string input = "plain";
    input.push_back('\0');
    input.push_back('\t');
    input.push_back('\r');
    input.append("\x1B[2J");
    input.push_back('\x07');
    input.push_back('\x7F');

    CHECK(nesso::cli::EscapeTerminalControls(input) == "plain\\x00\\x09\\x0D\\x1B[2J\\x07\\x7F");
}

TEST_CASE("terminal text escapes C1 controls and invalid UTF-8", "[text][terminal]")
{
    std::string input = "c1:";
    input.append("\xC2\x9B");
    input.append(",valid:");
    input.append("\xC3\xA9");
    input.append(",invalid:");
    input.push_back('\x9B');
    input.append("\xC0\x80");

    CHECK(nesso::cli::EscapeTerminalControls(input) == "c1:\\u009B,valid:\xC3\xA9,invalid:\\x9B\\xC0\\x80");
}

TEST_CASE("a model mismatch message escapes the stored and loaded values", "[text][terminal]")
{
    nesso::Error error{.kind = nesso::ErrorKind::CorpusRead,
                       .cause = nesso::ErrorCause::ModelMismatch,
                       .path = "old.nesso",
                       .note = {},
                       .stale_sources = {},
                       .bundle_skips = {},
                       .policy_mismatch = false,
                       .corpus_version = {},
                       .model_mismatch = {}};
    CHECK(nesso::cli::FormatErrorMessage(error) == nesso::Message(error));
    error.model_mismatch = nesso::ModelMismatchDetail{.key = "model.id", .stored = "evil\x1B[2J", .loaded = "mini\x07"};
    CHECK(nesso::cli::FormatErrorMessage(error) ==
          "Error: failed to read the corpus 'old.nesso': the corpus was built with a different model (model.id: "
          "stored evil\\x1B[2J, loaded mini\\x07); re-run nesso index");
}

TEST_CASE("an error message takes the option that names the JSON field", "[text][terminal]")
{
    nesso::Error error;
    error.kind = nesso::ErrorKind::EmptyInput;
    error.cause = nesso::ErrorCause::NothingIndexable;
    error.path = "rows.jsonl";
    error.missing_field_lines = 2;
    CHECK(nesso::cli::FormatErrorMessage(error) == nesso::Message(error));
    CHECK(nesso::cli::FormatErrorMessage(error, "json_field") ==
          "nothing to search in 'rows.jsonl': no indexable lines; 2 lines have no \"message\" field (set "
          "json_field)");
}

TEST_CASE("text rows keep the four final formats byte for byte", "[text][row]")
{
    nesso::TextResults results;
    const nesso::TextMatch line{.source = "app.log",
                                .line = 12,
                                .score = 0.81234F,
                                .text = "disk full",
                                .array_element = false,
                                .occurrences = 3};
    const nesso::TextMatch element{
        .source = "rows.json", .line = 4, .score = -0.25F, .text = "only", .array_element = true, .occurrences = 1};

    CHECK(nesso::cli::FormatTextRow(results, line) == "line 12: 0.8123: disk full");
    CHECK(nesso::cli::FormatTextRow(results, element) == "element 4: -0.2500: only");

    results.multiple_sources = true;
    CHECK(nesso::cli::FormatTextRow(results, line) == "app.log:line 12: 0.8123: disk full");

    results.grouped = true;
    CHECK(nesso::cli::FormatTextRow(results, line) == "app.log:line 12 (3): 0.8123: disk full");

    results.multiple_sources = false;
    CHECK(nesso::cli::FormatTextRow(results, line) == "line 12 (3): 0.8123: disk full");
}

TEST_CASE("text rows prefix stdin and archive members and escape both fields", "[text][row]")
{
    const nesso::TextResults results;
    const nesso::TextMatch from_stdin{
        .source = "-", .line = 1, .score = 1.0F, .text = "a\x1B[2Jb", .array_element = false, .occurrences = 1};
    const nesso::TextMatch member{.source = "bundle.tgz:var/log/\x07syslog",
                                  .line = 2,
                                  .score = 0.5F,
                                  .text = "tab\there",
                                  .array_element = false,
                                  .occurrences = 1};

    CHECK(nesso::cli::FormatTextRow(results, from_stdin) == "-:line 1: 1.0000: a\\x1B[2Jb");
    CHECK(nesso::cli::FormatTextRow(results, member) == "bundle.tgz:var/log/\\x07syslog:line 2: 0.5000: tab\\x09here");
}

TEST_CASE("trace headers and rows follow the match row shape", "[text][trace]")
{
    nesso::TextResults results;
    const nesso::TraceRow row{.source = "a.jsonl", .line = 3, .array_element = true, .text = "x\ty", .span_id = {}};
    CHECK(nesso::cli::FormatTraceRow(results, row) == "element 3: x\\x09y");
    results.multiple_sources = true;
    CHECK(nesso::cli::FormatTraceRow(results, row) == "a.jsonl:element 3: x\\x09y");
    CHECK(nesso::cli::FormatTraceHeader({.trace_id = "abc", .rank = 2, .rows = {}}) == "trace abc (rank 2):");
}

TEST_CASE("masked text rows print the template and keep the row shape", "[text][privacy]")
{
    using nesso::cli::ValueDisplay;
    nesso::TextResults results;
    const nesso::TextMatch line{.source = "app.log",
                                .line = 12,
                                .score = 0.81234F,
                                .text = "login alice@example.org from 10.0.0.7 on dn228\x1B",
                                .array_element = false,
                                .occurrences = 3};
    CHECK(nesso::cli::FormatTextRow(results, line, ValueDisplay::Shown) == nesso::cli::FormatTextRow(results, line));
    CHECK(nesso::cli::FormatTextRow(results, line, ValueDisplay::Masked) ==
          "line 12: 0.8123: login <*> from <*> on <*>\\x1B");
    results.multiple_sources = true;
    results.grouped = true;
    CHECK(nesso::cli::FormatTextRow(results, line, ValueDisplay::Masked) ==
          "app.log:line 12 (3): 0.8123: login <*> from <*> on <*>\\x1B");

    const nesso::TraceRow row{
        .source = "a.jsonl", .line = 3, .array_element = true, .text = "user 42 at 10.0.0.1", .span_id = "def"};
    CHECK(nesso::cli::FormatTraceRow(results, row, ValueDisplay::Masked) == "a.jsonl:element 3: user <*> at <*>");
    CHECK(nesso::cli::FormatMaskedTraceHeader({.trace_id = "abc", .rank = 2, .rows = {}}, 4) == "trace 4 (rank 2):");

    const nesso::EventTypeRow type{.count = 2,
                                   .source = "app.log",
                                   .line = 5,
                                   .array_element = false,
                                   .text = "disk 3 failed on dn228",
                                   .key = "disk <*> failed on <*>",
                                   .first_seen = 1,
                                   .last_seen = 9};
    CHECK(nesso::cli::FormatEventTypeRow(type, ValueDisplay::Masked) == "app.log:line 5 (2): disk <*> failed on <*>");
    CHECK(nesso::cli::FormatEventTypeRow(type, ValueDisplay::Shown) == nesso::cli::FormatEventTypeRow(type));
}

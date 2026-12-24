// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <nesso/error_map.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

TEST_CASE("layer errors map onto a cause", "[nesso][error]")
{
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::FileOpenFailure) == nesso::ErrorCause::FileOpen);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::UnsupportedFormat) == nesso::ErrorCause::UnsupportedFormat);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::BinaryFile) == nesso::ErrorCause::BinaryFile);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::CorruptGzip) == nesso::ErrorCause::CorruptGzip);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::CorruptArchive) == nesso::ErrorCause::CorruptArchive);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::EncryptedArchive) == nesso::ErrorCause::EncryptedArchive);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::ArchiveEntryLimit) == nesso::ErrorCause::ArchiveLimit);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::ArchiveTotalLimit) == nesso::ErrorCause::ArchiveLimit);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::ArchiveCountLimit) == nesso::ErrorCause::ArchiveLimit);
    REQUIRE(nesso::CauseOf(nesso::parser::ParseError::ArchiveRatioLimit) == nesso::ErrorCause::ArchiveLimit);

    REQUIRE(nesso::CauseOf(nesso::embed::EmbedError::VocabLoadFailure) == nesso::ErrorCause::VocabLoad);
    REQUIRE(nesso::CauseOf(nesso::embed::EmbedError::TokenizationFailure) == nesso::ErrorCause::Tokenization);
    REQUIRE(nesso::CauseOf(nesso::embed::EmbedError::ModelLoadFailure) == nesso::ErrorCause::ModelLoad);
    REQUIRE(nesso::CauseOf(nesso::embed::EmbedError::InferenceFailure) == nesso::ErrorCause::Inference);
    REQUIRE(nesso::CauseOf(nesso::embed::EmbedError::InvalidInput) == nesso::ErrorCause::InvalidInput);

    REQUIRE(nesso::CauseOf(nesso::core::EngineError::FileOpenFailure) == nesso::ErrorCause::FileOpen);
    REQUIRE(nesso::CauseOf(nesso::core::EngineError::MismatchedDimensions) == nesso::ErrorCause::MismatchedDimensions);
    REQUIRE(nesso::CauseOf(nesso::core::EngineError::DatabaseNotInitialized) == nesso::ErrorCause::EmptyEmbedding);
    REQUIRE(nesso::CauseOf(nesso::core::EngineError::CorruptDatabase) == nesso::ErrorCause::CorruptFile);
    REQUIRE(nesso::CauseOf(nesso::core::EngineError::UnsupportedVersion) ==
            nesso::ErrorCause::UnsupportedCorpusVersion);
    REQUIRE(nesso::CauseOf(nesso::core::EngineError::LimitsExceeded) == nesso::ErrorCause::CorpusLimitsExceeded);
}

TEST_CASE("each cause has a readable phrase", "[nesso][error]")
{
    REQUIRE(nesso::Describe(nesso::ErrorCause::None).empty());
    REQUIRE(nesso::Describe(nesso::ErrorCause::FileOpen) == "could not open the file");
    REQUIRE(nesso::Describe(nesso::ErrorCause::UnsupportedFormat) == "unsupported format");
    REQUIRE(nesso::Describe(nesso::ErrorCause::BinaryFile) == "the file is binary");
    REQUIRE(nesso::Describe(nesso::ErrorCause::CorruptGzip) == "the gzip stream is truncated or corrupt");
    REQUIRE(nesso::Describe(nesso::ErrorCause::CorruptArchive) == "the archive is truncated or corrupt");
    REQUIRE(nesso::Describe(nesso::ErrorCause::EncryptedArchive) == "the archive is encrypted; decrypt it first");
    REQUIRE(nesso::Describe(nesso::ErrorCause::ArchiveLimit) == "an archive limit was exceeded");
    REQUIRE(nesso::Describe(nesso::ErrorCause::VocabLoad) == "could not load the vocabulary");
    REQUIRE(nesso::Describe(nesso::ErrorCause::Tokenization) == "could not tokenize the text");
    REQUIRE(nesso::Describe(nesso::ErrorCause::ModelLoad) == "could not load the model");
    REQUIRE(nesso::Describe(nesso::ErrorCause::Inference) == "inference failed");
    REQUIRE(nesso::Describe(nesso::ErrorCause::InvalidInput) == "the input is invalid");
    REQUIRE(nesso::Describe(nesso::ErrorCause::MismatchedDimensions) == "the embedding width does not match");
    REQUIRE(nesso::Describe(nesso::ErrorCause::EmptyEmbedding) == "the embedding is empty");
    REQUIRE(nesso::Describe(nesso::ErrorCause::CorruptFile) == "the file is corrupt");
    REQUIRE(nesso::Describe(nesso::ErrorCause::UnsupportedCorpusVersion) ==
            "the corpus format is not supported by this nesso; re-run nesso index");
    REQUIRE(nesso::Describe(nesso::ErrorCause::ModelMismatch) ==
            "the corpus was built with a different model; re-run nesso index");
    REQUIRE(nesso::Describe(nesso::ErrorCause::EmptyFile) == "the file is empty");
    REQUIRE(nesso::Describe(nesso::ErrorCause::NothingIndexable) == "no indexable lines");
    REQUIRE(nesso::Describe(nesso::ErrorCause::EmptyCorpus) == "the corpus is empty");
    REQUIRE(nesso::Describe(nesso::ErrorCause::OutputIsInput) == "the output is one of the inputs");
    REQUIRE(nesso::Describe(nesso::ErrorCause::OutputNotCorpus) ==
            "the file exists and is not a nesso corpus; remove it or pass another -o");
    REQUIRE(nesso::Describe(nesso::ErrorCause::CorpusLimitsExceeded) == "the corpus exceeds this nesso's limits");
    REQUIRE(nesso::Describe(nesso::ErrorCause::TooManyEventTypes) == "too many distinct event types");
}

TEST_CASE("each failure kind names itself", "[nesso][error]")
{
    const auto text = [](nesso::ErrorKind kind, nesso::ErrorCause cause) -> std::string
    {
        const nesso::Error error{.kind = kind,
                                 .cause = cause,
                                 .path = "in.log",
                                 .skipped_lines = 0,
                                 .note = {},
                                 .stale_sources = {},
                                 .bundle_skips = {},
                                 .policy_mismatch = false,
                                 .corpus_version = {},
                                 .model_mismatch = {}};
        return nesso::Message(error);
    };

    REQUIRE(text(nesso::ErrorKind::EmbedderLoad, nesso::ErrorCause::ModelLoad).contains("failed to load the embedder"));
    REQUIRE(text(nesso::ErrorKind::Parse, nesso::ErrorCause::UnsupportedFormat).contains("failed to parse"));
    REQUIRE(text(nesso::ErrorKind::Parse, nesso::ErrorCause::CorruptGzip)
                .contains("the gzip stream is truncated or corrupt"));
    nesso::Error limited{.kind = nesso::ErrorKind::Parse,
                         .cause = nesso::ErrorCause::ArchiveLimit,
                         .path = "bundle.tar.xz",
                         .note = "the archive entry count exceeds 2; raise the "
                                 "limit with --archive-max-entries",
                         .stale_sources = {},
                         .bundle_skips = {},
                         .policy_mismatch = false,
                         .corpus_version = {},
                         .model_mismatch = {}};
    REQUIRE(nesso::Message(limited).contains("the archive entry count exceeds 2"));
    REQUIRE(nesso::Message(limited).contains("--archive-max-entries"));
    nesso::Error encrypted{.kind = nesso::ErrorKind::Parse,
                           .cause = nesso::ErrorCause::EncryptedArchive,
                           .path = "secret.zip",
                           .note = "entry 'secret.log' is encrypted; decrypt it first",
                           .stale_sources = {},
                           .bundle_skips = {},
                           .policy_mismatch = false,
                           .corpus_version = {},
                           .model_mismatch = {}};
    REQUIRE(nesso::Message(encrypted).contains("entry 'secret.log' is encrypted"));
    REQUIRE(nesso::FormatBundleSkipSummary({.path = "mix.tar", .directories = 2, .binary = 1}) ==
            "Skipped 3 entries in 'mix.tar' (2 directories and 1 binary file).");
    REQUIRE(text(nesso::ErrorKind::Embed, nesso::ErrorCause::Inference).contains("failed to embed the input"));
    REQUIRE(text(nesso::ErrorKind::QueryEmbed, nesso::ErrorCause::Tokenization).contains("failed to embed the query"));
    REQUIRE(
        text(nesso::ErrorKind::IndexBuild, nesso::ErrorCause::EmptyEmbedding).contains("failed to build the index"));
    REQUIRE(text(nesso::ErrorKind::Search, nesso::ErrorCause::MismatchedDimensions).contains("failed to search"));
    REQUIRE(text(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::CorruptFile).contains("failed to read the corpus"));
    REQUIRE(text(nesso::ErrorKind::CorpusWrite, nesso::ErrorCause::FileOpen).contains("failed to write the corpus"));
    REQUIRE(
        text(nesso::ErrorKind::CorpusLoad, nesso::ErrorCause::EmptyEmbedding).contains("failed to load the corpus"));
    const std::string empty_file = text(nesso::ErrorKind::EmptyInput, nesso::ErrorCause::EmptyFile);
    REQUIRE(empty_file.contains("nothing to search"));
    REQUIRE(empty_file.contains("the file is empty"));
    REQUIRE(empty_file.contains("in.log"));
    REQUIRE(text(nesso::ErrorKind::NoMatches, nesso::ErrorCause::None).empty());
}

TEST_CASE("a zero-chunk index names the path and what to check", "[nesso][error]")
{
    const auto text = [](nesso::ErrorCause cause, std::string path) -> std::string
    {
        const nesso::Error error{.kind = nesso::ErrorKind::EmptyInput,
                                 .cause = cause,
                                 .path = std::move(path),
                                 .skipped_lines = 0,
                                 .note = "check the input path or --json-field",
                                 .stale_sources = {},
                                 .bundle_skips = {},
                                 .policy_mismatch = false,
                                 .corpus_version = {},
                                 .model_mismatch = {}};
        return nesso::Message(error);
    };

    REQUIRE(text(nesso::ErrorCause::EmptyFile, "empty.log") ==
            "no indexable lines in 'empty.log': the file is empty; check the "
            "input path or --json-field");
    REQUIRE(text(nesso::ErrorCause::EmptyFile, "") == "no indexable lines: the file is empty; check the input path or "
                                                      "--json-field");
    REQUIRE(text(nesso::ErrorCause::NothingIndexable, "rows.json") ==
            "no indexable lines in 'rows.json'; check the input path or "
            "--json-field");
    REQUIRE(text(nesso::ErrorCause::NothingIndexable, "") ==
            "no indexable lines; check the input path or --json-field");
}

TEST_CASE("an input with no indexable line names the missing JSON field", "[nesso][error]")
{
    const auto make = [](nesso::ErrorCause cause, std::string path, size_t missing, std::string note) -> nesso::Error
    {
        nesso::Error error;
        error.kind = nesso::ErrorKind::EmptyInput;
        error.cause = cause;
        error.path = std::move(path);
        error.missing_field_lines = missing;
        error.json_field = "message";
        error.note = std::move(note);
        return error;
    };

    const nesso::Error grep = make(nesso::ErrorCause::NothingIndexable, "rows.jsonl", 4, {});
    REQUIRE(nesso::Message(grep) == "nothing to search in 'rows.jsonl': no indexable lines; 4 lines have no "
                                    "\"message\" field (set --json-field)");
    REQUIRE(nesso::Message(grep, "json_field") == "nothing to search in 'rows.jsonl': no indexable lines; 4 lines "
                                                  "have no \"message\" field (set json_field)");
    REQUIRE(nesso::Message(make(nesso::ErrorCause::NothingIndexable, "rows.jsonl", 1, {})) ==
            "nothing to search in 'rows.jsonl': no indexable lines; 1 line has no \"message\" field (set "
            "--json-field)");
    REQUIRE(nesso::Message(make(nesso::ErrorCause::NothingIndexable, "", 2, {})) ==
            "nothing to search: no indexable lines; 2 lines have no \"message\" field (set --json-field)");

    nesso::Error custom = make(nesso::ErrorCause::NothingIndexable, "rows.jsonl", 2, {});
    custom.json_field = "body";
    REQUIRE(nesso::Message(custom).contains("2 lines have no \"body\" field"));

    nesso::Error sampled = custom;
    sampled.json_field = "traceId";
    sampled.json_field_explicit = true;
    sampled.field_sample_lines = 2;
    sampled.present_fields = {"body", "trace_id", "severity"};
    const std::string sampled_text = nesso::Message(sampled, "json_field");
    REQUIRE(sampled_text.contains("no \"traceId\" field"));
    REQUIRE(sampled_text.contains("top-level string fields: body, trace_id, severity"));
    REQUIRE_FALSE(sampled_text.contains("set json_field"));

    sampled.selected_field_not_string = true;
    REQUIRE(nesso::Message(sampled, "json_field").contains("\"traceId\" is present but not a string"));

    sampled.json_field_explicit = false;
    sampled.selected_field_not_string = false;
    sampled.present_fields_truncated = true;
    const std::string with_hint = nesso::Message(sampled, "json_field");
    REQUIRE(with_hint.contains("(set json_field)"));
    REQUIRE(with_hint.contains(", ..."));

    const std::string_view index_note = "check the input path or --json-field";
    REQUIRE(nesso::Message(make(nesso::ErrorCause::NothingIndexable, "rows.jsonl", 3, std::string{index_note})) ==
            "no indexable lines in 'rows.jsonl'; 3 lines have no \"message\" field (set --json-field)");
    REQUIRE(nesso::Message(make(nesso::ErrorCause::NothingIndexable, "", 3, std::string{index_note})) ==
            "no indexable lines; 3 lines have no \"message\" field (set --json-field)");

    // Only the case of lines skipped for a missing field gets the hint.
    REQUIRE(nesso::Message(make(nesso::ErrorCause::NothingIndexable, "rows.jsonl", 0, {})) ==
            "nothing to search in 'rows.jsonl': no indexable lines");
    REQUIRE(nesso::Message(make(nesso::ErrorCause::EmptyFile, "rows.jsonl", 2, {})) ==
            "nothing to search in 'rows.jsonl': the file is empty");
}

TEST_CASE("message text is byte-stable per kind and optional parts", "[nesso][error]")
{
    const auto make = [](nesso::ErrorKind kind, nesso::ErrorCause cause, std::filesystem::path path = "in.log",
                         std::string note = {}, std::optional<std::uint32_t> corpus_version = {}) -> nesso::Error
    {
        return nesso::Error{.kind = kind,
                            .cause = cause,
                            .path = std::move(path),
                            .skipped_lines = 0,
                            .note = std::move(note),
                            .stale_sources = {},
                            .bundle_skips = {},
                            .policy_mismatch = false,
                            .corpus_version = corpus_version,
                            .model_mismatch = {}};
    };

    REQUIRE(nesso::Message(make(nesso::ErrorKind::EmbedderLoad, nesso::ErrorCause::ModelLoad)) ==
            "Error: failed to load the embedder from 'in.log': could not load "
            "the model");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::EmbedderLoad, nesso::ErrorCause::ModelLoad, "models",
                                "tried models/model.onnx")) ==
            "Error: failed to load the embedder from 'models': could not load "
            "the model. tried models/model.onnx");

    REQUIRE(nesso::Message(make(nesso::ErrorKind::Parse, nesso::ErrorCause::UnsupportedFormat)) ==
            "Error: failed to parse 'in.log': unsupported format");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::Parse, nesso::ErrorCause::ArchiveLimit, "bundle.tar",
                                "the archive entry count exceeds 2")) ==
            "Error: failed to parse 'bundle.tar': the archive entry count exceeds 2");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::Parse, nesso::ErrorCause::TooManyEventTypes)) ==
            "Error: failed to list the event types of 'in.log': too many distinct event types");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::Parse, nesso::ErrorCause::TooManyEventTypes, "in.log",
                                "more than 2 distinct event types")) ==
            "Error: failed to list the event types of 'in.log': more than 2 distinct event types");

    REQUIRE(nesso::Message(make(nesso::ErrorKind::Embed, nesso::ErrorCause::Inference)) ==
            "Error: failed to embed the input: inference failed");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::QueryEmbed, nesso::ErrorCause::Tokenization)) ==
            "Error: failed to embed the query: could not tokenize the text");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::IndexBuild, nesso::ErrorCause::EmptyEmbedding)) ==
            "Error: failed to build the index: the embedding is empty");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusWrite, nesso::ErrorCause::FileOpen, "out.nesso")) ==
            "Error: failed to write the corpus 'out.nesso': could not open the file");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusLoad, nesso::ErrorCause::EmptyEmbedding)) ==
            "Error: failed to load the corpus: the embedding is empty");

    REQUIRE(nesso::Message(make(nesso::ErrorKind::Search, nesso::ErrorCause::NoLexicalPostings)) ==
            "Error: corpus has no lexical postings; re-run `nesso index`");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::Search, nesso::ErrorCause::LexicalTermsMismatch)) ==
            "Error: corpus lexical terms are version ?, this build uses version "
            "v1; re-run `nesso index`");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::Search, nesso::ErrorCause::LexicalTermsMismatch, "idx.nesso",
                                "v0")) == "Error: corpus lexical terms are version v0, this build uses version "
                                          "v1; re-run `nesso index`");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::Search, nesso::ErrorCause::MismatchedDimensions)) ==
            "Error: failed to search: the embedding width does not match");

    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::NoLexicalPostings)) ==
            "Error: corpus has no lexical postings; re-run `nesso index`");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::LexicalTermsMismatch, "idx.nesso",
                                "v0")) == "Error: corpus lexical terms are version v0, this build uses version "
                                          "v1; re-run `nesso index`");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::UnsupportedCorpusVersion, "old.nesso",
                                {}, 4)) == "Error: failed to read the corpus 'old.nesso': corpus format v4 is "
                                           "not supported; re-run nesso index");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::CorruptFile, "bad.nesso")) ==
            "Error: failed to read the corpus 'bad.nesso': the file is corrupt");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::CorpusLimitsExceeded, "big.nesso")) ==
            "Error: failed to read the corpus 'big.nesso': the corpus exceeds this nesso's limits");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusWrite, nesso::ErrorCause::CorpusLimitsExceeded, "big.nesso")) ==
            "Error: failed to write the corpus 'big.nesso': the corpus exceeds this nesso's limits");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::ModelMismatch, "old.nesso")) ==
            "Error: failed to read the corpus 'old.nesso': the corpus was built with a different model; re-run "
            "nesso index");
    nesso::Error mismatch = make(nesso::ErrorKind::CorpusRead, nesso::ErrorCause::ModelMismatch, "old.nesso");
    mismatch.model_mismatch = nesso::ModelMismatchDetail{.key = "model.id", .stored = "other/model", .loaded = "mini"};
    REQUIRE(nesso::Message(mismatch) == "Error: failed to read the corpus 'old.nesso': the corpus was built with a "
                                        "different model (model.id: stored other/model, loaded mini); re-run nesso "
                                        "index");

    REQUIRE(nesso::Message(make(nesso::ErrorKind::EmptyInput, nesso::ErrorCause::EmptyFile)) ==
            "nothing to search in 'in.log': the file is empty");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::EmptyInput, nesso::ErrorCause::EmptyCorpus, "")) ==
            "nothing to search: the corpus is empty");
    REQUIRE(nesso::Message(make(nesso::ErrorKind::NoMatches, nesso::ErrorCause::None)) == "");

    nesso::Error with_extras = make(nesso::ErrorKind::Parse, nesso::ErrorCause::UnsupportedFormat);
    const std::string baseline = nesso::Message(with_extras);
    with_extras.skipped_lines = 3;
    with_extras.empty_lines = 1;
    with_extras.malformed_lines = 1;
    with_extras.missing_field_lines = 1;
    with_extras.truncated_lines = 1;
    with_extras.binary_entries = 2;
    with_extras.bundle_skips = {nesso::BundleSkipSummary{.path = "mix.tar", .directories = 2, .binary = 1}};
    REQUIRE(nesso::Message(with_extras) == baseline);
}

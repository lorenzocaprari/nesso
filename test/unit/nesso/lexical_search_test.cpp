// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <core/bm25.hpp>
#include <core/corpus_index.hpp>
#include <core/lexical_terms.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>
#include <parser/line_header.hpp>
#include <parser/template_mask.hpp>

#include "test_embedder_identity.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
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

class CountingEmbedder final : public nesso::embed::Embedder
{
  public:
    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        ++identities_;
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view text) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        ++embeds_;
        queries_.emplace_back(text);
        return std::vector<float>{1.F, 0.F, 0.F, 0.F};
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string>, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        ++batches_;
        return std::unexpected(nesso::embed::EmbedError::InferenceFailure);
    }

    [[nodiscard]] auto Embeds() const -> size_t { return embeds_; }

    [[nodiscard]] auto Identities() const -> size_t { return identities_; }

    [[nodiscard]] auto Batches() const -> size_t { return batches_; }

    [[nodiscard]] auto Queries() const -> const std::vector<std::string> & { return queries_; }

  private:
    mutable size_t embeds_ = 0;
    mutable size_t identities_ = 0;
    mutable size_t batches_ = 0;
    mutable std::vector<std::string> queries_;
};

auto CorpusPolicy() -> nesso::core::CorpusPolicy
{
    const auto identity = TestEmbedderIdentity();
    return {{"batch", "window:1024,max:32,tokens:1024,order:length-then-input,run:single"},
            {"bm25", std::string{nesso::core::BM25_POLICY}},
            {"dedup", "masked-v1"},
            {"dimensions", std::to_string(identity.dimensions)},
            {std::string{nesso::core::EMBED_TEXT_KEY}, std::string{nesso::parser::HEADER_RULE_VERSION}},
            {"lexical.terms", std::string{nesso::core::LEXICAL_TERMS_VERSION}},
            {"mask", std::string{nesso::parser::MASK_RULE_VERSION}},
            {"model.id", identity.model_id},
            {"model.quantization", identity.quantized ? "int8" : "fp32"},
            {"model.sha256", identity.model_sha256},
            {"tokens.max", "256"},
            {"truncate", "4096-codepoints"},
            {"vocab.sha256", identity.vocab_sha256}};
}

constexpr std::string_view IDENTIFIER_LINE = "request failed for blk_-1608999687919862906 on node";
constexpr std::string_view PROSE_LINE = "database connection error";

auto WriteCorpus(const std::filesystem::path &path, nesso::core::CorpusPolicy policy) -> void
{
    auto writer = nesso::core::CorpusWriter::Create(path, std::move(policy));
    REQUIRE(writer);
    REQUIRE(writer->AddSource({.path = "a.log", .stored_only = true}) == 0);
    REQUIRE(writer->AddDistinct(IDENTIFIER_LINE, std::array<float, 4>{1.F, 0.F, 0.F, 0.F}) == 0);
    REQUIRE(writer->AddDistinct(PROSE_LINE, std::array<float, 4>{0.F, 1.F, 0.F, 0.F}) == 1);
    const std::array<nesso::core::CorpusLine, 2> lines{
        nesso::core::CorpusLine{.line_number = 1, .distinct_id = 0, .stored_text = IDENTIFIER_LINE},
        nesso::core::CorpusLine{.line_number = 2, .distinct_id = 1, .stored_text = PROSE_LINE}};
    const std::array<std::vector<std::string>, 2> terms{nesso::core::LexicalTerms(IDENTIFIER_LINE),
                                                        nesso::core::LexicalTerms(PROSE_LINE)};
    REQUIRE(writer->AddLines(lines, terms));
    REQUIRE(writer->Finish());
}

void RequireSameMatches(const nesso::TextResults &left, const nesso::TextResults &right)
{
    REQUIRE(left.matches.size() == right.matches.size());
    CHECK(left.grouped == right.grouped);
    CHECK(left.policy_mismatch == right.policy_mismatch);
    for (size_t index = 0; index < left.matches.size(); ++index)
    {
        const nesso::TextMatch &first = left.matches[index];
        const nesso::TextMatch &second = right.matches[index];
        CHECK(first.source == second.source);
        CHECK(first.line == second.line);
        CHECK(first.score == second.score);
        CHECK(first.text == second.text);
        CHECK(first.occurrences == second.occurrences);
        CHECK(first.mode == second.mode);
        CHECK(first.dense == second.dense);
        CHECK(first.lexical == second.lexical);
    }
}

} // namespace

TEST_CASE("lexical search does not load the model and keeps hybrid output", "[nesso][search][lexical]")
{
    const TempDir dir{"lexical_search"};
    const auto corpus = dir.Path() / "corpus.nesso";
    WriteCorpus(corpus, CorpusPolicy());

    auto embedder = std::make_unique<CountingEmbedder>();
    CountingEmbedder *hook = embedder.get();
    const nesso::Nesso app{nesso::Config{}, std::move(embedder)};

    const auto identifier =
        app.Search({.query = "blk_-1608999687919862906", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Auto});
    REQUIRE(identifier.has_value());
    CHECK(hook->Embeds() == 0);
    CHECK(hook->Identities() == 0);
    CHECK_FALSE(identifier->lexical_fallback);
    CHECK_FALSE(identifier->policy_mismatch);
    REQUIRE_FALSE(identifier->matches.empty());
    CHECK(identifier->matches[0].mode == "lexical");
    CHECK(identifier->matches[0].text == IDENTIFIER_LINE);
    CHECK_FALSE(identifier->matches[0].dense.has_value());
    REQUIRE(identifier->matches[0].lexical.has_value());
    CHECK(identifier->matches[0].score == *identifier->matches[0].lexical);

    const auto explicit_lexical = app.Search(
        {.query = "blk_-1608999687919862906", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE(explicit_lexical.has_value());
    CHECK(hook->Embeds() == 0);
    CHECK(hook->Identities() == 0);
    RequireSameMatches(*identifier, *explicit_lexical);

    const size_t before_group = hook->Embeds();
    const auto grouped = app.Search({.query = "blk_-1608999687919862906",
                                     .index = corpus,
                                     .top_k = 5,
                                     .mode = nesso::SearchMode::Lexical,
                                     .group = true});
    REQUIRE(grouped.has_value());
    CHECK(hook->Embeds() == before_group);
    CHECK(grouped->grouped);
    CHECK(grouped->matches[0].mode == "lexical");
    CHECK_FALSE(grouped->matches[0].dense.has_value());

    const auto hybrid = app.Search(
        {.query = "database connection error", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Hybrid});
    REQUIRE(hybrid.has_value());
    CHECK(hook->Embeds() == 1);
    CHECK(hook->Identities() == 1);
    CHECK(hook->Queries().front() == "database connection error");
    CHECK_FALSE(hybrid->lexical_fallback);
    REQUIRE_FALSE(hybrid->matches.empty());
    CHECK(hybrid->matches[0].mode == "hybrid");
    CHECK(hybrid->matches[0].dense.has_value());
    CHECK(hybrid->matches[0].lexical.has_value());

    const auto again = app.Search(
        {.query = "database connection error", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Hybrid});
    REQUIRE(again.has_value());
    RequireSameMatches(*hybrid, *again);

    const auto automatic = app.Search(
        {.query = "database connection error", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Auto});
    REQUIRE(automatic.has_value());
    RequireSameMatches(*hybrid, *automatic);

    const auto dense = app.Search(
        {.query = "database connection error", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Dense});
    const auto dense_again = app.Search(
        {.query = "database connection error", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Dense});
    REQUIRE(dense.has_value());
    REQUIRE(dense_again.has_value());
    RequireSameMatches(*dense, *dense_again);
    CHECK(dense->matches[0].mode == "dense");
    CHECK(dense->matches[0].dense.has_value());
    CHECK_FALSE(dense->matches[0].lexical.has_value());

    const size_t embeds_before_fallback = hook->Embeds();
    const size_t identities_before_fallback = hook->Identities();
    const auto fallback =
        app.Search({.query = "purple elephant", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    const auto fallback_hybrid =
        app.Search({.query = "purple elephant", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Hybrid});
    REQUIRE(fallback.has_value());
    REQUIRE(fallback_hybrid.has_value());
    CHECK(fallback->lexical_fallback);
    CHECK_FALSE(fallback_hybrid->lexical_fallback);
    CHECK(fallback->matches[0].mode == "hybrid");
    CHECK(hook->Embeds() > embeds_before_fallback);
    CHECK(hook->Identities() > identities_before_fallback);
    RequireSameMatches(*fallback, *fallback_hybrid);

    const auto log = dir.Path() / "app.log";
    {
        std::ofstream output(log);
        REQUIRE(output);
        output << PROSE_LINE << '\n';
        REQUIRE(output);
    }
    const auto grepped = app.Grep({.query = "database connection error", .files = {log}, .top_k = 5});
    REQUIRE_FALSE(grepped.has_value());
    CHECK(grepped.error().kind == nesso::ErrorKind::Embed);
    CHECK(hook->Batches() > 0);

    const nesso::Nesso bare{nesso::Config{.model_dir = dir.Path() / "missing-model"}};
    const auto without_model = bare.Search(
        {.query = "blk_-1608999687919862906", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE(without_model.has_value());
    RequireSameMatches(*explicit_lexical, *without_model);
    const auto needs_model = bare.Search(
        {.query = "database connection error", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Hybrid});
    REQUIRE_FALSE(needs_model.has_value());
    CHECK(needs_model.error().kind == nesso::ErrorKind::EmbedderLoad);
}

TEST_CASE("a lexical search still warns when the indexing policy differs", "[nesso][search][lexical]")
{
    const TempDir dir{"lexical_search_policy"};
    auto policy = CorpusPolicy();
    policy.insert_or_assign("mask", "template-v0");
    const auto corpus = dir.Path() / "corpus.nesso";
    WriteCorpus(corpus, std::move(policy));

    auto embedder = std::make_unique<CountingEmbedder>();
    CountingEmbedder *hook = embedder.get();
    const nesso::Nesso app{nesso::Config{}, std::move(embedder)};
    const auto found = app.Search(
        {.query = "blk_-1608999687919862906", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE(found.has_value());
    CHECK(found->policy_mismatch);
    CHECK(hook->Embeds() == 0);
    CHECK(hook->Identities() == 0);
    CHECK(found->matches[0].mode == "lexical");
}

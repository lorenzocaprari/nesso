#include <catch2/catch_all.hpp>
#include <core/bm25.hpp>
#include <core/corpus_index.hpp>
#include <core/lexical_terms.hpp>
#include <core/sha256.hpp>
#include <core/top_k.hpp>
#include <embed/embedder.hpp>
#include <embed/onnx_embedder.hpp>
#include <embed/wordpiece_tokenizer.hpp>
#include <nesso/nesso.hpp>
#include <parser/line_header.hpp>
#include <parser/log_chunker.hpp>
#include <parser/template_mask.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace
{

void WriteBytes(const std::filesystem::path &path, std::string_view bytes)
{
    std::ofstream output(path, std::ios::binary);
    REQUIRE(output);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

#ifndef NESSO_TEST_FIXTURES
#error "NESSO_TEST_FIXTURES must be defined"
#endif

#ifndef NESSO_MODELS_DIR
#error "NESSO_MODELS_DIR must be defined"
#endif

static auto ModelDirOrSkip() -> std::filesystem::path
{
    const std::filesystem::path model_dir{NESSO_MODELS_DIR};
    if (std::filesystem::is_regular_file(model_dir / "model.onnx") &&
        std::filesystem::is_regular_file(model_dir / "vocab.txt"))
    {
        return model_dir;
    }
#ifdef NESSO_REQUIRE_MODEL
    FAIL("models/ not present; run scripts/fetch-model");
#else
    SKIP("models/ not present; run scripts/fetch-model");
#endif
    return {};
}

TEST_CASE("Semantic grep ranks the expected log line", "[grep][integration]")
{
    const std::filesystem::path model_dir = ModelDirOrSkip();

    const std::filesystem::path log_path = std::filesystem::path(NESSO_TEST_FIXTURES) / "grep_sample.log";
    const auto embedder = nesso::embed::OnnxEmbedder::Create(model_dir);
    REQUIRE(embedder.has_value());

    const auto chunks = nesso::parser::Chunker::FromFile(log_path);
    REQUIRE(chunks.has_value());
    REQUIRE(chunks->size() == 1);

    std::vector<std::string> texts{(*chunks)[0].text};
    const auto embeddings = (*embedder)->EmbedBatch(texts);
    REQUIRE(embeddings.has_value());

    const auto query_embedding = (*embedder)->Embed("database connection error");
    REQUIRE(query_embedding.has_value());

    const std::span<const float> matrix{(*embeddings)[0]};
    const auto results =
        nesso::core::TopK({.query = *query_embedding, .matrix = matrix, .dims = matrix.size(), .k = 1});
    REQUIRE(results.has_value());
    REQUIRE(results->size() == 1);
    REQUIRE((*results)[0].index == 0);
    REQUIRE((*chunks)[0].text == "database connection refused");
}

TEST_CASE("WordPieceTokenizer rejects a bad vocab and splits punctuation", "[embed][integration]")
{
    const auto directory = std::filesystem::temp_directory_path() / "nesso-tokenizer-edges";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);

    const auto missing = nesso::embed::WordPieceTokenizer::FromVocabFile(directory / "missing.txt");
    REQUIRE_FALSE(missing.has_value());
    REQUIRE(missing.error() == nesso::embed::EmbedError::VocabLoadFailure);

    const auto empty_path = directory / "empty.txt";
    WriteBytes(empty_path, "");
    const auto empty = nesso::embed::WordPieceTokenizer::FromVocabFile(empty_path);
    REQUIRE_FALSE(empty.has_value());
    REQUIRE(empty.error() == nesso::embed::EmbedError::VocabLoadFailure);

    const auto vocab_path = directory / "vocab.txt";
    WriteBytes(vocab_path, "[PAD]\n[unused0]\n[CLS]\n[SEP]\nhello\nworld\n##ing\ntesting\n[UNK]\n");

    const auto tokenizer = nesso::embed::WordPieceTokenizer::FromVocabFile(vocab_path, 16);
    REQUIRE(tokenizer.has_value());

    const auto punctuated = tokenizer->Encode("hello, world");
    REQUIRE(punctuated.has_value());
    REQUIRE(punctuated->input_ids == std::vector<int64_t>{2, 4, 8, 5, 3});

    const auto unknown = tokenizer->Encode("zzz");
    REQUIRE(unknown.has_value());
    REQUIRE(unknown->input_ids == std::vector<int64_t>{2, 8, 3});

    const auto short_tokenizer = nesso::embed::WordPieceTokenizer::FromVocabFile(vocab_path, 2);
    REQUIRE(short_tokenizer.has_value());
    const auto truncated = short_tokenizer->Encode("helloing");
    REQUIRE(truncated.has_value());
    REQUIRE(truncated->input_ids == std::vector<int64_t>{2, 3});

    std::filesystem::remove_all(directory);
}

namespace
{

auto TestIdentity() -> nesso::embed::EmbedderIdentity
{
    return {.model_id = "test/model",
            .model_sha256 = std::string(64, 'a'),
            .vocab_sha256 = std::string(64, 'b'),
            .quantized = true,
            .dimensions = 4};
}

class CountingEmbedder final : public nesso::embed::Embedder
{
  public:
    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        ++identities_;
        return TestIdentity();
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
        return std::unexpected(nesso::embed::EmbedError::InferenceFailure);
    }

    [[nodiscard]] auto Embeds() const -> size_t { return embeds_; }

    [[nodiscard]] auto Identities() const -> size_t { return identities_; }

  private:
    mutable size_t embeds_ = 0;
    mutable size_t identities_ = 0;
    mutable std::vector<std::string> queries_;
};

class ScriptedEmbedder final : public nesso::embed::Embedder
{
  public:
    std::expected<std::vector<float>, nesso::embed::EmbedError> vector{std::vector<float>{1.F, 0.F, 0.F, 0.F}};

    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestIdentity();
    }

    [[nodiscard]] auto embed(std::string_view) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return vector;
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string>, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        return std::unexpected(nesso::embed::EmbedError::InferenceFailure);
    }
};

auto CorpusPolicy() -> nesso::core::CorpusPolicy
{
    const auto identity = TestIdentity();
    return {{"batch", "window:1024,max:32,tokens:1024,order:length-then-input,run:single"},
            {"bm25", std::string{nesso::core::BM25_POLICY}},
            {"dedup", "masked-v1"},
            {"dimensions", "4"},
            {std::string{nesso::core::EMBED_TEXT_KEY}, std::string{nesso::parser::HEADER_RULE_VERSION}},
            {"lexical.terms", std::string{nesso::core::LEXICAL_TERMS_VERSION}},
            {"mask", std::string{nesso::parser::MASK_RULE_VERSION}},
            {"model.id", identity.model_id},
            {"model.quantization", "int8"},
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

} // namespace

TEST_CASE("a stamp-validated digest rejects a malformed cache record", "[sha256][integration]")
{
    const TempDir dir{"digest_cache_edges"};
    const auto path = dir.Path() / "model.bin";
    {
        std::ofstream output(path, std::ios::binary);
        REQUIRE(output);
        output << "nesso";
    }
    const auto direct = nesso::core::Sha256File(path);
    REQUIRE(direct);

    const auto empty_path = nesso::core::Sha256FileCached(path, std::filesystem::path{});
    REQUIRE(empty_path);
    CHECK(*empty_path == *direct);

    const auto cache_directory = dir.Path() / "cache-dir";
    std::filesystem::create_directories(cache_directory);
    const auto unwritable_cache = nesso::core::Sha256FileCached(path, cache_directory);
    REQUIRE(unwritable_cache);
    CHECK(*unwritable_cache == *direct);

    const std::string digest(64, 'c');
    const auto expect_rehash = [&](std::string_view name, std::string_view body) -> void
    {
        const auto record = dir.Path() / name;
        {
            std::ofstream output(record);
            REQUIRE(output);
            output << body;
        }
        const auto cached = nesso::core::Sha256FileCached(path, record);
        REQUIRE(cached);
        CHECK(*cached == *direct);
    };
    expect_rehash("short", "1\n");
    expect_rehash("version", "2\n1 2 3 4 5 6 7\n" + digest + "\n");
    expect_rehash("stamp-short", "1\n1 2 3\n" + digest + "\n");
    expect_rehash("stamp-tail", "1\n1 2 3 4 5 6 7 trailing\n" + digest + "\n");
    expect_rehash("stamp-word", "1\nab 2 3 4 5 6 7\n" + digest + "\n");
    expect_rehash("hex-short", "1\n1 2 3 4 5 6 7\nabc\n");
    expect_rehash("hex-upper", "1\n1 2 3 4 5 6 7\n" + std::string(64, 'A') + "\n");
    expect_rehash("hex-bad", "1\n1 2 3 4 5 6 7\n" + std::string(63, 'a') + "g\n");

    const auto shared = dir.Path() / "shared";
    std::filesystem::create_directories(shared);
    REQUIRE(::chmod(shared.c_str(), 0777) == 0);
    const auto shared_cache = shared / "digest";
    {
        std::ofstream output(shared_cache);
        REQUIRE(output);
        output << "1\n1 2 3 4 5 6 7\n" << std::string(64, 'c') << '\n';
    }
    const auto ignored = nesso::core::Sha256FileCached(path, shared_cache);
    REQUIRE(ignored);
    CHECK(*ignored == *direct);

    const auto victim = dir.Path() / "victim";
    {
        std::ofstream output(victim);
        REQUIRE(output);
        output << "keep";
    }
    const auto private_dir = dir.Path() / "private";
    std::filesystem::create_directories(private_dir);
    REQUIRE(::chmod(private_dir.c_str(), 0700) == 0);
    const auto private_cache = private_dir / "digest";
    const auto planted = std::filesystem::path{private_cache.string() + "." + std::to_string(::getpid()) + ".tmp"};
    std::filesystem::create_symlink(victim, planted);
    const auto exclusive = nesso::core::Sha256FileCached(path, private_cache);
    REQUIRE(exclusive);
    CHECK(*exclusive == *direct);
    {
        std::ifstream input(victim);
        std::string kept;
        REQUIRE(std::getline(input, kept));
        CHECK(kept == "keep");
    }
}

TEST_CASE("search checks the model before a lexical gate and skips it for lexical queries", "[search][integration]")
{
    const TempDir dir{"search_gate"};
    const auto corpus = dir.Path() / "corpus.nesso";
    WriteCorpus(corpus, CorpusPolicy());

    auto embedder = std::make_unique<CountingEmbedder>();
    CountingEmbedder *hook = embedder.get();
    const nesso::Nesso app{nesso::Config{}, std::move(embedder)};

    const auto lexical = app.Search(
        {.query = "blk_-1608999687919862906", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE(lexical.has_value());
    CHECK(hook->Identities() == 0);
    CHECK(hook->Embeds() == 0);

    const auto fallback =
        app.Search({.query = "purple elephant", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE(fallback.has_value());
    CHECK(fallback->lexical_fallback);
    CHECK(hook->Identities() > 0);

    auto mismatch_policy = CorpusPolicy();
    mismatch_policy.insert_or_assign("lexical.terms", "v0");
    mismatch_policy.insert_or_assign("model.sha256", std::string(64, 'c'));
    mismatch_policy.insert_or_assign("batch", "other");
    const auto mismatched = dir.Path() / "mismatch.nesso";
    WriteCorpus(mismatched, std::move(mismatch_policy));
    auto mismatch_embedder = std::make_unique<CountingEmbedder>();
    CountingEmbedder *mismatch_hook = mismatch_embedder.get();
    const nesso::Nesso mismatch_app{nesso::Config{}, std::move(mismatch_embedder)};
    const auto model_first = mismatch_app.Search(
        {.query = "database connection error", .index = mismatched, .top_k = 5, .mode = nesso::SearchMode::Hybrid});
    REQUIRE_FALSE(model_first.has_value());
    CHECK(model_first.error().kind == nesso::ErrorKind::CorpusRead);
    CHECK(model_first.error().cause == nesso::ErrorCause::ModelMismatch);
    CHECK(mismatch_hook->Identities() == 1);
    CHECK(mismatch_hook->Embeds() == 0);

    auto terms_policy = CorpusPolicy();
    terms_policy.insert_or_assign("lexical.terms", "v0");
    terms_policy.insert_or_assign("batch", "other");
    const auto terms = dir.Path() / "terms.nesso";
    WriteCorpus(terms, std::move(terms_policy));
    auto terms_embedder = std::make_unique<CountingEmbedder>();
    CountingEmbedder *terms_hook = terms_embedder.get();
    const nesso::Nesso terms_app{nesso::Config{}, std::move(terms_embedder)};
    const auto lexical_terms = terms_app.Search(
        {.query = "blk_-1608999687919862906", .index = terms, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE_FALSE(lexical_terms.has_value());
    CHECK(lexical_terms.error().cause == nesso::ErrorCause::LexicalTermsMismatch);
    CHECK(lexical_terms.error().note == "v0");
    CHECK(lexical_terms.error().policy_mismatch);
    CHECK(terms_hook->Identities() == 0);

    const auto traced = terms_app.Search({.query = "database connection error",
                                          .index = terms,
                                          .top_k = 5,
                                          .mode = nesso::SearchMode::Dense,
                                          .trace = 2});
    REQUIRE_FALSE(traced.has_value());
    CHECK(traced.error().cause == nesso::ErrorCause::LexicalTermsMismatch);
    CHECK(terms_hook->Identities() == 1);

    auto missing_terms = CorpusPolicy();
    missing_terms.erase("lexical.terms");
    const auto missing_terms_path = dir.Path() / "missing-terms.nesso";
    WriteCorpus(missing_terms_path, std::move(missing_terms));
    auto after_model = std::make_unique<CountingEmbedder>();
    const nesso::Nesso after_app{nesso::Config{}, std::move(after_model)};
    const auto after = after_app.Search({.query = "database connection error",
                                         .index = missing_terms_path,
                                         .top_k = 5,
                                         .mode = nesso::SearchMode::Hybrid});
    REQUIRE_FALSE(after.has_value());
    CHECK(after.error().cause == nesso::ErrorCause::LexicalTermsMismatch);
    CHECK(after.error().note == "?");

    auto wrong_sha = CorpusPolicy();
    wrong_sha.insert_or_assign("model.sha256", std::string(64, 'd'));
    const auto wrong_path = dir.Path() / "wrong-sha.nesso";
    WriteCorpus(wrong_path, std::move(wrong_sha));
    auto wrong_embedder = std::make_unique<CountingEmbedder>();
    const nesso::Nesso wrong_app{nesso::Config{}, std::move(wrong_embedder)};
    const auto wrong = wrong_app.Search(
        {.query = "purple elephant", .index = wrong_path, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE_FALSE(wrong.has_value());
    CHECK(wrong.error().cause == nesso::ErrorCause::ModelMismatch);

    const nesso::Nesso bare{nesso::Config{.model_dir = dir.Path() / "missing-model"}};
    const auto missing_model =
        bare.Search({.query = "purple elephant", .index = corpus, .top_k = 5, .mode = nesso::SearchMode::Lexical});
    REQUIRE_FALSE(missing_model.has_value());
    CHECK(missing_model.error().kind == nesso::ErrorKind::EmbedderLoad);

    auto score_policy = CorpusPolicy();
    score_policy.insert_or_assign("batch", "other");
    const auto scored = dir.Path() / "scored.nesso";
    WriteCorpus(scored, std::move(score_policy));
    auto failed = std::make_unique<ScriptedEmbedder>();
    failed->vector = std::unexpected(nesso::embed::EmbedError::InferenceFailure);
    const nesso::Nesso embed_app{nesso::Config{}, std::move(failed)};
    const auto embed_error = embed_app.Search(
        {.query = "database connection error", .index = scored, .top_k = 5, .mode = nesso::SearchMode::Dense});
    REQUIRE_FALSE(embed_error.has_value());
    CHECK(embed_error.error().kind == nesso::ErrorKind::QueryEmbed);
    CHECK(embed_error.error().policy_mismatch);

    auto short_vector = std::make_unique<ScriptedEmbedder>();
    short_vector->vector = std::vector<float>{1.F};
    const nesso::Nesso short_app{nesso::Config{}, std::move(short_vector)};
    const auto dimensions = short_app.Search(
        {.query = "database connection error", .index = scored, .top_k = 5, .mode = nesso::SearchMode::Dense});
    REQUIRE_FALSE(dimensions.has_value());
    CHECK(dimensions.error().cause == nesso::ErrorCause::MismatchedDimensions);

    auto non_finite = std::make_unique<ScriptedEmbedder>();
    non_finite->vector = std::vector<float>{std::nanf(""), 0.F, 0.F, 0.F};
    const nesso::Nesso finite_app{nesso::Config{}, std::move(non_finite)};
    const auto invalid = finite_app.Search(
        {.query = "database connection error", .index = scored, .top_k = 5, .mode = nesso::SearchMode::Dense});
    REQUIRE_FALSE(invalid.has_value());
    CHECK(invalid.error().cause == nesso::ErrorCause::InvalidInput);

    auto filtered_embedder = std::make_unique<ScriptedEmbedder>();
    const nesso::Nesso filtered{nesso::Config{}, std::move(filtered_embedder)};
    const auto none = filtered.Search({.query = "database connection error",
                                       .index = scored,
                                       .top_k = 5,
                                       .mode = nesso::SearchMode::Lexical,
                                       .filter = {.host = {"no-such-host"}}});
    REQUIRE_FALSE(none.has_value());
    CHECK(none.error().kind == nesso::ErrorKind::NoMatches);
    CHECK(none.error().policy_mismatch);
}

TEST_CASE("a changed model stamp during pool reload keeps the search session", "[nesso][integration]")
{
    const std::filesystem::path installed = ModelDirOrSkip();
    const TempDir dir{"reload_stamp"};
    const auto model_dir = dir.Path() / "model";
    std::filesystem::create_directories(model_dir);
    std::filesystem::copy_file(installed / "model.onnx", model_dir / "model.onnx");
    std::filesystem::copy_file(installed / "vocab.txt", model_dir / "vocab.txt");
    const auto log = dir.Path() / "app.log";
    {
        std::ofstream output(log);
        REQUIRE(output);
        output << "database connection error\n";
    }
    const auto corpus = dir.Path() / "corpus.nesso";
    const nesso::Config config{.model_dir = model_dir, .threads = 4};
    REQUIRE(nesso::Nesso{config}.Index({.files = {log}, .output = corpus}).has_value());

    const nesso::Nesso app{config};
    const auto first = app.Search({.query = "database connection error", .index = corpus, .top_k = 1});
    REQUIRE(first.has_value());
    REQUIRE_FALSE(first->matches.empty());

    std::filesystem::rename(model_dir / "model.onnx", model_dir / "model.onnx.aside");
    const auto missing = app.Grep({.query = "database connection error", .files = {log}, .top_k = 1});
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().kind == nesso::ErrorKind::EmbedderLoad);
    std::filesystem::rename(model_dir / "model.onnx.aside", model_dir / "model.onnx");
    const auto restored = app.Search({.query = "database connection error", .index = corpus, .top_k = 1});
    REQUIRE(restored.has_value());
    CHECK(restored->matches[0].score == first->matches[0].score);

    std::atomic<bool> spin{true};
    std::thread churn(
        [&] -> void
        {
            const auto model = model_dir / "model.onnx";
            while (spin.load(std::memory_order_relaxed))
            {
                std::error_code error;
                std::filesystem::last_write_time(model, std::chrono::file_clock::now(), error);
            }
        });
    const auto grepped = app.Grep({.query = "database connection error", .files = {log}, .top_k = 1});
    spin.store(false, std::memory_order_relaxed);
    churn.join();
    REQUIRE_FALSE(grepped.has_value());
    CHECK(grepped.error().kind == nesso::ErrorKind::EmbedderLoad);
    CHECK(grepped.error().note.contains("fingerprint"));

    const auto again = app.Search({.query = "database connection error", .index = corpus, .top_k = 1});
    REQUIRE(again.has_value());
    CHECK(again->matches[0].text == first->matches[0].text);
    CHECK(again->matches[0].score == first->matches[0].score);
}

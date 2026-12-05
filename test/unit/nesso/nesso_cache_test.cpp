// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <core/cache_namespace.hpp>
#include <core/corpus_index.hpp>
#include <core/embedding_cache.hpp>
#include <core/sha256.hpp>
#include <embed/embed_types.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>
#include <nesso_detail.hpp>
#include <parser/line_header.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace
{

class TempDir
{
  public:
    explicit TempDir(const std::string &name)
        : path_(std::filesystem::temp_directory_path() / (name + "_" + std::to_string(::getpid())))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    TempDir(const TempDir &) = delete;
    auto operator=(const TempDir &) -> TempDir & = delete;
    TempDir(TempDir &&) = delete;
    auto operator=(TempDir &&) -> TempDir & = delete;
    ~TempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] auto Path() const -> const std::filesystem::path & { return path_; }

  private:
    std::filesystem::path path_;
};

// A 384-dimension embedder whose vector depends only on the text, as ONNX
// Runtime's does since ADR 0016. It counts what it embeds and how often its
// identity is taken.
class CountingEmbedder final : public nesso::embed::Embedder
{
  public:
    explicit CountingEmbedder(bool identity_fails = false) : identity_fails_(identity_fails) {}

    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        ++identity_calls_;
        if (identity_fails_)
        {
            return std::unexpected(nesso::embed::EmbedError::ModelLoadFailure);
        }
        return nesso::embed::EmbedderIdentity{.model_id = "test/model",
                                              .model_sha256 = std::string(64, 'a'),
                                              .vocab_sha256 = std::string(64, 'b'),
                                              .quantized = true,
                                              .dimensions = nesso::embed::MINILM_EMBEDDING_DIMENSIONS};
    }

    [[nodiscard]] auto embed(std::string_view text) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return VectorFor(text);
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback progress) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        std::vector<std::vector<float>> vectors;
        for (const std::string &text : texts)
        {
            embedded_.push_back(text);
            vectors.push_back(VectorFor(text));
        }
        if (progress)
        {
            progress(texts.size(), texts.size());
        }
        return vectors;
    }

    [[nodiscard]] auto Embedded() const -> const std::vector<std::string> & { return embedded_; }
    [[nodiscard]] auto IdentityCalls() const -> size_t { return identity_calls_; }

    static auto VectorFor(std::string_view text) -> std::vector<float>
    {
        const nesso::core::Sha256Digest digest = nesso::core::CacheKeyOf(text);
        std::vector<float> values(nesso::embed::MINILM_EMBEDDING_DIMENSIONS);
        for (size_t index = 0; index < values.size(); ++index)
        {
            values[index] = (static_cast<float>(digest[index % digest.size()]) - 127.5F) / 128.F /
                            static_cast<float>(1 + (index % 7));
        }
        return values;
    }

  private:
    bool identity_fails_;
    mutable std::vector<std::string> embedded_;
    mutable size_t identity_calls_ = 0;
};

// Points fd 0 at a file for one scope.
class StdinFrom
{
  public:
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg, hicpp-vararg)
    explicit StdinFrom(const std::filesystem::path &path) : saved_(::fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 0))
    {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg, hicpp-vararg)
        const int file_descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        REQUIRE(file_descriptor >= 0);
        REQUIRE(::dup2(file_descriptor, STDIN_FILENO) == STDIN_FILENO);
        ::close(file_descriptor);
        Reset();
    }
    StdinFrom(const StdinFrom &) = delete;
    auto operator=(const StdinFrom &) -> StdinFrom & = delete;
    StdinFrom(StdinFrom &&) = delete;
    auto operator=(StdinFrom &&) -> StdinFrom & = delete;
    ~StdinFrom()
    {
        ::dup2(saved_, STDIN_FILENO);
        ::close(saved_);
        Reset();
    }

  private:
    static void Reset()
    {
        std::clearerr(stdin);
        std::cin.clear();
    }

    int saved_;
};

void WriteText(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output);
    output << text;
    REQUIRE(output);
}

auto ReadFile(const std::filesystem::path &path) -> std::string
{
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

constexpr std::string_view LOG = "database connection refused\n"
                                 "payment timeout after 30s\n"
                                 "database connection refused\n"
                                 "2026-11-23T10:00:00Z node1 payments[7]: ERROR gateway declined payment 7\n"
                                 "disk almost full on node 3\n";

auto CacheConfig(const std::filesystem::path &cache_dir, bool cache = true) -> nesso::Config
{
    nesso::Config config;
    config.cache = cache;
    config.cache_dir = cache_dir;
    return config;
}

struct Run
{
    nesso::TextResults results;
    std::vector<std::string> embedded;
    size_t identity_calls = 0;
};

auto GrepWith(const nesso::Config &config, const nesso::GrepRequest &request, bool identity_fails = false) -> Run
{
    auto embedder = std::make_unique<CountingEmbedder>(identity_fails);
    const CountingEmbedder *const seen = embedder.get();
    const nesso::Nesso nesso{config, std::move(embedder)};
    auto results = nesso.Grep(request);
    REQUIRE(results);
    return Run{.results = std::move(*results), .embedded = seen->Embedded(), .identity_calls = seen->IdentityCalls()};
}

auto IndexWith(const nesso::Config &config, const nesso::IndexRequest &request) -> std::vector<std::string>
{
    auto embedder = std::make_unique<CountingEmbedder>();
    const CountingEmbedder *const seen = embedder.get();
    const nesso::Nesso nesso{config, std::move(embedder)};
    REQUIRE(nesso.Index(request));
    return seen->Embedded();
}

auto GrepRequestFor(std::vector<std::filesystem::path> files) -> nesso::GrepRequest
{
    nesso::GrepRequest request;
    request.query = "database connection error";
    request.files = std::move(files);
    request.top_k = 10;
    request.mode = nesso::SearchMode::Dense;
    return request;
}

void RequireSameMatches(const nesso::TextResults &left, const nesso::TextResults &right)
{
    REQUIRE(left.matches.size() == right.matches.size());
    for (size_t index = 0; index < left.matches.size(); ++index)
    {
        const nesso::TextMatch &one = left.matches[index];
        const nesso::TextMatch &two = right.matches[index];
        CHECK(one.source == two.source);
        CHECK(one.line == two.line);
        CHECK(one.text == two.text);
        CHECK(one.mode == two.mode);
        CHECK(one.occurrences == two.occurrences);
        CHECK(std::bit_cast<std::uint32_t>(one.score) == std::bit_cast<std::uint32_t>(two.score));
    }
}

// Every key stored under `cache_dir`, as hex.
auto StoredKeys(const std::filesystem::path &cache_dir) -> std::set<std::string>
{
    std::set<std::string> keys;
    std::error_code error;
    for (const auto &item : std::filesystem::recursive_directory_iterator(cache_dir, error))
    {
        if (!nesso::core::IsSegmentName(item.path().filename().string()))
        {
            continue;
        }
        const std::string text = ReadFile(item.path());
        const auto bytes = std::as_bytes(std::span{text});
        REQUIRE(bytes.size() >= 56);
        nesso::core::Sha256Digest name_space{};
        std::ranges::transform(bytes.subspan(24, 32), name_space.begin(),
                               [](std::byte value) -> std::uint8_t { return std::to_integer<std::uint8_t>(value); });
        const auto view = nesso::core::SegmentView::Parse(bytes, name_space);
        REQUIRE(view);
        for (std::uint64_t index = 0; index < view->Count(); ++index)
        {
            nesso::core::Sha256Digest key{};
            std::ranges::transform(view->Entry(index).first<32>(), key.begin(), [](std::byte value) -> std::uint8_t
                                   { return std::to_integer<std::uint8_t>(value); });
            keys.insert(nesso::core::HexSha256(key));
        }
    }
    return keys;
}

auto KeyOfLine(std::string_view line) -> std::string
{
    return nesso::core::HexSha256(nesso::core::CacheKeyOf(nesso::parser::SplitLogLine(line).message));
}

auto CountLines(const std::string &text) -> size_t { return static_cast<size_t>(std::ranges::count(text, '\n')); }

struct CloseFile
{
    void operator()(std::FILE *file) const noexcept
    {
        if (file != nullptr)
        {
            static_cast<void>(std::fclose(file));
        }
    }
};

auto WarningsOf(const auto &call) -> std::string
{
    const std::unique_ptr<std::FILE, CloseFile> err{std::tmpfile()};
    REQUIRE(err != nullptr);
    if (err == nullptr)
    {
        return {};
    }
    call(err.get());
    REQUIRE(std::fflush(err.get()) == 0);
    REQUIRE(std::fseek(err.get(), 0, SEEK_SET) == 0);
    std::string text;
    for (int byte = std::fgetc(err.get()); byte != EOF; byte = std::fgetc(err.get()))
    {
        text.push_back(static_cast<char>(byte));
    }
    return text;
}

} // namespace

TEST_CASE("a warm grep embeds nothing it has seen and prints the cold run's matches", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_grep_warm"};
    WriteText(dir.Path() / "app.log", LOG);
    const auto request = GrepRequestFor({dir.Path() / "app.log"});

    const Run plain = GrepWith(CacheConfig(dir.Path() / "cache", false), request);
    const Run cold = GrepWith(CacheConfig(dir.Path() / "cache"), request);
    const Run warm = GrepWith(CacheConfig(dir.Path() / "cache"), request);

    CHECK(cold.embedded == plain.embedded);
    CHECK(warm.embedded.empty());
    RequireSameMatches(plain.results, cold.results);
    RequireSameMatches(plain.results, warm.results);
    CHECK(StoredKeys(dir.Path() / "cache").size() == 4);
}

TEST_CASE("index and grep share cached vectors and write the same corpus", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_index"};
    WriteText(dir.Path() / "app.log", LOG);
    const nesso::IndexRequest plain_request{.files = {dir.Path() / "app.log"}, .output = dir.Path() / "plain.nesso"};
    const nesso::IndexRequest cached_request{.files = {dir.Path() / "app.log"}, .output = dir.Path() / "warm.nesso"};

    CHECK_FALSE(IndexWith(CacheConfig(dir.Path() / "cache", false), plain_request).empty());
    const Run cold = GrepWith(CacheConfig(dir.Path() / "cache"), GrepRequestFor({dir.Path() / "app.log"}));
    CHECK_FALSE(cold.embedded.empty());
    CHECK(IndexWith(CacheConfig(dir.Path() / "cache"), cached_request).empty());
    CHECK(ReadFile(dir.Path() / "plain.nesso") == ReadFile(dir.Path() / "warm.nesso"));

    // An index populates the cache for a later grep too.
    const TempDir other{"nesso_cache_index_first"};
    WriteText(other.Path() / "app.log", LOG);
    CHECK_FALSE(IndexWith(CacheConfig(other.Path() / "cache"),
                          {.files = {other.Path() / "app.log"}, .output = other.Path() / "first.nesso"})
                    .empty());
    CHECK(GrepWith(CacheConfig(other.Path() / "cache"), GrepRequestFor({other.Path() / "app.log"})).embedded.empty());
}

TEST_CASE("without the cache, grep writes nothing and does not fingerprint the model", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_off"};
    WriteText(dir.Path() / "app.log", LOG);
    const Run run = GrepWith(CacheConfig(dir.Path() / "cache", false), GrepRequestFor({dir.Path() / "app.log"}));
    CHECK(run.identity_calls == 0);
    CHECK_FALSE(std::filesystem::exists(dir.Path() / "cache"));

    const Run cached = GrepWith(CacheConfig(dir.Path() / "cache"), GrepRequestFor({dir.Path() / "app.log"}));
    CHECK(cached.identity_calls > 0);
}

TEST_CASE("a model that cannot be fingerprinted leaves the cache off and the matches unchanged", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_no_identity"};
    WriteText(dir.Path() / "app.log", LOG);
    const auto request = GrepRequestFor({dir.Path() / "app.log"});
    const Run plain = GrepWith(CacheConfig(dir.Path() / "cache", false), request);
    const Run run = GrepWith(CacheConfig(dir.Path() / "cache"), request, true);
    RequireSameMatches(plain.results, run.results);
    CHECK_FALSE(std::filesystem::exists(dir.Path() / "cache"));
}

TEST_CASE("lines from stdin are neither looked up nor stored", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_stdin"};
    WriteText(dir.Path() / "app.log", "database connection refused\n");
    WriteText(dir.Path() / "piped.log", "database connection refused\npiped secret token\n");
    const auto cache_dir = dir.Path() / "cache";

    {
        const StdinFrom input{dir.Path() / "piped.log"};
        const Run run = GrepWith(CacheConfig(cache_dir), GrepRequestFor({"-"}));
        CHECK(run.embedded.size() == 2);
    }
    CHECK(StoredKeys(cache_dir).empty());

    // The file line is stored; the same bytes read from stdin are still embedded.
    CHECK(GrepWith(CacheConfig(cache_dir), GrepRequestFor({dir.Path() / "app.log"})).embedded.size() == 1);
    CHECK(StoredKeys(cache_dir) == std::set<std::string>{KeyOfLine("database connection refused")});
    {
        const StdinFrom input{dir.Path() / "piped.log"};
        const Run run = GrepWith(CacheConfig(cache_dir), GrepRequestFor({"-"}));
        CHECK(std::ranges::count(run.embedded, std::string{"database connection refused"}) == 1);
        CHECK(std::ranges::count(run.embedded, std::string{"piped secret token"}) == 1);
    }
    CHECK(StoredKeys(cache_dir) == std::set<std::string>{KeyOfLine("database connection refused")});
}

TEST_CASE("a run of a file and stdin caches only the file's lines", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_mixed"};
    WriteText(dir.Path() / "app.log", "payment timeout after 30s\n");
    WriteText(dir.Path() / "piped.log", "piped secret token\n");
    const auto cache_dir = dir.Path() / "cache";
    {
        const StdinFrom input{dir.Path() / "piped.log"};
        static_cast<void>(GrepWith(CacheConfig(cache_dir), GrepRequestFor({dir.Path() / "app.log", "-"})));
    }
    CHECK(StoredKeys(cache_dir) == std::set<std::string>{KeyOfLine("payment timeout after 30s")});
    {
        const StdinFrom input{dir.Path() / "piped.log"};
        CHECK(IndexWith(CacheConfig(cache_dir),
                        {.files = {"-", dir.Path() / "app.log"}, .output = dir.Path() / "mixed.nesso"}) ==
              std::vector<std::string>{"piped secret token"});
    }
    CHECK(StoredKeys(cache_dir) == std::set<std::string>{KeyOfLine("payment timeout after 30s")});
}

TEST_CASE("display options do not change what the cache serves", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_display"};
    WriteText(dir.Path() / "app.log", LOG);
    const auto cache_dir = dir.Path() / "cache";
    static_cast<void>(GrepWith(CacheConfig(cache_dir), GrepRequestFor({dir.Path() / "app.log"})));

    auto request = GrepRequestFor({dir.Path() / "app.log"});
    request.json = true;
    request.top_k = 1;
    request.group = true;
    request.mode = nesso::SearchMode::Hybrid;
    request.progress = true;
    const Run warm = GrepWith(CacheConfig(cache_dir), request);
    CHECK(warm.embedded.empty());
    const Run plain = GrepWith(CacheConfig(cache_dir, false), request);
    RequireSameMatches(plain.results, warm.results);
}

TEST_CASE("the cache opens only with a usable identity and policy", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_open"};
    const nesso::core::CorpusPolicy policy{{"batch", "b"},
                                           {"dimensions", "384"},
                                           {"embed.prefix", "none"},
                                           {"embed.text", "header-v1"},
                                           {"model.id", "m"},
                                           {"model.quantization", "int8"},
                                           {"model.sha256", std::string(64, 'a')},
                                           {"tokens.max", "256"},
                                           {"truncate", "4096-codepoints"},
                                           {"vocab.sha256", std::string(64, 'b')}};
    nesso::core::CacheIdentity identity = nesso::detail::HostCacheIdentity();
    CHECK(nesso::core::IsSourceDigest(identity.source_digest));
    CHECK_FALSE(identity.version.empty());
    CHECK_FALSE(identity.runtime_version.empty());
    CHECK_FALSE(identity.arch.empty());
    CHECK_FALSE(identity.cpu_class.empty());

    const auto config = CacheConfig(dir.Path() / "cache");
    const auto open = [&](const nesso::Config &settings, const nesso::core::CacheIdentity &with,
                          const nesso::core::CorpusPolicy &keys) -> std::pair<bool, std::string>
    {
        bool opened = false;
        const std::string text =
            WarningsOf([&](std::FILE *err) -> void
                       { opened = nesso::detail::OpenEmbeddingCache(settings, with, keys, err).has_value(); });
        return {opened, text};
    };

    CHECK(open(config, identity, policy) == std::pair<bool, std::string>{true, ""});
    CHECK(open(CacheConfig(dir.Path() / "off", false), identity, policy) == std::pair<bool, std::string>{false, ""});
    CHECK_FALSE(std::filesystem::exists(dir.Path() / "off"));

    auto bad_digest = identity;
    bad_digest.source_digest = "0.0.0";
    auto result = open(config, bad_digest, policy);
    CHECK_FALSE(result.first);
    CHECK(CountLines(result.second) == 1);

    auto no_runtime = identity;
    no_runtime.runtime_version.clear();
    result = open(config, no_runtime, policy);
    CHECK_FALSE(result.first);
    CHECK(CountLines(result.second) == 1);

    auto small = policy;
    small["dimensions"] = "4";
    result = open(config, identity, small);
    CHECK_FALSE(result.first);
    CHECK(CountLines(result.second) == 1);

    auto unknown = policy;
    unknown["new.key"] = "1";
    result = open(config, identity, unknown);
    CHECK_FALSE(result.first);
    CHECK(CountLines(result.second) == 1);

    std::filesystem::create_directories(dir.Path() / "open");
    std::filesystem::permissions(dir.Path() / "open", std::filesystem::perms::all);
    result = open(CacheConfig(dir.Path() / "open"), identity, policy);
    CHECK_FALSE(result.first);
    CHECK(CountLines(result.second) == 1);
}

TEST_CASE("without an explicit directory the cache follows XDG_CACHE_HOME", "[nesso][cache]")
{
    const TempDir dir{"nesso_cache_xdg"};
    WriteText(dir.Path() / "app.log", LOG);
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    const char *const saved = std::getenv("XDG_CACHE_HOME");
    const std::string restore = saved == nullptr ? std::string{} : std::string{saved};
    ::setenv("XDG_CACHE_HOME", (dir.Path() / "xdg").c_str(), 1);
    nesso::Config config;
    config.cache = true;
    static_cast<void>(GrepWith(config, GrepRequestFor({dir.Path() / "app.log"})));
    if (saved == nullptr)
    {
        ::unsetenv("XDG_CACHE_HOME");
    }
    else
    {
        ::setenv("XDG_CACHE_HOME", restore.c_str(), 1);
    }
    CHECK(StoredKeys(dir.Path() / "xdg" / "nesso").size() == 4);
}

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <core/embedding_cache.hpp>
#include <core/sha256.hpp>
#include <platform/file.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace
{

using nesso::core::CacheKey;
using nesso::core::CacheProblem;
using nesso::core::EmbeddingCache;
using nesso::core::SegmentEntry;
using nesso::core::SegmentEntryView;
using nesso::core::SegmentError;
using nesso::core::SegmentView;
using Vector = std::array<float, nesso::core::CACHE_DIMENSIONS>;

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
        std::filesystem::permissions(path_, std::filesystem::perms::owner_all, std::filesystem::perm_options::add,
                                     error);
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] auto Path() const -> const std::filesystem::path & { return path_; }

  private:
    std::filesystem::path path_;
};

// Captures what the cache writes to stderr.
class Warnings
{
  public:
    Warnings() : file_(std::tmpfile()) { REQUIRE(file_ != nullptr); }
    Warnings(const Warnings &) = delete;
    auto operator=(const Warnings &) -> Warnings & = delete;
    Warnings(Warnings &&) = delete;
    auto operator=(Warnings &&) -> Warnings & = delete;
    ~Warnings() { static_cast<void>(std::fclose(file_)); }

    [[nodiscard]] auto File() const -> std::FILE * { return file_; }

    [[nodiscard]] auto Lines() const -> size_t
    {
        static_cast<void>(std::fflush(file_));
        std::rewind(file_);
        size_t lines = 0;
        for (int byte = std::fgetc(file_); byte != EOF; byte = std::fgetc(file_))
        {
            lines += byte == '\n' ? 1U : 0U;
        }
        return lines;
    }

  private:
    std::FILE *file_;
};

auto Namespace(std::uint8_t fill = 7) -> nesso::core::Sha256Digest
{
    nesso::core::Sha256Digest digest{};
    digest.fill(fill);
    return digest;
}

auto VectorFor(std::uint32_t seed) -> Vector
{
    Vector values{};
    for (std::size_t index = 0; index < values.size(); ++index)
    {
        values[index] = static_cast<float>(seed) + (static_cast<float>(index) / 1024.F) - 0.5F;
    }
    return values;
}

auto Options(const std::filesystem::path &root, std::FILE *warnings) -> nesso::core::EmbeddingCacheOptions
{
    return {.root = root, .name_space = Namespace(), .warnings = warnings};
}

auto Open(const nesso::core::EmbeddingCacheOptions &options) -> EmbeddingCache
{
    auto cache = EmbeddingCache::Open(options);
    REQUIRE(cache);
    return std::move(*cache);
}

auto SameVector(const Vector &left, const Vector &right) -> bool
{
    return std::memcmp(left.data(), right.data(), sizeof(float) * left.size()) == 0;
}

auto SegmentFiles(const std::filesystem::path &directory) -> std::vector<std::filesystem::path>
{
    std::vector<std::filesystem::path> files;
    for (const auto &item : std::filesystem::directory_iterator(directory))
    {
        if (nesso::core::IsSegmentName(item.path().filename().string()))
        {
            files.push_back(item.path());
        }
    }
    std::ranges::sort(files);
    return files;
}

auto ReadBytes(const std::filesystem::path &path) -> std::vector<std::byte>
{
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input);
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    const auto bytes = std::as_bytes(std::span{text});
    return {bytes.begin(), bytes.end()};
}

void WriteBytes(const std::filesystem::path &path, std::span<const std::byte> bytes)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output);
    output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(output);
}

// Three entries under keys "a", "b", "c", in key order unless `reverse`.
auto ThreeEntries(bool reverse = false) -> std::vector<SegmentEntry>
{
    std::vector<SegmentEntry> entries;
    for (const char *const text : {"a", "b", "c"})
    {
        entries.push_back(nesso::core::EncodeSegmentEntry(nesso::core::CacheKeyOf(text),
                                                          VectorFor(static_cast<std::uint32_t>(text[0]))));
    }
    std::ranges::sort(entries, [](const SegmentEntry &left, const SegmentEntry &right) -> bool
                      { return std::memcmp(left.data(), right.data(), nesso::core::SEGMENT_KEY_BYTES) < 0; });
    if (reverse)
    {
        std::ranges::reverse(entries);
    }
    return entries;
}

auto Encode(const std::vector<SegmentEntry> &entries, const nesso::core::Sha256Digest &name_space = Namespace())
    -> std::vector<std::byte>
{
    const std::vector<SegmentEntryView> views(entries.begin(), entries.end());
    return nesso::core::EncodeSegment(name_space, views);
}

void SetField(std::vector<std::byte> &bytes, std::size_t offset, std::uint32_t value)
{
    for (std::size_t index = 0; index < sizeof(value); ++index)
    {
        bytes[offset + index] = static_cast<std::byte>((value >> (8U * index)) & 0xffU);
    }
}

// Writes a fresh header check over a changed header.
void Reseal(std::vector<std::byte> &bytes)
{
    const auto digest = nesso::core::ComputeSha256(std::span{bytes}.first(56));
    for (std::size_t index = 0; index < 8; ++index)
    {
        bytes[56 + index] = static_cast<std::byte>(digest[index]);
    }
}

} // namespace

TEST_CASE("the segment layout is 64 header bytes and 1576-byte entries", "[cache]")
{
    CHECK(nesso::core::SEGMENT_HEADER_BYTES == 64);
    CHECK(nesso::core::SEGMENT_ENTRY_BYTES == 1576);
    CHECK(nesso::core::MAX_SEGMENT_ENTRIES == 32'768);
    const auto bytes = Encode(ThreeEntries());
    CHECK(bytes.size() == 64 + (3 * 1576));
    CHECK(std::memcmp(bytes.data(), "NECS", 4) == 0);
    CHECK(bytes[4] == std::byte{1});
    CHECK(bytes[8] == std::byte{0x80});
    CHECK(bytes[9] == std::byte{0x01});
    CHECK(bytes[12] == std::byte{0x28});
    CHECK(bytes[13] == std::byte{0x06});
    CHECK(bytes[16] == std::byte{3});
}

TEST_CASE("a parsed segment finds each key and misses others", "[cache]")
{
    const auto bytes = Encode(ThreeEntries());
    const auto view = SegmentView::Parse(bytes, Namespace());
    REQUIRE(view);
    CHECK(view->Count() == 3);
    CHECK(view->Verify());
    Vector out{};
    REQUIRE(view->Find(nesso::core::CacheKeyOf("b"), out) == nesso::core::SegmentFind::Hit);
    CHECK(SameVector(out, VectorFor('b')));
    CHECK(view->Find(nesso::core::CacheKeyOf("d"), out) == nesso::core::SegmentFind::Miss);
}

TEST_CASE("every header defect makes a segment unusable", "[cache]")
{
    const auto valid = Encode(ThreeEntries());
    const auto parse = [](const std::vector<std::byte> &bytes) -> SegmentError
    {
        const auto view = SegmentView::Parse(bytes, Namespace());
        REQUIRE_FALSE(view);
        return view.error();
    };

    CHECK(parse(std::vector<std::byte>(valid.begin(), valid.begin() + 63)) == SegmentError::BadSize);
    auto truncated = valid;
    truncated.pop_back();
    CHECK(parse(truncated) == SegmentError::BadSize);
    auto longer = valid;
    longer.push_back(std::byte{0});
    CHECK(parse(longer) == SegmentError::BadSize);

    auto magic = valid;
    magic[0] = std::byte{'X'};
    CHECK(parse(magic) == SegmentError::BadMagic);
    auto format = valid;
    SetField(format, 4, 2);
    CHECK(parse(format) == SegmentError::BadFormat);
    auto dimensions = valid;
    SetField(dimensions, 8, 768);
    CHECK(parse(dimensions) == SegmentError::BadDimensions);
    auto entry_size = valid;
    SetField(entry_size, 12, 1575);
    CHECK(parse(entry_size) == SegmentError::BadEntrySize);
    auto zero = valid;
    SetField(zero, 16, 0);
    CHECK(parse(zero) == SegmentError::BadCount);
    CHECK_FALSE(SegmentView::Parse(valid, Namespace(), 2));

    CHECK(parse(Encode(ThreeEntries(), Namespace(9))) == SegmentError::NamespaceMismatch);
    auto check = valid;
    check[60] ^= std::byte{1};
    CHECK(parse(check) == SegmentError::BadHeaderCheck);

    auto count = valid;
    SetField(count, 16, 2);
    Reseal(count);
    CHECK(parse(count) == SegmentError::BadSize);
}

TEST_CASE("a flipped entry bit or unsorted keys are found while reading", "[cache]")
{
    auto flipped = Encode(ThreeEntries());
    flipped[64 + 1570] ^= std::byte{0x10};
    const auto damaged = SegmentView::Parse(flipped, Namespace());
    REQUIRE(damaged);
    CHECK_FALSE(damaged->Verify());
    Vector out{};
    const auto sorted = ThreeEntries();
    CacheKey first{};
    std::memcpy(first.data(), sorted.front().data(), first.size());
    CHECK(damaged->Find(first, out) == nesso::core::SegmentFind::Corrupt);

    const auto reversed_bytes = Encode(ThreeEntries(true));
    const auto reversed = SegmentView::Parse(reversed_bytes, Namespace());
    REQUIRE(reversed);
    CHECK_FALSE(reversed->Verify());
    CacheKey last{};
    std::memcpy(last.data(), sorted.back().data(), last.size());
    CHECK(reversed->Find(last, out) == nesso::core::SegmentFind::Corrupt);
}

TEST_CASE("stored vectors round-trip bit for bit through a published segment", "[cache]")
{
    const TempDir dir{"nesso_cache_roundtrip"};
    const Warnings warnings;
    {
        auto cache = Open(Options(dir.Path(), warnings.File()));
        for (std::uint32_t seed = 0; seed < 3; ++seed)
        {
            const Vector vector = VectorFor(seed);
            cache.Store(nesso::core::CacheKeyOf(std::to_string(seed)), vector);
        }
        CHECK(cache.Published().empty());
        cache.Finish();
        REQUIRE(cache.Published().size() == 1);
        CHECK(cache.Directory() == dir.Path() / "embeddings" / "v1" / nesso::core::HexSha256(Namespace()));
    }
    const auto files = SegmentFiles(dir.Path() / "embeddings" / "v1" / nesso::core::HexSha256(Namespace()));
    REQUIRE(files.size() == 1);
    const auto bytes = ReadBytes(files.front());
    CHECK(bytes.size() == 64 + (3 * 1576));
    const auto view = SegmentView::Parse(bytes, Namespace());
    REQUIRE(view);
    CHECK(view->Verify());

    auto cache = Open(Options(dir.Path(), warnings.File()));
    for (std::uint32_t seed = 0; seed < 3; ++seed)
    {
        Vector out{};
        REQUIRE(cache.Lookup(nesso::core::CacheKeyOf(std::to_string(seed)), out));
        CHECK(SameVector(out, VectorFor(seed)));
    }
    Vector out{};
    CHECK_FALSE(cache.Lookup(nesso::core::CacheKeyOf("missing"), out));
    CHECK(warnings.Lines() == 0);
}

TEST_CASE("a full buffer is published at the entry limit and lookups span segments", "[cache]")
{
    const TempDir dir{"nesso_cache_flush"};
    auto options = Options(dir.Path(), nullptr);
    options.max_segment_entries = 2;
    {
        auto cache = Open(options);
        for (std::uint32_t seed = 0; seed < 5; ++seed)
        {
            cache.Store(nesso::core::CacheKeyOf(std::to_string(seed)), VectorFor(seed));
            CHECK(cache.Published().size() == (seed + 1) / 2);
        }
        cache.Finish();
        CHECK(cache.Published().size() == 3);
    }
    auto cache = Open(options);
    for (std::uint32_t seed = 0; seed < 5; ++seed)
    {
        Vector out{};
        REQUIRE(cache.Lookup(nesso::core::CacheKeyOf(std::to_string(seed)), out));
        CHECK(SameVector(out, VectorFor(seed)));
    }
}

TEST_CASE("a key is written once, and not again when a segment holds it", "[cache]")
{
    const TempDir dir{"nesso_cache_unique"};
    const auto options = Options(dir.Path(), nullptr);
    {
        auto cache = Open(options);
        cache.Store(nesso::core::CacheKeyOf("a"), VectorFor(1));
        cache.Store(nesso::core::CacheKeyOf("a"), VectorFor(1));
        cache.Finish();
        REQUIRE(cache.Published().size() == 1);
        const auto view = ReadBytes(cache.Published().front());
        CHECK(view.size() == 64 + 1576);
    }
    {
        auto cache = Open(options);
        cache.Store(nesso::core::CacheKeyOf("a"), VectorFor(1));
        cache.Finish();
        CHECK(cache.Published().empty());
    }
    auto cache = Open(options);
    cache.Store(nesso::core::CacheKeyOf("a"), VectorFor(1));
    cache.Store(nesso::core::CacheKeyOf("b"), VectorFor(2));
    cache.Finish();
    REQUIRE(cache.Published().size() == 1);
    const auto bytes = ReadBytes(cache.Published().front());
    const auto view = SegmentView::Parse(bytes, Namespace());
    REQUIRE(view);
    CHECK(view->Count() == 1);
    Vector out{};
    CHECK(view->Find(nesso::core::CacheKeyOf("b"), out) == nesso::core::SegmentFind::Hit);
}

TEST_CASE("a damaged segment is a miss, is unlinked, and is reported once", "[cache]")
{
    const TempDir dir{"nesso_cache_damaged"};
    const Warnings warnings;
    const std::filesystem::path directory = dir.Path() / "embeddings" / "v1" / nesso::core::HexSha256(Namespace());
    std::filesystem::create_directories(directory);

    auto header = Encode(ThreeEntries());
    header[0] = std::byte{'X'};
    WriteBytes(directory / "seg-0000000000000001.nec", header);
    auto flipped = Encode(ThreeEntries());
    flipped[64 + 1570] ^= std::byte{0x10};
    WriteBytes(directory / "seg-0000000000000002.nec", flipped);
    WriteBytes(directory / "seg-0000000000000003.nec", Encode(ThreeEntries(true)));

    auto cache = Open(Options(dir.Path(), warnings.File()));
    CHECK_FALSE(std::filesystem::exists(directory / "seg-0000000000000001.nec"));
    const auto sorted = ThreeEntries();
    for (const SegmentEntry &entry : sorted)
    {
        CacheKey key{};
        std::memcpy(key.data(), entry.data(), key.size());
        Vector out{};
        CHECK_FALSE(cache.Lookup(key, out));
    }
    CHECK(SegmentFiles(directory).empty());
    CHECK(cache.Problems() == std::vector<CacheProblem>{CacheProblem::DamagedSegment});
    CHECK(warnings.Lines() == 1);
}

TEST_CASE("temporary files, other names, and unreadable segments are not read", "[cache]")
{
    const TempDir dir{"nesso_cache_names"};
    const std::filesystem::path directory = dir.Path() / "embeddings" / "v1" / nesso::core::HexSha256(Namespace());
    std::filesystem::create_directories(directory);
    const auto valid = Encode(ThreeEntries());
    WriteBytes(directory / ".seg-0000000000000001.tmp", valid);
    WriteBytes(directory / "seg-ABCDEF0000000001.nec", valid);
    WriteBytes(directory / "notes.txt", valid);
    std::filesystem::create_symlink(directory / "gone", directory / "seg-0000000000000004.nec");

    auto cache = Open(Options(dir.Path(), nullptr));
    Vector out{};
    CHECK_FALSE(cache.Lookup(nesso::core::CacheKeyOf("a"), out));
    CHECK(std::filesystem::exists(directory / ".seg-0000000000000001.tmp"));
    CHECK(std::filesystem::exists(directory / "notes.txt"));
    CHECK(cache.Problems().empty());

    CHECK(nesso::core::IsSegmentName("seg-0123456789abcdef.nec"));
    CHECK_FALSE(nesso::core::IsSegmentName("seg-0123456789abcde.nec"));
    CHECK_FALSE(nesso::core::IsSegmentName("seg-0123456789abcdeg.nec"));
    CHECK_FALSE(nesso::core::IsSegmentName("set-0123456789abcdef.nec"));
    CHECK_FALSE(nesso::core::IsSegmentName("seg-0123456789abcdef.tmp"));
}

TEST_CASE("publishing goes through a temporary file and a rename", "[cache]")
{
    const TempDir dir{"nesso_cache_publish"};
    const auto entries = ThreeEntries();
    const std::vector<SegmentEntryView> views(entries.begin(), entries.end());
    const auto published = nesso::core::PublishSegment(dir.Path(), Namespace(), views);
    REQUIRE(published);
    CHECK(nesso::core::IsSegmentName(published->filename().string()));
    CHECK(ReadBytes(*published) == Encode(entries));
    CHECK((std::filesystem::status(*published).permissions() & std::filesystem::perms::all) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    std::size_t files = 0;
    for (const auto &item : std::filesystem::directory_iterator(dir.Path()))
    {
        static_cast<void>(item);
        ++files;
    }
    CHECK(files == 1);

    CHECK_FALSE(nesso::core::PublishSegment(dir.Path() / "missing", Namespace(), views));
    CHECK_FALSE(nesso::core::PublishSegment(dir.Path(), Namespace(), {}));
}

TEST_CASE("a failed write turns writing off for the rest of the run", "[cache]")
{
    const TempDir dir{"nesso_cache_write_failure"};
    const Warnings warnings;
    auto options = Options(dir.Path(), warnings.File());
    options.max_segment_entries = 1;
    auto cache = Open(options);
    // A file where the namespace directory was: no file can be created in it.
    std::filesystem::remove_all(cache.Directory());
    WriteBytes(cache.Directory(), Encode(ThreeEntries()));
    cache.Store(nesso::core::CacheKeyOf("a"), VectorFor(1));
    cache.Store(nesso::core::CacheKeyOf("b"), VectorFor(2));
    cache.Finish();
    CHECK(cache.Published().empty());
    CHECK(cache.Problems() == std::vector<CacheProblem>{CacheProblem::WriteFailed});
    CHECK(warnings.Lines() == 1);
}

TEST_CASE("a cache that cannot be opened reports one line", "[cache]")
{
    const TempDir dir{"nesso_cache_open_failure"};
    {
        const Warnings warnings;
        const auto cache = EmbeddingCache::Open(Options({}, warnings.File()));
        REQUIRE_FALSE(cache);
        CHECK(cache.error() == CacheProblem::NoLocation);
        CHECK(warnings.Lines() == 1);
    }
    WriteBytes(dir.Path() / "file", Encode(ThreeEntries()));
    {
        const Warnings warnings;
        const auto cache = EmbeddingCache::Open(Options(dir.Path() / "file", warnings.File()));
        REQUIRE_FALSE(cache);
        CHECK(cache.error() == CacheProblem::NotDirectory);
        CHECK(warnings.Lines() == 1);
    }
    {
        const Warnings warnings;
        const auto cache = EmbeddingCache::Open(Options(dir.Path() / "file" / "nesso", warnings.File()));
        REQUIRE_FALSE(cache);
        CHECK(cache.error() == CacheProblem::CannotCreate);
        CHECK(warnings.Lines() == 1);
    }
}

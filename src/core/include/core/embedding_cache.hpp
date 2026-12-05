// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef CORE_EMBEDDING_CACHE_HPP
#define CORE_EMBEDDING_CACHE_HPP

#include <core/sha256.hpp>
#include <platform/file.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::core
{

/// Vector length the store holds: MiniLM's 384 dimensions.
inline constexpr std::size_t CACHE_DIMENSIONS = 384;
inline constexpr std::size_t SEGMENT_HEADER_BYTES = 64;
inline constexpr std::size_t SEGMENT_KEY_BYTES = 32;
inline constexpr std::size_t SEGMENT_CHECK_BYTES = 8;
/// Key, 384 little-endian binary32 values, and the first 8 bytes of the
/// SHA-256 of both.
inline constexpr std::size_t SEGMENT_ENTRY_BYTES =
    SEGMENT_KEY_BYTES + (CACHE_DIMENSIONS * sizeof(float)) + SEGMENT_CHECK_BYTES;
static_assert(SEGMENT_ENTRY_BYTES == 1576);
inline constexpr std::uint32_t SEGMENT_FORMAT = 1;
/// Entries per segment file, and per write buffer: 51,642,432 bytes at most.
inline constexpr std::uint64_t MAX_SEGMENT_ENTRIES = 32'768;
/// Segments of one namespace above which a run that holds the lock merges the
/// smallest ones.
inline constexpr std::size_t MAX_SEGMENTS = 64;
/// Default cap on the allocated bytes under `embeddings/v1/`: 1.5 GiB (ADR 0020).
inline constexpr std::uint64_t DEFAULT_CACHE_MAX_BYTES = 1'610'612'736;
static_assert(DEFAULT_CACHE_MAX_BYTES == 3ULL << 29U);

/// SHA-256 of the exact message text that is embedded.
using CacheKey = Sha256Digest;
using CacheVector = std::span<float, CACHE_DIMENSIONS>;
using ConstCacheVector = std::span<const float, CACHE_DIMENSIONS>;
using SegmentEntry = std::array<std::byte, SEGMENT_ENTRY_BYTES>;
using SegmentEntryView = std::span<const std::byte, SEGMENT_ENTRY_BYTES>;

enum class SegmentError : std::uint8_t
{
    BadSize,
    BadMagic,
    BadFormat,
    BadDimensions,
    BadEntrySize,
    BadCount,
    NamespaceMismatch,
    BadHeaderCheck
};

/// What one search of a segment found.
enum class SegmentFind : std::uint8_t
{
    Miss,
    Hit,
    /// The entry failed its checksum, or the keys read were out of order.
    Corrupt
};

[[nodiscard]] auto CacheKeyOf(std::string_view message) -> CacheKey;

[[nodiscard]] auto EncodeSegmentEntry(const CacheKey &key, ConstCacheVector vector) -> SegmentEntry;

/// The 64-byte header of a segment of `count` entries.
[[nodiscard]] auto EncodeSegmentHeader(const Sha256Digest &name_space, std::uint64_t count)
    -> std::array<std::byte, SEGMENT_HEADER_BYTES>;

/// A whole segment. `entries` must be sorted by key, without duplicates.
[[nodiscard]] auto EncodeSegment(const Sha256Digest &name_space, std::span<const SegmentEntryView> entries)
    -> std::vector<std::byte>;

/// True when the entry's checksum matches its key and vector.
[[nodiscard]] auto SegmentEntryIntact(SegmentEntryView entry) -> bool;

/// A segment whose header and size are valid. The entries are checked as they
/// are read.
class SegmentView
{
  public:
    SegmentView() = default;

    /// Checks magic, format, dimensions, entry size, a count from 1 to
    /// `max_entries`, the namespace, the header check, and the exact size.
    [[nodiscard]] static auto Parse(std::span<const std::byte> bytes, const Sha256Digest &name_space,
                                    std::uint64_t max_entries = MAX_SEGMENT_ENTRIES)
        -> std::expected<SegmentView, SegmentError>;

    [[nodiscard]] auto Count() const noexcept -> std::uint64_t { return count_; }
    [[nodiscard]] auto Entry(std::uint64_t index) const -> SegmentEntryView;

    /// Binary search for `key`. On a hit, the entry checksum is verified and
    /// the vector is written to `out`.
    [[nodiscard]] auto Find(const CacheKey &key, CacheVector out) const -> SegmentFind;

    /// Every entry checksum, and keys in strictly ascending order.
    [[nodiscard]] auto Verify() const -> bool;

  private:
    std::span<const std::byte> entries_;
    std::uint64_t count_ = 0;
};

/// Why the cache stopped helping in a run. Each kind is reported once.
enum class CacheProblem : std::uint8_t
{
    NoLocation,
    CannotCreate,
    NotDirectory,
    WrongOwner,
    OpenMode,
    WriteFailed,
    DamagedSegment
};

struct EmbeddingCacheOptions
{
    /// The `nesso` cache directory, such as `$XDG_CACHE_HOME/nesso`.
    std::filesystem::path root;
    Sha256Digest name_space{};
    std::uint64_t max_segment_entries = MAX_SEGMENT_ENTRIES;
    /// Cap on the allocated bytes (`st_blocks * 512`) of every file under
    /// `embeddings/v1/`, all namespaces included.
    std::uint64_t max_bytes = DEFAULT_CACHE_MAX_BYTES;
    std::size_t max_segments = MAX_SEGMENTS;
    /// A leftover temporary file older than this is removed under the lock.
    std::chrono::seconds stale_after{3600};
    /// The user the directories must belong to. Unset means this process's
    /// effective user; tests stand in another one. The braces let a partial
    /// designated initializer compile under -Wmissing-field-initializers.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::optional<std::uint32_t> owner{};
    /// Not owned. Receives one line per kind of problem.
    std::FILE *warnings = stderr;
};

/// The on-disk store of one namespace: `root/embeddings/v1/<namespace hex>/`.
/// Segments are immutable once renamed into place, so lookups take no lock.
class EmbeddingCache
{
  public:
    /// Creates the directories with mode 0700 when missing, then maps the
    /// valid segments. A damaged segment is unlinked. Fails, after one warning
    /// line, when a directory cannot be created, is not a directory, belongs to
    /// another user, or is writable by group or others.
    [[nodiscard]] static auto Open(EmbeddingCacheOptions options) -> std::expected<EmbeddingCache, CacheProblem>;

    /// Writes the cached vector of `key` to `out`. A damaged segment is dropped
    /// and unlinked, and the search goes on.
    [[nodiscard]] auto Lookup(const CacheKey &key, CacheVector out) -> bool;

    /// Buffers a vector. A full buffer is published as one segment.
    void Store(const CacheKey &key, ConstCacheVector vector);

    /// Publishes what is still buffered. Then, only when the lock in
    /// `embeddings/v1/` can be taken at once: marks the segments that were hit
    /// as recently used, removes stale temporary files, merges small segments,
    /// and evicts the least recently used segments down to the cap.
    void Finish();

    [[nodiscard]] auto Problems() const noexcept -> const std::vector<CacheProblem> & { return problems_; }
    [[nodiscard]] auto Directory() const noexcept -> const std::filesystem::path & { return directory_; }
    /// Segments published by this run, in order.
    [[nodiscard]] auto Published() const noexcept -> const std::vector<std::filesystem::path> & { return published_; }

  private:
    struct Segment
    {
        std::filesystem::path path;
        nesso::platform::MappedFile file;
        SegmentView view;
        bool used = false;
    };

    explicit EmbeddingCache(EmbeddingCacheOptions options) : options_(std::move(options)) {}

    void Report(CacheProblem problem);
    void LoadSegments();
    void DropSegment(std::size_t index);
    [[nodiscard]] auto Present(const CacheKey &key) -> bool;
    void Flush();
    void RefreshUsed();
    void RemoveStaleTemporaries();
    void Compact();
    void Evict();

    EmbeddingCacheOptions options_;
    std::filesystem::path versioned_;
    std::filesystem::path directory_;
    std::vector<Segment> segments_;
    std::vector<SegmentEntry> buffer_;
    std::vector<std::filesystem::path> published_;
    std::vector<CacheProblem> problems_;
    bool writable_ = true;
};

/// Writes `entries` (sorted, unique) as a new `seg-<16 hex>.nec` in
/// `directory`: a `.seg-<hex>.tmp` file with mode 0600, then a rename. The
/// temporary file is removed on failure.
[[nodiscard]] auto PublishSegment(const std::filesystem::path &directory, const Sha256Digest &name_space,
                                  std::span<const SegmentEntryView> entries)
    -> std::expected<std::filesystem::path, nesso::platform::FileError>;

/// The environment variables that locate the cache root.
struct CacheRootEnvironment
{
    std::string_view xdg_cache_home;
    std::string_view home;
};

/// `$XDG_CACHE_HOME/nesso` when that variable is an absolute path, else
/// `$HOME/.cache/nesso`. Nothing when neither is usable.
[[nodiscard]] auto ResolveCacheRoot(const CacheRootEnvironment &environment) -> std::optional<std::filesystem::path>;

/// Sum of `st_blocks * 512` over the regular files in `versioned` and in its
/// subdirectories.
[[nodiscard]] auto AllocatedCacheBytes(const std::filesystem::path &versioned) -> std::uint64_t;

/// True for a published segment name, `seg-` and 16 lowercase hex digits and
/// `.nec`.
[[nodiscard]] auto IsSegmentName(std::string_view name) noexcept -> bool;

} // namespace nesso::core

#endif // CORE_EMBEDDING_CACHE_HPP
